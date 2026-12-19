// Out-of-line GameServer members split from processing_jobs.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/crafting/data/output_capacity.h"
#include "items/store_refusal.h"

aoc::storage::pg::StationProcessingJobStore& GameServer::processing_job_store() {
    if (!processing_job_store_) processing_job_store_.emplace(config_.require_database());
    return *processing_job_store_;
}

std::string GameServer::processing_job_text(const aoc::world::ProcessingJob& job) {
    const auto* recipe = crafting_recipes().recipe(job.recipe);
    if (!recipe || recipe->outputs.empty()) return fmt::format("recipe {:#x} x{}", job.recipe, job.quantity);
    return fmt::format("{} x{}", item_display_name(recipe->outputs.front().item),
                       static_cast<uint64_t>(recipe->outputs.front().count) * job.quantity);
}

std::optional<size_t> GameServer::processing_site_of(const std::string& key) const {
    for (size_t i = 0; i < station_sites_.size(); ++i)
        if (station_sites_[i].processing() && station_sites_[i].job_key == key) return i;
    return std::nullopt;
}

std::string GameServer::processing_station_text(const std::string& key) {
    const auto site = processing_site_of(key);
    return site ? station_label(station_sites_[*site]) : key;
}

bool GameServer::station_open_to(const ClientState& cs, size_t index) const {
    const auto view = cs.station_views.find(index);
    return view != cs.station_views.end() && view->second.opened;
}

aoc::world::ProcessingQueue* GameServer::processing_queue(ClientState& cs, const aoc::world::CharacterSnapshot& state) {
    const auto& id = state.identity.id;
    if (cs.processing_jobs_of == id) return &processing_queues_[id];
    const auto now = std::chrono::steady_clock::now();
    if (now < cs.processing_jobs_retry) return nullptr;
    std::vector<aoc::world::ProcessingJob> jobs;
    try {
        jobs = processing_job_store().load(id);
    } catch (const std::exception& ex) {
        cs.processing_jobs_retry = now + std::chrono::seconds(30);
        spdlog::warn("[Craft] {}'s processing jobs could not be read ({}); tried again in 30 s", state.identity.name,
                     ex.what());
        return nullptr;
    }
    auto& queue = processing_queues_[id];
    // Read again in this session (a claim in doubt, a row already gone): a job whose save failed has no row and is kept, not lost to
    // this read (ProcessingQueue::reread). A session's first read takes the store's whole, as it always did: what an earlier session
    // left in memory alone ends with that session.
    if (cs.processing_jobs_seen == id) queue.reread(std::move(jobs));
    else queue.restore(std::move(jobs));
    cs.processing_jobs_seen = id;
    cs.processing_jobs_of = id;
    const double clock = synchronized_seconds();
    for (const auto& job : queue.jobs())
        spdlog::info("[Craft] {}'s job {} is back (character_processing_jobs): {} at {}, {}{}", state.identity.name,
                     job.craft_id, processing_job_text(job), processing_station_text(job.station),
                     aoc::world::processing_status_name(job.status),
                     job.status == aoc::world::ProcessingJobStatus::InProgress
                         ? fmt::format(", {:.0f} s left", job.seconds_left(clock)) : std::string{});
    return &queue;
}

void GameServer::store_processing_job(const aoc::world::CharacterSnapshot& state, const aoc::world::ProcessingJob& job) {
    try {
        processing_job_store().save(state.identity.id, job);
    } catch (const std::exception& ex) {
        spdlog::warn("[Craft] {}'s job {} could not be stored ({}); it lasts until the server stops",
                     state.identity.name, job.craft_id, ex.what());
        return;   // a job that was never stored stays marked: its claim or cancel needs no row (ECON-03)
    }
    // The row is there now: from here its delete at the claim or the cancel must find it (world/processing_jobs.h never_stored).
    if (const auto queue = processing_queues_.find(state.identity.id); queue != processing_queues_.end())
        queue->second.mark_stored(job.craft_id);
}

bool GameServer::send_processing_update(ClientState& cs, const std::string& client_key, size_t index,
                            const aoc::protocol::emit::StationCraftItemState& state) {
    namespace emit = aoc::protocol::emit;
    return send_controller_rpc(cs, cs.addr, client_key, emit::CraftStateCodec::kClientUpdateCraftingStationUI,
                               emit::CraftStateCodec::update_station_ui_parameters(
                                   station_sites_[index].placement.actor, {state}))
        .has_value();
}

void GameServer::report_processing_changes(ClientState& cs, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, const aoc::world::ProcessingQueue& queue,
                               const std::vector<aoc::world::ProcessingQueue::Transition>& changes, bool push,
                               const char* why) {
    using Status = aoc::world::ProcessingJobStatus;
    const double clock = synchronized_seconds();
    for (const auto& change : changes) {
        const auto* job = queue.find(change.craft_id);
        // A job started and done in one pass (a chain run out while the
        // player was away) is told once, at its last change.
        if (!job || job->status != change.to) continue;
        store_processing_job(state, *job);
        const auto site = processing_site_of(job->station);
        std::string sent = "not sent: the station is not open here; the next F shows it";
        if (!push)
            sent = "no 299: F's 192 shows it";
        else if (site && station_open_to(cs, *site))
            sent = send_processing_update(cs, client_key, *site, aoc::world::craft_item_state(*job))
                       ? fmt::format("299 {} sent", aoc::world::processing_status_name(change.to))
                       : "the 299 could not be sent";
        if (change.to == Status::Complete)
            spdlog::info("[Craft] {}'s {} is done at {}{} ({}; claim it there)", state.identity.name,
                         processing_job_text(*job), processing_station_text(job->station), why, sent);
        else
            spdlog::info("[Craft] {}'s {} starts at {}{} ({}), done in {:.0f} s", state.identity.name,
                         processing_job_text(*job), processing_station_text(job->station), why, sent,
                         job->seconds_left(clock));
    }
}

void GameServer::advance_processing_jobs(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             aoc::world::ProcessingQueue& queue, bool push) {
    const auto changes = queue.advance(synchronized_seconds());
    if (!changes.empty()) report_processing_changes(cs, client_key, state, queue, changes, push);
}

void GameServer::settle_processing_jobs(ClientState& cs, const std::string& client_key) {
    if (!cs.world_bootstrap_complete || !stations_initialized_) return;
    if (std::none_of(station_sites_.begin(), station_sites_.end(), [](const StationSite& s) { return s.processing(); }))
        return;
    const auto now = std::chrono::steady_clock::now();
    if (now < cs.processing_jobs_next) return;
    cs.processing_jobs_next = now + std::chrono::milliseconds(500);
    // Nearly always a queue already read and empty: that is answered off the id, without a whole snapshot's copy
    // (`processing_queue` hands back this same entry for it).
    if (const auto id = character_states_.id_of(client_key);
        id && cs.processing_jobs_of == *id && processing_queues_[*id].empty()) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    auto* queue = processing_queue(cs, *state);
    if (!queue || queue->empty()) return;
    advance_processing_jobs(cs, client_key, *state, *queue, true);
}

std::string GameServer::processing_states_at(ClientState& cs, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state, size_t index,
                                 std::vector<aoc::protocol::emit::StationCraftItemState>& states) {
    auto* queue = processing_queue(cs, state);
    if (!queue) return "the jobs could not be read, none sent";
    advance_processing_jobs(cs, client_key, state, *queue, false);
    std::string said;
    const double clock = synchronized_seconds();
    for (const auto* job : queue->at(station_sites_[index].job_key)) {
        states.push_back(aoc::world::craft_item_state(*job));
        said += (said.empty() ? "" : ", ") +
                fmt::format("{} {}{}", processing_job_text(*job), aoc::world::processing_status_name(job->status),
                            job->status == aoc::world::ProcessingJobStatus::InProgress
                                ? fmt::format(" ({:.0f} s left)", job->seconds_left(clock)) : std::string{});
    }
    return states.empty() ? std::string("no job here") : fmt::format("{} job(s) sent: {}", states.size(), said);
}

std::pair<double, double> GameServer::adventuring_curves_at(uint32_t level, int certification) {
    ensure_stat_design();
    if (!stat_design_) return {0, 0};
    const auto* kill = stat_design_->curve_named(aoc::world::kBaseKillXpCurve);
    const auto* tier = stat_design_->curve_named(aoc::world::adventuring_tier_curve(certification));
    if (!kill || !tier) return {0, 0};
    return {kill->evaluate(static_cast<float>(level)), tier->evaluate(static_cast<float>(level))};
}

std::string GameServer::processing_xp_text(const aoc::world::ProcessingJob& job) {
    std::string out;
    for (const auto& roll : job.xp_rolls) {
        std::string clock = roll.xp_guid == aoc::protocol::emit::CraftStateCodec::kAdventuringXpGuid
                                ? std::string("Adventuring")
                                : fmt::format("{:#x}", roll.xp_guid);
        if (const auto* recipe = crafting_recipes().recipe(job.recipe);
            recipe && roll.xp_guid == recipe->profession_id && !recipe->profession.empty())
            clock = recipe->profession;
        out += (out.empty() ? "" : ", ") + clock + " " + std::to_string(roll.amount);
    }
    return out.empty() ? std::string("none") : out;
}

void GameServer::start_processing_job(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          size_t index, const aoc::protocol::emit::StartCraft& request) {
    namespace emit = aoc::protocol::emit;
    static constexpr uint32_t kMostUnits = 1000;
    const auto& site = station_sites_[index];
    const std::string& who = state.identity.name;
    const std::string& id = state.identity.id;
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_craft(cs, client_key, who, callout, why, false, "[Craft]");
    };
    const auto& settings = crafting_settings();
    if (!settings.processing)
        return refuse("Processing is switched off on this server.", "config/crafting.json's processing is off");
    if (const auto refusal = corrupted_service_refusal(client_key, "start processing jobs"))
        return refuse(*refusal, "the character is Corrupted");
    const auto distance = distance_to_station(cs, site);
    const double reach = station_reach_cm(site);
    if (!distance || *distance > reach)
        return refuse("You are too far from the station.",
                      distance ? fmt::format("{:.0f} cm from {}, past its {:.0f}", *distance, station_label(site), reach)
                               : std::string("where the player stands is not known"));
    if (!request.transaction) return refuse("The job could not be read.", "the 943 names no transaction");
    // The most one order makes is the station record's MaximumBatchQuantityFormula (crafting-station-defs.json max_batch:
    // 250 at the T1 processing stations, 25 at AnimalHusbandry), found by the definition's name as the plot stations find
    // it by their class (StationQueueSizes::max_batch); kMostUnits only where a definition gives none.
    std::optional<uint32_t> record_batch;
    if (site.def) record_batch = catalogs_.station_queue_sizes(config_.design_directory).max_batch(site.def->name);
    const uint32_t most = record_batch ? *record_batch : kMostUnits;
    if (!request.quantity || request.quantity > most)
        return refuse(fmt::format("A job is 1 to {} units.", most),
                      fmt::format("the 943 asks for {} units, {} makes at most {}", request.quantity, station_label(site), most));
    // A resent 943 is told first, whatever the bags hold now: its first send took the materials, so the plan below would
    // read the take as missing. Only read here -- neither the queue's load nor find_transaction writes a row, and no advance
    // changes which transactions the queue holds -- so the capacity refusal below still precedes the advance that can.
    auto* queue = processing_queue(cs, state);
    if (!queue)
        return refuse("Your processing jobs could not be read; nothing was queued.",
                      "character_processing_jobs was not read this session");
    const std::string transaction = emit::CraftingCodec::transaction_hex(*request.transaction);
    if (queue->find_transaction(transaction))
        return refuse("That job is queued already.", "a job with transaction " + transaction + " is queued");
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(id);
    } catch (const std::exception& ex) {
        return refuse("Your bags could not be read.", std::string("the inventory was not read: ") + ex.what());
    }
    if (!inventory) return refuse("Your bags could not be read.", "no stored inventory");
    if (!stored_.wallet_restored(id))
        return refuse("Your purse could not be read; nothing was queued.", "the stored wallet was not read this session");
    const uint64_t copper = copper_currency();
    const uint64_t held = state.currencies.contains(copper) ? state.currencies.at(copper) : 0;
    const auto outcome = preflight_profession_craft(index, id, state.identity.class_name, request, *inventory, held,
        request.quantity, true);
    if (const auto* refusal = std::get_if<aoc::world::RecipeCraftRefusal>(&outcome))
        return refuse(refusal->callout, refusal->why);
    const auto& plan = std::get<aoc::world::RecipeCraftPlan>(outcome);
    const auto& recipe = *plan.recipe;
    if (recipe.fast_craft)
        return refuse("This station does not make that.", recipe.name + " is a FastCraft recipe");

    // Advancing jobs can write rows. A capacity refusal must precede even that mutation.
    advance_processing_jobs(cs, client_key, state, *queue, true);
    if (const auto full = queue->admits(site.job_key, settings.queue_size_for(*site.def)))
        return refuse(full->callout, full->why);

    // The fee and the takes in ONE transaction (docs/persistence.md "Database functions"): the inventory save
    // carries economy.adjust(-fee), so the materials and the fee are stored together or not at all. The purse takes
    // the stored balance after the commit.
    std::vector<aoc::items::InventorySession::Take> takes;
    for (const auto& taken : plan.takes) takes.push_back({taken.instance_id, taken.quantity});
    aoc::items::EquipmentService::CraftResult made;
    uint64_t purse = 0;
    try {
        purse = stored_.store_with_money(postgres_inventory(), id, copper, -static_cast<int64_t>(plan.fee), {aoc::storage::pg::MoneyReason::StationFee}, [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Process}, [&] {
                made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity, takes, {},
                                                       &GameServer::random_item_instance_id, fdatetime_now_ticks());
            });
        });
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        if (ex.is(aoc::storage::pg::kInsufficientFunds))
            return refuse(aoc::net::StationCraft::short_of_copper(static_cast<int64_t>(plan.fee)),
                          "the stored purse no longer covers the fee (AR001)");
        return refuse("The station could not take the materials; nothing was queued.",
                      std::string("the takes and the fee could not be stored: ") + ex.what());
    } catch (const std::exception& ex) {
        return refuse("The station could not take the materials; nothing was queued.",
                      std::string("the inventory refused the takes: ") + ex.what());
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);

    // The job, rolled now as retail rolls it.
    aoc::world::ProcessingJob job;
    job.craft_id = random_item_instance_id();
    job.transaction = transaction;
    job.station = site.job_key;
    job.recipe = recipe.id;
    job.quantity = request.quantity;
    // The Time formula's factor at the queue is the crafter's Processing Speed (docs/crafting.md "Processing Speed"):
    // develop's processing_rating_effects reads it (9fe12b877), and AOC_PROCESSING_SPEED=off leaves BaseDuration x
    // Quantity, as at the town and plot benches (artisan_xp.inl processing_speed_on). A waiting job keeps it when it
    // starts; gear put on or off later does not move it.
    const auto effects = processing_rating_effects(id, recipe, plan.quality);
    const double time_factor = processing_speed_on() ? effects.time_factor : 1.0;
    job.duration = aoc::world::processing_duration(recipe, request.quantity, settings.processing_time_scale, time_factor);
    job.general = request.general;
    job.flexible = request.flexible;
    job.tags = request.tags;
    job.uses_exact_items = request.use_exact;
    // Only general, flexible and tag materials are recorded for cancel refund (#1537); fixed reagents and the fee are kept.
    for (const auto& taken : plan.takes)
        if (taken.cost != aoc::world::RecipeCraftTake::Cost::Reagent)
            job.taken.push_back({taken.item, taken.quantity, taken.quality});
    job.player_level = static_cast<int32_t>(state.identity.level);
    const auto [kill, tier] = adventuring_curves_at(state.identity.level,
                                                    std::max(0, aoc::world::certification_rank(recipe.certification)));
    // The artisan rating factor now, as retail rolls the XpRolls now and its
    // three jobs with artisan gear carry a gear factor in theirs
    // (f2_jobs.json; the factor itself is not measured): a scroll used after
    // the job is queued does not change it, one that runs out before the
    // claim does not take it away.
    const auto factor = artisan_xp_factor_of(id, recipe);
    job.xp_rolls = aoc::world::roll_processing_xp(recipe, request.quantity, plan.quality, kill, tier, factor.value);
    static std::mt19937_64 rolls{aoc::util::random_seed64()};
    job.item_rolls = aoc::world::roll_processing_items(
        recipe, request.quantity, plan.quality,
        [] { return std::uniform_real_distribution<double>(0.0, 1.0)(rolls); }, &GameServer::random_item_instance_id,
        fdatetime_now_ticks(), &effects);
    const auto& queued = queue->enqueue(std::move(job), synchronized_seconds());
    store_processing_job(state, queued);

    // Retail's order: the Removes, the fee, the job, the wallet.
    const std::string instigator = emit::CharacterGuidCodec::parse(id) ? id : "";
    const std::vector<std::string> taken_ids = aoc::world::craft_taken_ids(plan.takes);
    bool described = true;
    size_t removes = 0;
    try {
        const auto events = aoc::world::craft_storage_events(
            storage_event_replies(cs, client_key), made.before, made.inventory, instigator, taken_ids, {}, "",
            [this](const emit::PlainItemWireState& item, uint8_t type) { return loot_toast(item, type); });
        for (const auto& event : events) {
            if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent,
                                     emit::ItemStorageEventCodec::encode(event))) {
                described = false;
                break;
            }
            ++removes;
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Craft] What {}'s job took cannot be described as storage events: {}", who, ex.what());
        described = false;
    }
    if (!described) cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    const auto& catalog = trade_catalog();
    const bool called = send_controller_rpc(cs, cs.addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                            emit::VendorCodec::currency_callout_parameters(
                                                catalog.money_tier() ? catalog.money_tier()
                                                                     : emit::VendorCodec::kMoneyTier,
                                                -static_cast<int64_t>(plan.fee)))
                            .has_value();
    const bool shown = send_processing_update(cs, client_key, index, aoc::world::craft_item_state(queued));
    if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, cs.addr, client_key, *now);
    std::string rolled;
    for (const auto& roll : queued.item_rolls)
        rolled += (rolled.empty() ? "" : ", ") + fmt::format("{} x{}", item_display_name(roll.item), roll.quantity);
    spdlog::info("[Craft] {} queues {} ({} {:#x}) at {}: job {}, transaction {}, {} -- {} s from {:.0f}{}{}; took {}, "
                 "quality {}, the fee {}, {} left; rolls {}; XP {}{} (granted at the claim); {} Remove(s){}{}{}",
                 who, processing_job_text(queued), recipe.name, recipe.id, station_label(site), queued.craft_id,
                 transaction, aoc::world::processing_status_name(queued.status), queued.duration, queued.start_time,
                 time_factor != 1.0 ? fmt::format(" (processing speed x{:.4f})", time_factor) : std::string(),
                 queued.status == aoc::world::ProcessingJobStatus::Pending ? " (waits for the running one)" : "",
                 recipe_takes_text(plan), plan.quality, money_text(plan.fee), money_text(purse), rolled,
                 processing_xp_text(queued), artisan_xp_factor_text(factor), removes,
                 described ? "" : " (the containers go again)",
                 called ? "" : " (the 266 callout could not be sent)", shown ? "" : " (the 299 could not be sent)");
    for (const auto& skipped : plan.skipped) spdlog::info("[Craft]   not taken: {}", skipped);
}

void GameServer::refuse_processing_request(ClientState& cs, const std::string& client_key, const std::string& who,
                               const char* what, const std::string& callout, const std::string& why) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    spdlog::info("[Craft] {} is refused a {}: {} -- \"{}\"{}", who, what, why, callout,
                 shown ? "" : " (the callout could not be sent)");
}

size_t GameServer::send_made_batches(ClientState& cs, const std::string& client_key, const aoc::items::EquipmentService::CraftResult& made,
                         const std::vector<uint32_t>& line_quantities, bool& described) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    const std::string id = state ? state->identity.id : std::string{};
    const std::string instigator = emit::CharacterGuidCodec::parse(id) ? id : "";
    std::vector<std::string> made_ids;
    std::vector<std::pair<std::string, uint32_t>> stacks;
    for (const auto& item : made.made) {
        made_ids.push_back(item.id);
        stacks.emplace_back(item.id, item.quantity);
    }
    size_t batches = 0;
    try {
        const auto events = aoc::world::craft_storage_events(
            storage_event_replies(cs, client_key), made.before, made.inventory, instigator, {}, made_ids, "",
            [this](const emit::PlainItemWireState& item, uint8_t type) { return loot_toast(item, type); });
        for (const auto& batch : aoc::world::processing_claim_batches(events, stacks, line_quantities)) {
            if (!send_controller_rpc(cs, cs.addr, client_key,
                                     emit::ItemStorageEventCodec::kClientReceiveBatchedStorageEvents,
                                     emit::ItemStorageEventCodec::encode_batch(batch))) {
                described = false;
                return batches;
            }
            ++batches;
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Craft] What a claim made cannot be described as storage events: {}", ex.what());
        described = false;
    }
    return batches;
}

std::string GameServer::made_places_text(const aoc::items::EquipmentService::CraftResult& made) {
    std::string where;
    for (const auto& item : made.made) {
        std::string at = "the backpack";
        for (const auto& [bag, cells] : made.inventory.resource_bags)
            for (const auto& [cell, stack] : cells)
                if (stack.id == item.id) at = fmt::format("resource bag {} cell {}", static_cast<int>(bag), cell);
        for (const auto& [slot, stack] : made.inventory.backpack)
            if (stack.id == item.id) at = fmt::format("backpack slot {}", slot);
        for (const auto& [slot, stack] : made.inventory.quest)
            if (stack.id == item.id) at = fmt::format("quest storage slot {}", slot);
        where += (where.empty() ? "" : ", ") + fmt::format("{} x{} in {}", item_display_name(item.variant.item_id),
                                                           item.quantity, at);
    }
    return where.empty() ? std::string("nothing") : where;
}

void GameServer::handle_processing_request(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                               size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    using Status = aoc::world::ProcessingJobStatus;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string& who = state->identity.name;
    const auto request = emit::CraftStateCodec::read_processing_request(data, data_len, pos, payload_bits);
    if (!request) {
        spdlog::warn("[Craft] {} sent a ServerSendProcessingStationRequest (842) of {} bits this server cannot read",
                     who, payload_bits);
        send_trade_callout(cs, client_key, "The request could not be read.");
        return;
    }
    const auto type = request->request.value_or(0);
    const char* what = type == static_cast<uint8_t>(Status::Claimed)     ? "claim"
                       : type == static_cast<uint8_t>(Status::Cancelled) ? "cancel"
                                                                         : "request";
    const std::string craft_id = request->state ? emit::CraftStateCodec::guid_hex(request->state->craft_id) : "";
    const std::string transaction =
        request->state ? emit::CraftStateCodec::guid_hex(request->state->transaction) : "";
    spdlog::info("[Craft] {} asks to {} job {} (ServerSendProcessingStationRequest {}, transaction {}, bWarehouse {}, "
                 "{} bits)", who, what, craft_id.empty() ? std::string("none") : craft_id,
                 emit::processing_job_status_name(type), transaction.empty() ? std::string("none") : transaction,
                 request->warehouse ? 1 : 0, payload_bits);
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_processing_request(cs, client_key, who, what, callout, why);
    };
    if (type != static_cast<uint8_t>(Status::Claimed) && type != static_cast<uint8_t>(Status::Cancelled))
        return refuse("That cannot be done here.", fmt::format("RequestType {} is not a claim or a cancel", type));
    if (!request->state || craft_id.empty()) return refuse("The request could not be read.", "the 842 names no job");
    std::optional<size_t> index;
    for (size_t i = 0; request->station && i < station_sites_.size(); ++i) {
        const auto& actor = station_sites_[i].placement.actor;
        if (station_sites_[i].processing() && actor.ObjectId == request->station->ObjectId &&
            actor.ServerId == request->station->ServerId && actor.Randomizer == request->station->Randomizer)
            index = i;
    }
    if (!index)
        return refuse("That station is not here.",
                      request->station ? fmt::format("the 842 names station {:#x}, no processing station",
                                                     request->station->ObjectId)
                                       : std::string("the 842 names no station"));
    const auto& site = station_sites_[*index];
    if (!station_open_to(cs, *index))
        return refuse("That station is not here.", station_label(site) + " is not open to this connection");
    const auto distance = distance_to_station(cs, site);
    if (!distance || *distance > 1000)
        return refuse("You are too far from the station.",
                      distance ? fmt::format("{:.0f} cm from {}", *distance, station_label(site))
                               : std::string("where the player stands is not known"));
    if (refused_while_dead(cs, client_key, type == static_cast<uint8_t>(Status::Claimed) ? "claim a job"
                                                                                        : "cancel a job"))
        return;
    auto* queue = processing_queue(cs, *state);
    if (!queue)
        return refuse("Your processing jobs could not be read.", "character_processing_jobs was not read this session");
    advance_processing_jobs(cs, client_key, *state, *queue, true);
    if (type == static_cast<uint8_t>(Status::Claimed))
        return claim_processing_job(cs, client_key, *state, *index, *queue, craft_id, transaction, request->warehouse);
    cancel_processing_job(cs, client_key, *state, *index, *queue, craft_id, transaction);
}

void GameServer::claim_processing_job_to_warehouse(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                                       size_t index, aoc::world::ProcessingQueue& queue, const aoc::world::ProcessingJob& job,
                                       const std::string& craft_id, const std::string& transaction) {
    using Status = aoc::world::ProcessingJobStatus;
    using Outcome = aoc::world::WarehouseClaimResult::Outcome;
    const auto& site = station_sites_[index];
    const std::string& who = state.identity.name;
    const std::string& id = state.identity.id;
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_processing_request(cs, client_key, who, "claim", callout, why);
    };
    std::vector<aoc::world::WarehouseClaimLine> lines;
    for (const auto& roll : job.item_rolls) lines.push_back({roll.item, roll.quantity, roll.quality, roll.created});
    bool row_gone = false;
    const auto result = processing_warehouse_claim(client_key, lines, static_cast<int64_t>(site.placement.node), [&](aoc::storage::pg::Session& s) {
        const bool removed = aoc::storage::pg::StationProcessingJobStore::remove(s, id, craft_id);
        row_gone = aoc::world::processing_job_row_replayed(job, removed);
        aoc::world::require_station_job_row(job, removed);
    });
    if (result.outcome == Outcome::NoRoom || result.outcome == Outcome::Unavailable)
        return refuse("Not enough inventory space.", "the warehouse refused " + processing_job_text(job) + ": " + result.why);
    if (result.outcome != Outcome::Done) {
        refuse("The station could not give it; the job waits for its claim.",
               "the warehouse claim of " + processing_job_text(job) + " was not stored: " + result.why);
        // Failed: nothing was stored, and the queue in memory is still right (a job only it holds among them). In doubt: the store says
        // whether the claim went in, so the queue is read again from it.
        if (row_gone) cs.processing_jobs_of.clear();   // the row is gone (an earlier claim stored it): the cached job is stale
        if (result.outcome == Outcome::Unknown) {
            spdlog::error("[Craft] {}'s Claim to Warehouse of job {} ENDED IN DOUBT: the jobs are read again from the store", who, craft_id);
            queue.mark_stored(craft_id);   // the store speaks for this job now, never the copy in memory: no second claim of it
            cs.processing_jobs_of.clear();
        }
        return;
    }
    (void)queue.claim(craft_id, transaction, site.job_key);
    const bool shown = send_processing_update(cs, client_key, index, aoc::world::craft_item_state(job, Status::Claimed));
    size_t batches = 0;
    for (const auto& batch : result.batches) {
        if (!send_storage_events(cs, cs.addr, client_key, batch, "Craft", id, true)) break;
        ++batches;
    }
    // The XpRolls, granted now, after the 240s (docs/crafting.md C4, artisan_xp.inl), as a claim into the bags.
    std::string xp_said;
    for (const auto& grant : aoc::world::claim_xp_grants(job.xp_rolls, crafting_recipes())) {
        const auto said = grant.adventuring ? grant_artisan_xp(state, 0, 0, grant.amount, aoc::telemetry::XpSource::Process)
                                            : grant_artisan_xp(state, grant.leveling_type, grant.amount, 0, aoc::telemetry::XpSource::Process);
        xp_said += (xp_said.empty() ? "" : ", ") + said;
    }
    spdlog::info("[Craft] {} claims {} at {}: job {}, into the warehouse of {}: {}; {} of {} batch(es) of storage events (240){}; XpRolls {}: {}",
                 who, processing_job_text(job), station_label(site), craft_id, station_warehouse_node_text(static_cast<uint64_t>(result.node)),
                 result.where, batches, result.batches.size(), shown ? "" : " (the 299 could not be sent)", processing_xp_text(job),
                 xp_said.empty() ? std::string("no XP") : xp_said);
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Process, id, fmt::format("{:#x}", job.recipe), processing_job_text(job), aoc::drop_log::items_of(result.given));
    // A claim is a story quest's SuccessfulProcessingClaim and the Destinies' processing tasks count what it gave, wherever it went.
    story_event(cs, client_key, "SuccessfulProcessingClaim", job.recipe);
    story_items_changed(cs, client_key, "a processing claim");
    for (const auto& [item, quantity, quality] : result.given) destinies_.on_items(client_key, "Process", item, quantity, quality);
}

void GameServer::claim_processing_job(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          size_t index, aoc::world::ProcessingQueue& queue, const std::string& craft_id,
                          const std::string& transaction, bool warehouse) {
    using Status = aoc::world::ProcessingJobStatus;
    const auto& site = station_sites_[index];
    const std::string& who = state.identity.name;
    const std::string& id = state.identity.id;
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_processing_request(cs, client_key, who, "claim", callout, why);
    };
    if (const auto refusal = queue.claimable(craft_id, transaction, site.job_key))
        return refuse(refusal->callout, refusal->why);
    const auto job = *queue.find(craft_id);
    if (warehouse) return claim_processing_job_to_warehouse(cs, client_key, state, index, queue, job, craft_id, transaction);
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    std::vector<uint32_t> quantities;
    for (const auto& roll : job.item_rolls) {
        // Every roll tops up a compatible stack held: the placement start_processing_job's capacity preflight asks the room for.
        outputs.push_back(aoc::world::claim_output(roll.item, roll.quantity, roll.quality, aoc::world::kWorldProcessingClaim));
        quantities.push_back(roll.quantity);
    }
    const uint64_t created = job.item_rolls.empty() ? fdatetime_now_ticks() : job.item_rolls.front().created;
    aoc::items::EquipmentService::CraftResult made;
    bool row_gone = false;
    try {
        // The job's row goes in the transaction that gives its items (the inventory save's companion): a write that fails leaves the items
        // not given and the job there to claim, never the items given and the job still claimable after a restart.
        postgres_inventory().with_companion(
            [&](aoc::storage::pg::Session& session) {
                const bool removed = aoc::storage::pg::StationProcessingJobStore::remove(session, id, craft_id);
                row_gone = aoc::world::processing_job_row_replayed(job, removed);
                aoc::world::require_station_job_row(job, removed);
            },
            [&] {
                postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Process}, [&] {
                    made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity, {}, outputs,
                                                           &GameServer::random_item_instance_id, created);
                });
            });
    } catch (const std::exception& ex) {
        const std::string why = ex.what();
        if (row_gone) {
            // The row is not there: an earlier claim stored it (its reply was lost). Nothing was granted now; the cached job is stale.
            (void)queue.claim(craft_id, transaction, site.job_key);
            cs.processing_jobs_of.clear();   // read again from the store on the next look (the store, not memory, says what is left)
            return refuse("That job is not yours to claim.", "the row of " + processing_job_text(job) + " is already gone: " + why);
        }
        if (!aoc::net::CharacterPersistence::nothing_committed(ex)) {
            // In doubt (the connection died around the COMMIT): the store says whether the items and the row went, so the jobs and the
            // bags are read again from it, as the town and plot claim does (features/crafting/net/processing_jobs.cpp).
            spdlog::error("[Craft] {}'s claim of job {} ENDED IN DOUBT: the jobs and the bags are read again from the store: {}", who,
                          craft_id, why);
            queue.mark_stored(craft_id);   // the store speaks for this job now, never the copy in memory: no second claim of it
            cs.processing_jobs_of.clear();
            postgres_inventory().resync(id);
            cs.equipment_restore_sent = false;
        }
        return refuse(aoc::items::store_says_no_room(why)
                          ? "Your bags have no room for it; the job waits for its claim."
                          : "The station could not give it; the job waits for its claim.",
                      "the inventory refused " + processing_job_text(job) + ": " + why +
                          (why.find("resource bag") != std::string::npos ? " (processed materials go in a worn resource bag)"
                                                                          : ""));
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    refresh_item_casts(cs, cs.addr, client_key);
    (void)queue.claim(craft_id, transaction, site.job_key);
    const bool shown = send_processing_update(cs, client_key, index, aoc::world::craft_item_state(job, Status::Claimed));
    bool described = true;
    const auto batches = send_made_batches(cs, client_key, made, quantities, described);
    if (!described) cs.equipment_restore_sent = false;
    // The XpRolls, granted now, after the 240s (docs/crafting.md C4,
    // artisan_xp.inl): capped when granted, never when rolled.
    std::string xp_said;
    for (const auto& grant : aoc::world::claim_xp_grants(job.xp_rolls, crafting_recipes())) {
        const auto said = grant.adventuring ? grant_artisan_xp(state, 0, 0, grant.amount, aoc::telemetry::XpSource::Process)
                                            : grant_artisan_xp(state, grant.leveling_type, grant.amount, 0, aoc::telemetry::XpSource::Process);
        xp_said += (xp_said.empty() ? "" : ", ") + said;
    }
    spdlog::info("[Craft] {} claims {} at {}: job {}, {}; {} batch(es) of storage events (240){}{}; XpRolls {}: {}",
                 who, processing_job_text(job), station_label(site), craft_id, made_places_text(made), batches,
                 described ? "" : " (the containers go again)", shown ? "" : " (the 299 could not be sent)",
                 processing_xp_text(job), xp_said.empty() ? std::string("no XP") : xp_said);
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Process, id, fmt::format("{:#x}", job.recipe), processing_job_text(job), aoc::drop_log::items_of(made.made));
    // A claim is a story quest's SuccessfulProcessingClaim (1441's "Process
    // Materials"), and what it gives may be a Collect objective's (1110's
    // Coarse Thread): both asked now (story_quests.inl).
    story_event(cs, client_key, "SuccessfulProcessingClaim", job.recipe);
    story_items_changed(cs, client_key, "a processing claim");
    // And the Destinies' processing tasks: what the claim gave (features/destinies).
    for (const auto& item : made.made)
        destinies_.on_items(client_key, "Process", item.variant.item_id, item.quantity, item.creation ? item.creation->quality : 0);
}

void GameServer::cancel_processing_job(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           size_t index, aoc::world::ProcessingQueue& queue, const std::string& craft_id,
                           const std::string& transaction) {
    using Status = aoc::world::ProcessingJobStatus;
    const auto& site = station_sites_[index];
    const std::string& who = state.identity.name;
    const std::string& id = state.identity.id;
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_processing_request(cs, client_key, who, "cancel", callout, why);
    };
    if (const auto refusal = queue.cancellable(craft_id, transaction, site.job_key))
        return refuse(refusal->callout, refusal->why);
    const auto job = *queue.cancelled_job(craft_id, transaction);
    const auto refundable = crafting_settings().processing_cancel_refund == "materials"
                                ? aoc::world::processing_cancel_refund_takes(job.taken, crafting_recipes().recipe(job.recipe))
                                : std::vector<aoc::world::ProcessingTake>{};
    const bool refund = !refundable.empty();
    std::optional<aoc::items::EquipmentService::CraftResult> made;
    std::vector<uint32_t> quantities;
    bool row_gone = false;
    if (refund) {
        std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
        for (const auto& taken : refundable) {
            outputs.push_back(aoc::world::claim_output(taken.item, taken.quantity, taken.quality,
                                                       aoc::world::kWorldProcessingClaim));
            quantities.push_back(taken.quantity);
        }
        try {
            // The refund and the job's row in one transaction, as a claim's (claim_processing_job).
            postgres_inventory().with_companion(
                [&](aoc::storage::pg::Session& session) {
                    const bool removed = aoc::storage::pg::StationProcessingJobStore::remove(session, id, job.craft_id);
                    row_gone = aoc::world::processing_job_row_replayed(job, removed);
                    aoc::world::require_station_job_row(job, removed);
                },
                [&] {
                    postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Process}, [&] {
                        made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity, {}, outputs,
                                                               &GameServer::random_item_instance_id, fdatetime_now_ticks());
                    });
                });
        } catch (const std::exception& ex) {
            if (row_gone) {
                // The row is not there: an earlier cancel stored it (its reply was lost). Nothing was refunded now; the cached job is stale.
                std::vector<aoc::world::ProcessingQueue::Transition> gone;
                [[maybe_unused]] const auto dropped = queue.cancel(job.craft_id, job.transaction, site.job_key, synchronized_seconds(), &gone);
                cs.processing_jobs_of.clear();   // the promotion of a pending job in `gone` is memory only: the store is read again instead
                return refuse("That job is not yours to cancel.", "the row of " + processing_job_text(job) + " is already gone: " + ex.what());
            }
            if (!aoc::net::CharacterPersistence::nothing_committed(ex)) {
                // In doubt (the connection died around the COMMIT): the jobs and the bags are read again from the store (claim_processing_job).
                spdlog::error("[Craft] {}'s cancel of job {} ENDED IN DOUBT: the jobs and the bags are read again from the store: {}", who,
                              job.craft_id, ex.what());
                queue.mark_stored(job.craft_id);   // the store speaks for this job now, never the copy in memory: no second refund of it
                cs.processing_jobs_of.clear();
                postgres_inventory().resync(id);
                cs.equipment_restore_sent = false;
            }
            return refuse("Your bags have no room for the materials; the job was not cancelled.",
                          std::string("the inventory refused the refund: ") + ex.what());
        }
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made->inventory);
    } else {
        // Nothing to give back: nothing for a companion to ride on, so the row goes alone -- and a row that cannot go refuses the cancel
        // (a swallowed failure brought the job back at the next read).
        try {
            processing_job_store().remove(id, job.craft_id);
        } catch (const std::exception& ex) {
            return refuse("The job could not be cancelled; try again in a moment.",
                          std::string("its row could not be deleted: ") + ex.what());
        }
    }
    std::vector<aoc::world::ProcessingQueue::Transition> promoted;
    (void)queue.cancel(job.craft_id, job.transaction, site.job_key, synchronized_seconds(), &promoted);
    const bool shown = send_processing_update(cs, client_key, index, aoc::world::craft_item_state(job, Status::Cancelled));
    bool described = true;
    size_t batches = 0;
    if (made) batches = send_made_batches(cs, client_key, *made, quantities, described);
    if (!described) cs.equipment_restore_sent = false;
    spdlog::info("[Craft] {} cancels {} at {}: job {} was {}; {}{}{}; the reagents and fee are kept", who, processing_job_text(job),
                 station_label(site), job.craft_id, aoc::world::processing_status_name(job.status),
                 refund ? "given back: " + made_places_text(*made)
                        : std::string(crafting_settings().processing_cancel_refund == "materials"
                                          ? (job.taken.empty() ? "nothing was taken to give back"
                                                               : "nothing given back (reagents are kept)")
                                          : "nothing given back (processing_cancel_refund is \"none\")"),
                 refund ? fmt::format(", {} batch(es) (240)", batches) : std::string{},
                 shown ? "" : " (the 299 could not be sent)");
    report_processing_changes(cs, client_key, state, queue, promoted, true, " after the cancel");
}

std::string GameServer::plot_processing_station_text(const std::string& key) {
    const auto place = aoc::net::ProcessingJobs::station_place(key);
    if (!place) return key;
    const auto node_end = key.find(':', std::string_view("station:").size());
    const auto plot_end = key.find(':', node_end + 1);
    auto station = key.substr(plot_end + 1);  // "/Game/.../ProcessingStation_Metalworking_T2.ProcessingStation_Metalworking_T2_C"
    if (const auto last = station.find_last_of("./"); last != std::string::npos) station.erase(0, last + 1);
    return fmt::format("{}, {} (plot {:#x})", city_node_catalog().label(place->first), station,
                       static_cast<uint64_t>(place->second));
}

void GameServer::add_processing_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    table.add({"!jobs", "",
               "lists your processing jobs, at the starting places and in towns: the station, what they make, their state "
               "and the seconds left",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("Character is no longer in the world");
                   std::vector<std::string> lines;
                   auto* queue = processing_queue(cs, *state);
                   if (queue) {
                       advance_processing_jobs(cs, client_key, *state, *queue, true);
                       const double clock = synchronized_seconds();
                       for (const auto& job : queue->jobs())
                           lines.push_back(fmt::format("{}: {} ({}), {}{}", processing_station_text(job.station),
                                                       processing_job_text(job),
                                                       crafting_recipes().recipe(job.recipe)
                                                           ? crafting_recipes().recipe(job.recipe)->name
                                                           : fmt::format("{:#x}", job.recipe),
                                                       aoc::world::processing_status_name(job.status),
                                                       job.status == aoc::world::ProcessingJobStatus::InProgress
                                                           ? fmt::format(", {:.0f} s left", job.seconds_left(clock))
                                                           : job.status == aoc::world::ProcessingJobStatus::Pending
                                                                 ? fmt::format(", {:.0f} s once it starts", job.duration)
                                                                 : std::string(", claim it at the station")));
                   }
                   // A town's or plot's: the recipe, its state and every roll its claim gives, byproducts among them
                   // (fixed when it was queued, docs/crafting.md "Byproducts at every station").
                   std::string plot_unread;
                   if (plot_actors_) {
                       try {
                           using Status = aoc::net::ProcessingJobs::Status;
                           for (const auto& job : processing_jobs().listed(client_key)) {
                               const auto* recipe = catalogs_.crafting_recipes(config_.design_directory).find(job.recipe);
                               std::string gives;
                               for (const auto& [item, quantity, quality] : job.rolls)
                                   gives += fmt::format("{}{} x{} q{}", gives.empty() ? "" : ", ", item_display_name(item), quantity, quality);
                               lines.push_back(fmt::format(
                                   "{}: {} x{}, {}{}; gives {}", plot_processing_station_text(job.station_key),
                                   recipe ? recipe->name : fmt::format("{:#x}", job.recipe), job.quantity,
                                   job.status == Status::Pending      ? "Pending"
                                   : job.status == Status::InProgress ? "InProgress"
                                                                      : "Complete",
                                   job.status == Status::InProgress ? fmt::format(", {:.0f} s left", job.seconds_left)
                                   : job.status == Status::Pending  ? fmt::format(", {:.0f} s once it starts", job.seconds_left)
                                                                    : std::string(", claim it at the station"),
                                   gives.empty() ? std::string("nothing") : gives));
                           }
                       } catch (const std::exception& ex) {
                           plot_unread = ex.what();
                       }
                   }
                   if (!queue) in.reply("Your processing jobs at the starting places could not be read; try again in 30 s");
                   if (!plot_unread.empty()) in.reply("Your processing jobs in towns could not be read: " + plot_unread);
                   if (lines.empty()) {
                       if (queue && plot_unread.empty()) in.reply("No processing jobs");
                       return;
                   }
                   in.reply(fmt::format("{} processing job(s):", lines.size()));
                   for (const auto& line : lines) in.reply(line);
               }});
    table.add({"!finishjobs", "",
               "makes every processing job of yours done now, at the starting places and in towns, to claim at its station",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("Character is no longer in the world");
                   size_t done = 0;
                   if (auto* queue = processing_queue(cs, *state)) {
                       const auto changes = queue->finish_all(synchronized_seconds());
                       report_processing_changes(cs, client_key, *state, *queue, changes, true, " (!finishjobs)");
                       done = changes.size();
                   } else {
                       in.reply("Your processing jobs at the starting places could not be read; try again in 30 s");
                   }
                   // A town's or plot's: stored done now; the next heartbeat's tick pushes each one's 299 (Complete, with
                   // its rolls) to a window that was told of it, as for a job that ends on the clock.
                   size_t in_towns = 0;
                   if (plot_actors_) {
                       try {
                           in_towns = processing_jobs().finish_all(client_key).size();
                       } catch (const std::exception& ex) {
                           in.reply(std::string("Your processing jobs in towns could not be read: ") + ex.what());
                       }
                   }
                   done += in_towns;
                   in.reply(done == 0 ? std::string("No job was under way")
                                      : fmt::format("{} job(s) done now{}: claim them at their stations", done,
                                                    in_towns ? fmt::format(", {} of them in towns", in_towns) : std::string()));
               }});
    table.add({"!clearjobs", "", "deletes every processing job of yours, giving nothing back",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("Character is no longer in the world");
                   auto* queue = processing_queue(cs, *state);
                   if (!queue) return in.reply("Your processing jobs could not be read; try again in 30 s");
                   size_t shown = 0;
                   const auto jobs = queue->jobs();
                   for (const auto& job : jobs) {
                       // The window drops a row on its Cancelled 299.
                       const auto site = processing_site_of(job.station);
                       if (site && station_open_to(cs, *site) &&
                           send_processing_update(cs, client_key, *site,
                                                  aoc::world::craft_item_state(job, aoc::world::ProcessingJobStatus::Cancelled)))
                           ++shown;
                   }
                   queue->clear();
                   int stored = 0;
                   try {
                       stored = processing_job_store().remove_all(state->identity.id);
                   } catch (const std::exception& ex) {
                       spdlog::warn("[Craft] {}'s jobs could not be deleted from the store: {}", state->identity.name,
                                    ex.what());
                   }
                   spdlog::info("[Craft] A game master clears {}'s {} processing job(s) (!clearjobs): {} stored row(s) "
                                "deleted, {} window row(s) cancelled, nothing given back",
                                state->identity.name, jobs.size(), stored, shown);
                   in.reply(fmt::format("{} job(s) deleted, nothing given back", jobs.size()));
               }});
    add_process_command(table, cs, client_key);
}

void GameServer::add_process_command(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    // Development commands run for a GM whose account holds commands.dev: the power check before every line (in game
    // and from the GM console, features/gm_tools/data/command_catalog.h) decides, not the AOC_DEV_TOOLS switch, so they
    // work on a live server for the developers and admins it is granted to (2026-11-10).
    const bool dev_tools_enabled = true;
    table.add_dev_command(
        {"!process", "<recipe name|0xid> [units]",
         "queues a processing job at the nearest processing station from your bags, as the client's Process does; the "
         "reply gives its Duration",
         [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
             namespace emit = aoc::protocol::emit;
             if (in.empty())
                 return in.reply("Usage: !process <recipe name|0xid> [units], at a processing station, e.g. !process "
                                 "LumberMilling_T1_Timber_Oak 80 (!giverecipe gives the materials)");
             uint32_t units = 1;
             size_t words = in.size();
             if (in.size() > 1 && in.number(in.size() - 1)) {
                 units = *in.number(in.size() - 1);
                 --words;
             }
             if (!units || units > 1000) return in.reply("Units are 1 to 1000");
             const auto state = character_states_.snapshot(client_key);
             if (!state) return in.reply("Character is no longer in the world");
             if (!cs.position_current) return in.reply("Where you stand is not known yet");
             // The nearest processing station of either kind: a starting place's, or a town's or plot's.
             std::optional<size_t> site_index;
             double site_cm = 0;
             for (size_t i = 0; i < station_sites_.size(); ++i) {
                 if (!station_sites_[i].processing()) continue;
                 const auto distance = distance_to_station(cs, station_sites_[i]);
                 if (!distance || (site_index && *distance >= site_cm)) continue;
                 site_index = i;
                 site_cm = *distance;
             }
             std::optional<std::pair<aoc::net::PlotActors::Station, double>> bench;
             if (plot_actors_) bench = plot_actors_->nearest_station(*cs.position_current, true);
             if (!site_index && !bench) return in.reply("No processing station stands in this world");
             const bool at_bench = bench && (!site_index || bench->second < site_cm);
             // Where it stands too, for a bot that has to be sent there (!tp) when it is out of reach.
             std::array<double, 3> spot{};
             if (at_bench) {
                 spot = bench->first.at;
             } else {
                 const auto& placement = station_sites_[*site_index].placement;
                 spot = {placement.x_cm, placement.y_cm, placement.z_cm};
             }
             const std::string where =
                 fmt::format("{} (at {:.0f} {:.0f} {:.0f}, {:.1f} m away)",
                             at_bench ? plot_processing_station_text(bench->first.key) : station_label(station_sites_[*site_index]),
                             spot[0], spot[1], spot[2], (at_bench ? bench->second : site_cm) / 100.0);
             // The recipe, among the ones that station's planner reads: the starting places' station recipes, or the
             // export a town's bench crafts from; and its general costs as the 943 names them.
             const auto text = in.join(0, words);
             const auto ambiguous = [&](size_t count, const std::string& names) {
                 return in.reply(count == 0 ? fmt::format("No recipe \"{}\" at {}; !recipes lists a starting place's", text, where)
                                            : fmt::format("{} recipes match \"{}\": {}", count, text, names));
             };
             std::vector<aoc::world::ProcessRequestCost> costs;
             uint64_t recipe_id = 0;
             std::string recipe_name;
             double base_s = 0;
             if (at_bench) {
                 const auto found = catalogs_.crafting_recipes(config_.design_directory).named(text);
                 if (found.size() != 1) {
                     std::string names;
                     for (size_t i = 0; i < found.size() && i < 8; ++i) names += (names.empty() ? "" : ", ") + found[i]->name;
                     return ambiguous(found.size(), names);
                 }
                 const auto& recipe = *found.front();
                 for (const auto& cost : recipe.costs) {
                     if (cost.kind == aoc::world::CraftingCost::Kind::General) costs.push_back({cost.item, {}, cost.min_rarity});
                     else if (cost.kind == aoc::world::CraftingCost::Kind::Tag) costs.push_back({0, cost.tags, cost.min_rarity});
                 }
                 recipe_id = recipe.id;
                 recipe_name = recipe.name;
                 base_s = recipe.duration_ms / 1000.0 * units;
             } else {
                 const auto found = crafting_recipes().named(text);
                 if (found.size() != 1) {
                     std::string names;
                     for (size_t i = 0; i < found.size() && i < 8; ++i) names += (names.empty() ? "" : ", ") + found[i]->name;
                     return ambiguous(found.size(), names);
                 }
                 const auto& recipe = *found.front();
                 for (const auto& cost : recipe.general) costs.push_back({cost.item, cost.tags, cost.min_rarity});
                 recipe_id = recipe.id;
                 recipe_name = recipe.name;
                 base_s = recipe.base_duration_s * units * crafting_settings().processing_time_scale;
             }
             std::optional<aoc::items::InventorySnapshot> inventory;
             try {
                 inventory = inventory_repository().load(state->identity.id);
             } catch (const std::exception& ex) {
                 return in.reply(std::string("Your bags could not be read: ") + ex.what());
             }
             if (!inventory) return in.reply("The store holds no inventory for this character");
             emit::StartCraft craft;
             craft.station = at_bench ? bench->first.actor : station_sites_[*site_index].placement.actor;
             static std::mt19937_64 draws{aoc::util::random_seed64()};
             std::array<uint32_t, 4> transaction{};
             while (transaction == std::array<uint32_t, 4>{})
                 for (auto& word : transaction) word = static_cast<uint32_t>(draws());
             craft.transaction = transaction;
             craft.recipe = recipe_id;
             craft.quantity = units;
             auto selections = aoc::world::process_request_selections(costs, *inventory, recipe_craft_items());
             craft.general = std::move(selections.general);
             craft.tags = std::move(selections.tags);
             craft.use_exact = true;
             const auto wire = emit::CraftingCodec::start_craft_parameters(craft);
             const auto read = emit::CraftingCodec::read_start_craft(wire.data(), (wire.bit_pos() + 7) / 8, 0, wire.bit_pos());
             if (!read || !(*read == craft))
                 return in.reply(fmt::format("No client could send that 943 ({} general and {} tag entries)", craft.general.size(),
                                             craft.tags.size()));
             const auto not_queued = [&](const char* tag) {
                 in.reply(fmt::format("{} x{} was not queued at {}: the {} line of the log says why", recipe_name, units,
                                      where, tag));
             };
             if (!at_bench) {
                 // handle_start_craft's own order: a dead player's 943 is refused before the job is planned.
                 if (refused_while_dead(cs, client_key, "craft")) return in.reply("You are dead: nothing was queued");
                 const size_t index = *site_index;
                 start_processing_job(cs, client_key, *state, index, *read);
                 auto* queue = processing_queue(cs, *state);
                 const auto* job = queue ? queue->find_transaction(emit::CraftingCodec::transaction_hex(transaction)) : nullptr;
                 if (!job) return not_queued("[Craft]");
                 return in.reply(fmt::format("{} x{} queued at {}: {}, Duration {} s (BaseDuration x Quantity {} s); "
                                             "the [Craft] queues line of the log has the rest",
                                             recipe_name, units, where, aoc::world::processing_status_name(job->status),
                                             job->duration, static_cast<float>(base_s)));
             }
             station_craft().start(cs, client_key, wire.data(), wire.bit_pos(), 0, std::chrono::steady_clock::now());
             std::optional<emit::CraftItemState> queued;
             try {
                 const auto hex = emit::GuidHex::format(transaction);
                 for (const auto& job : processing_jobs().states(client_key, bench->first))
                     if (job.client_transaction_id == hex) queued = job;
             } catch (const std::exception& ex) {
                 return in.reply(std::string("The town's jobs could not be read: ") + ex.what());
             }
             if (!queued) return not_queued("[Processing] (or [Crafting])");
             in.reply(fmt::format("{} x{} queued at {}: {}, Duration {} s (BaseDuration x Quantity {} s); the "
                                  "[Processing] queues line of the log has the rest",
                                  recipe_name, units, where, emit::processing_job_status_name(queued->status),
                                  queued->duration, static_cast<float>(base_s)));
         }},
        dev_tools_enabled);
}

