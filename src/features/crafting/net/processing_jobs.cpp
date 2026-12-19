#include "features/crafting/net/processing_jobs.h"

#include "storage/postgres/connection.h"
#include "features/anticheat/data/rules.h"
#include "features/anticheat/data/suspect.h"
#include "items/store_refusal.h"
#include "features/crafting/data/recipe_distribution.h"
#include "features/crafting/data/output_capacity.h"
#include "util/random_hex.h"
#include "world/artisan_rating.h"
#include "world/baghorn_husbandry_gate.h"
#include "world/processing_ratings.h"
#include "world/processing_time.h"

#include <set>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <tuple>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::CraftItemState;
using aoc::protocol::emit::ProcessingRequest;
using aoc::storage::pg::ProcessingJobRecord;

namespace {

constexpr double kMillisecondsPerSecond = 1000.0;

// What a refused 943 tells the player (IStationCraftSink::refuse_craft): the words of the world's own processing stations, the rest are StationCraft's (kCallout*, the plan's own callouts).
// Retail's are NOT IN THE SOURCES (no capture shows a refusal, docs/crafting-wire.md "Rules").
constexpr const char* kCalloutNotTaken = "The station could not take the materials; nothing was queued.";   // processing_jobs.inl:314 and :317
constexpr const char* kCalloutPurseUnreadQueued = "Your purse could not be read; nothing was queued.";   // processing_jobs.inl:287: the stored wallet was not read this session
// What a claim that stops before its last roll tells the player: the starting places' words for a claim refused (processing_jobs.inl:641-642, claim_processing_job). Only a failed write stops a claim
// part way now (the whole set is asked to fit first, below: retail's all or nothing); what went in stays in, and the rest waits on the job.
constexpr const char* kCalloutClaimNoRoom = "Your bags have no room for it; the job waits for its claim.";
constexpr const char* kCalloutClaimNotGiven = "The station could not give it; the job waits for its claim.";
// A Claim to Warehouse the listed warehouse cannot take whole, or with no warehouse listed: the retail server's own refusal of one,
// NSLOCTEXT("UI", "UnableToProcessRequest", ...) in its 842 handler (protocol-ref, research-client 4); no 299, the job stays. Which RPC carries
// it on retail's wire is UNKNOWN: this is the callout every station refusal here uses.
constexpr const char* kCalloutWarehouseNoRoom = "Not enough inventory space.";

double end_of(const ProcessingJobRecord& job) { return job.effective_start + job.state.duration; }

// A draw in [0, 1) for the byproduct rolls when no test set its own: one engine, seeded as the starting places' is
// (processing_jobs.inl, `rolls`).
double random_draw() {
    static std::mt19937_64 engine{aoc::util::random_seed64()};
    return std::uniform_real_distribution<double>(0.0, 1.0)(engine);
}

// A refund has begun on the job (settle_orphans): it dropped the rolls, and not all the job took is back yet. Until
// then a job always has a roll: StationCraft::plan refuses a recipe without outputs, and the queue rolls each one.
bool refunding(const ProcessingJobRecord& job) { return job.state.item_rolls.empty() && !job.taken.empty(); }

// A grant of `item` that failed with the job already written: whether it wrote any of the item first, read back
// against `before`. grant_up_to commits a resource's stacks together and hands a backpack item's later stack that
// fails back as a partial grant, so a grant that throws has written nothing; the read-back does not lean on that. An
// inventory that cannot be read counts as written, so nothing is paid twice.
bool wrote_any(IProcessingJobsSink& sink, const std::string& player_id, uint64_t item,
               const aoc::items::InventorySnapshot& before) {
    const auto count = [item](const aoc::items::InventorySnapshot& inventory) {
        uint64_t n = 0;
        inventory.for_each_carried([&](const aoc::items::ItemInstance& stack) {
            if (stack.variant.item_id == item) n += stack.quantity;
        });
        return n;
    };
    try {
        const auto now = sink.inventory(player_id);
        return !now || count(*now) != count(before);
    } catch (const std::exception&) {
        return true;
    }
}

// Nothing is left on the row: no rolls, no XP and nothing owed. A claim or a refund that gave it all and whose delete
// failed leaves one in the store. It is done: never shown, queued behind, moved up, claimed or cancelled. A claimed
// row that still holds its XP rolls (their write failed) is not spent: its next claim pays them.
bool spent(const ProcessingJobRecord& job) {
    return job.state.item_rolls.empty() && job.state.xp_rolls.empty() && job.taken.empty();
}

// On its station's queue: in the 192, counted by the queue, claimable and cancellable. Neither a job a refund has
// begun on (`refunding`) nor a spent one.
bool on_queue(const ProcessingJobRecord& job) { return !refunding(job) && !spent(job); }

// Non-reagent stacks eligible for a player cancel refund under `processing_cancel_refund` = "materials" (#1537).
// Keeps fixed reagents (and fee); orphan station loss (`settle_orphans`) still refunds all of `job.taken`.
// Legacy rows stored before the `:r` reagent flag fall back to filtering consumed Fixed-only costs of `recipe`.
std::vector<aoc::storage::pg::ProcessingJobTaken> cancel_refund_takes(const ProcessingJobRecord& job,
                                                                      const aoc::world::CraftingRecipe* recipe) {
    const bool tagged = std::any_of(job.taken.begin(), job.taken.end(),
                                    [](const aoc::storage::pg::ProcessingJobTaken& t) { return t.reagent; });
    std::set<uint64_t> fixed_only;
    if (!tagged && recipe) {
        std::set<uint64_t> general_items;
        for (const auto& cost : recipe->costs)
            if (cost.kind == aoc::world::CraftingCost::Kind::General) general_items.insert(cost.item);
        for (const auto& cost : recipe->costs)
            if (cost.kind == aoc::world::CraftingCost::Kind::Fixed && cost.consume && !general_items.contains(cost.item))
                fixed_only.insert(cost.item);
    }
    std::vector<aoc::storage::pg::ProcessingJobTaken> out;
    for (const auto& take : job.taken) {
        if (take.reagent || fixed_only.contains(take.item_id)) continue;
        out.push_back(take);
    }
    return out;
}

}  // namespace

ProcessingJobs::Status ProcessingJobs::status_at(const ProcessingJobRecord& job, double now) {
    if (now < job.effective_start) return Status::Pending;
    return now < end_of(job) ? Status::InProgress : Status::Complete;
}

CraftItemState ProcessingJobs::wire_state(const ProcessingJobRecord& job, double now) {
    auto state = job.state;  // start_time: the queue time
    const auto status = status_at(job, now);
    state.status = static_cast<uint8_t>(status);
    // Decode of the sanding captures: a Pending job's StartTime is its queue time (f910 vs f206),
    // a running or finished one shows the time it started.
    if (status != Status::Pending) state.start_time = job.effective_start;
    if (status != Status::Complete) {
        state.xp_rolls.clear();
        state.item_rolls.clear();
    }
    return state;
}

namespace {
// One roll per item and quality, the quantities added up: a job's ItemRolls as the world stations keep them
// (world/processing_jobs.h roll_processing_items; a claim of Sand x68 went through live at Aven's End, 2026-10-12).
// Split into MaxStackSize pieces, a Vhalgadim Lumber Milling job of 82 units (ten rolls) was never claimed: the client
// sent no 842 for Inventory, the resource bag or the warehouse (player report, live 2026-10-12). The claim splits a
// roll into stacks itself (EquipmentService::grant_up_to). Jobs stored split before this are merged when read.
void merge_rolls(std::vector<aoc::protocol::emit::PlainItemWireState>& rolls) {
    std::vector<aoc::protocol::emit::PlainItemWireState> merged;
    for (auto& roll : rolls) {
        auto same = std::find_if(merged.begin(), merged.end(), [&](const auto& m) {
            return m.instance.variant.item_id == roll.instance.variant.item_id && m.quality == roll.quality;
        });
        if (same == merged.end()) {
            merged.push_back(std::move(roll));
            continue;
        }
        same->quantity += roll.quantity;
        same->instance.quantity = same->quantity;
    }
    rolls = std::move(merged);
}

// The bags after the first `n` rolls of a claim that gave them all in one stored step: what the later rolls made taken back off
// (CraftResult::without_made), so a 240 a roll tells the claim as before. A share is a roll's by item and quality (merge_rolls leaves
// one roll an item and quality).
aoc::items::InventorySnapshot after_rolls(const aoc::items::EquipmentService::CraftResult& made,
                                          const std::vector<aoc::protocol::emit::PlainItemWireState>& rolls, size_t n) {
    if (n >= rolls.size()) return made.inventory;
    auto later = made;
    std::erase_if(later.made, [&](const aoc::items::ItemInstance& share) {
        return std::any_of(rolls.begin(), rolls.begin() + static_cast<std::ptrdiff_t>(n), [&](const auto& roll) {
            return roll.instance.variant.item_id == share.variant.item_id && (!share.creation || share.creation->quality == roll.quality);
        });
    });
    return later.without_made();
}
}  // namespace

ProcessingJobs::Records& ProcessingJobs::jobs_of(const std::string& client_key, const std::string& character_id) {
    owner_[client_key] = character_id;
    auto it = jobs_.find(character_id);
    if (it == jobs_.end()) {
        it = jobs_.emplace(character_id, sink_.load_jobs(character_id)).first;
        for (auto& job : it->second) merge_rolls(job.state.item_rolls);
    }
    return it->second;
}

void ProcessingJobs::adopt_legacy(Records& jobs, const IStationCraftSink::Station& station) {
    if (station.spawn_key == station.key) return;
    for (auto& job : jobs) {
        if (job.station_key != station.spawn_key) continue;
        job.station_key = station.key;
        try {
            sink_.save_job(job);
        } catch (const std::exception& ex) {
            spdlog::warn("[Processing] job {} could not be moved to the station key {}: {}", job.state.craft_id, station.key, ex.what());
        }
    }
}

void ProcessingJobs::forget(const std::string& client_key) {
    next_orphan_check_.erase(client_key);
    told_.erase(client_key);
    const auto owner = owner_.find(client_key);
    if (owner == owner_.end()) return;
    const auto character = owner->second;
    owner_.erase(owner);
    // Another connection of the same character keeps the cache; the store has every job either way.
    const bool shared = std::any_of(owner_.begin(), owner_.end(), [&](const auto& other) { return other.second == character; });
    if (!shared) jobs_.erase(character);
}

void ProcessingJobs::queue(ClientState& cs, const std::string& client_key, const IStationCraftSink::Player& player,
                           const IStationCraftSink::Station& station,
                           const aoc::protocol::emit::StartCraftRequest& request) {
    try {
        queue_job(cs, client_key, player, station, request);
    } catch (const std::exception& ex) {
        spdlog::warn("[Processing] {}: queue of {:#x} failed: {}", client_key, request.recipe, ex.what());
    }
}

void ProcessingJobs::queue_job(ClientState& cs, const std::string& client_key, const IStationCraftSink::Player& player,
                               const IStationCraftSink::Station& station,
                               const aoc::protocol::emit::StartCraftRequest& request) {
    // Every refusal is told: the callout alone, no 174 -- a processing station's window holds no craft under way to interrupt (crafting_stations.inl:733-735, GameServer::refuse_craft); the log line is ours.
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        spdlog::warn("[Processing] {}: 943 for {:#x} refused: {}", client_key, request.recipe, why);
        sink_.refuse_craft(cs, client_key, callout, why, false);
    };
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = sink_.inventory(player.id);
    } catch (const std::exception& ex) {
        return refuse(StationCraft::kCalloutBagsUnread, fmt::format("the inventory was not read: {}", ex.what()));   // processing_jobs.inl:283
    }
    if (!inventory) return refuse(StationCraft::kCalloutBagsUnread, "no stored inventory");   // processing_jobs.inl:285
    // A stored wallet that was not read this session reads as a purse of 0: whatever the fee, the job is refused in the purse's words and not planned against it (processing_jobs.inl:286-287).
    if (!sink_.wallet_ready(player.id)) return refuse(kCalloutPurseUnreadQueued, "the stored wallet was not read this session");
    const auto copper = sink_.copper(player.id);
    // The station record's MaximumBatchQuantityFormula bounds one order (250 at nearly every processing station);
    // StationCraft::plan holds every order to 1..kMaxQuantity besides.
    if (const auto most = sink_.max_batch(station); most && request.quantity > 0 && static_cast<uint32_t>(request.quantity) > *most)
        return refuse(fmt::format("A job is 1 to {} units.", *most),  // the world's words (processing_jobs.inl, queue)
                      fmt::format("quantity {} is more than {} makes at once ({})", request.quantity, station.key, *most));
    if (const auto station_why = aoc::world::BaghornHusbandryGate::station_refusal(
            request.recipe, station.class_path, sink_.baghorn_requires_master_husbandry()))
        return refuse(*station_why, fmt::format("recipe {:#x} is restricted to Master Animal Husbandry stations (station {})",
                                                request.recipe, station.class_path));
    // A recipe of more distinct outputs than a job can hold could never be loaded again: told as a recipe that cannot be crafted here, before the capacity scenarios are walked (world/recipe_craft.h:300).
    if (const auto* made = recipes_.find(request.recipe)) {
        std::set<uint64_t> distinct;
        for (const auto& output : made->outputs) distinct.insert(output.item);
        if (distinct.size() > aoc::protocol::emit::CraftItemStateCodec::kMaxRolls)
            return refuse(StationCraft::kCalloutNotCraftable, fmt::format("{} rolls are more than a job can hold", distinct.size()));
        // A crate is never queued (asked again on the plan below): asked before the capacity scenarios, which would tell it as a full bag.
        for (const auto& output : made->outputs)
            if (aoc::items::carried_on_back(definitions_, output.item))
                return refuse(StationCraft::kCalloutNotCraftable, made->name + " makes a crate, which goes onto the back and never into a processing job's goods");
    }
    const auto tax = sink_.station_tax(player.id, station);
    // Retail's AProcessingStationActor::CanPlayerCraft (protocol-ref -> protocol-ref(..., edx=0)) skips
    // Failed_InventorySpace (protocol-ref: cmp dil, 1; jne protocol-ref): only AFastCraftingActor checks bag
    // space before starting. Still run StationCraft::preflight to validate recipe metadata, reachable MAIN
    // selections, checked output-count overflow, inputs, and fee before RNG or job load; claim-time bag and
    // warehouse room checks remain authoritative (#1584/#1589/#1592/#1596/#1603).
    const auto checked = StationCraft::preflight(recipes_, definitions_, *inventory, copper, request, tax,
        [](const CraftPlan&) -> std::optional<std::string> { return std::nullopt; });
    if (!checked.plan) return refuse(checked.callout, checked.refusal);
    // The preflight plan is a witness, never the selected reward. Draw only after all scenarios fit.
    const auto planned = StationCraft::plan(recipes_, definitions_, *inventory, copper, request, tax, uniform_);
    if (!planned.plan) return refuse(planned.callout, planned.refusal);
    const auto& plan = *planned.plan;
    const auto& recipe = *plan.recipe;
    // A crate goes onto the back or nowhere (StationCraft::finish puts a crafted one into slot 53), and a job's goods are claimed into the bags: a crate is never queued. No processing recipe makes one -- the 18
    // crate recipes the station definitions list are all fast_craft (design/crafting-station-recipes.json) -- so this only keeps a crate out of the backpack should the data ever route one here.
    if (std::any_of(plan.outputs.begin(), plan.outputs.end(), [](const CraftPlan::Output& output) { return output.crate; }))
        return refuse(StationCraft::kCalloutNotCraftable, recipe.name + " makes a crate, which goes onto the back and never into a processing job's goods");

    // Inference: the rolls are fixed now, as the 192 of a finished job carries them; one item roll per item, its
    // whole quantity (merge_rolls; retail's 240 for 250 red ink came as 13 storage events at the claim, how retail
    // lists such a job's rolls in the 192 is not captured). XpRolls: Guid 0 and TypeId = the leveling type
    // (0: Adventuring) -- retail's ids (f424) are not decoded (docs/crafting-wire.md, "Processing stations").
    // XP times Quantity is an inference (lumbermill 1340 / 1120 for 10 units).
    CraftItemState state;
    state.recipe_id = recipe.id;
    state.quantity = static_cast<int32_t>(plan.quantity);
    state.general = request.general;
    state.tags = request.tags;
    state.client_transaction_id = request.transaction_id;
    state.craft_id = sink_.new_item_id();
    // The duration: the recipe's per unit times Quantity, times its DurationFormula's Artisan_Processing_<Prof>_Time on
    // the crafter's sheet now, one float product (world/processing_time.h; docs/crafting.md "Processing Speed"): retail's
    // lumbermill f424 is 300 x 0.78416663 = 235.25 s for 10 oak at a rating sum of 450, and all 13 retail jobs with a
    // rating fit it bit for bit. Fixed here, as retail's 299 at the queue already carries it; nothing reads it again.
    // No processing_time_scale on this path (the starting places' alone).
    const auto input = sink_.sheet_input(player.id);
    const auto design = sink_.stat_design();
    const auto speed = aoc::world::processing_speed(processing_speed_on_, recipe.duration_formula, design.get(), input);
    state.duration = aoc::world::processing_job_duration(recipe.duration_ms / kMillisecondsPerSecond * plan.quantity, speed.factor);
    state.uses_exact_items = request.use_exact_items;
    state.player_level_at_queue = input ? static_cast<int32_t>(input->level) : kLevelWithoutSheet;
    for (const auto& award : experience_.amounts(client_key, player.id, recipe, plan.output_item, plan.output_quality, plan.quantity))
        state.xp_rolls.push_back({0, award.leveling_type, award.amount});
    const auto created = sink_.now_ticks();
    // The crafter's Processing Quantity and Rarity at the queue (docs/crafting.md "Processing ratings at every station"):
    // the recipe's QualityFormula and QuantityFormula name Artisan_Processing_<Prof>_Rarity and _Quantity (CacheDB t73),
    // read as the starting places read them (world/processing_ratings.h, develop's 9fe12b877) at the job's base quality
    // -- the first output's --, and every item of every output and byproduct rolled with them by the starting places'
    // own rule (world/processing_jobs.h roll_rated_count): an upgrade to the next band's floor, an extra item. Fixed here
    // with the rolls; with no rating both chances are 0, nothing is drawn and the rolls are as before.
    // AOC_BENCH_PROCESSING_RATINGS=off reads nothing.
    const uint32_t base_quality = plan.output_quality.value_or(definitions_.at(plan.output_item).default_quality);
    const auto ratings = aoc::world::processing_ratings(processing_ratings_on_, recipe, design.get(), input, base_quality);
    const std::function<double()> draw = uniform_ ? uniform_ : std::function<double()>(random_draw);
    const auto roll_out = [&](uint64_t item, uint32_t count, uint32_t quality) {
        const auto upgraded = definitions_.canonical_quality(item, ratings.effects.upgraded_quality);
        const auto rolled = aoc::world::roll_rated_count(count, quality, upgraded, ratings.effects, draw);
        for (const auto& [at, made] : {std::pair{quality, rolled.at_quality}, std::pair{upgraded, rolled.at_upgraded}}) {
            if (!made) continue;
            aoc::protocol::emit::PlainItemWireState roll;
            roll.instance = {sink_.new_item_id(), {item, 0}, aoc::items::ItemCreationState{at, 0.0f, created}, made};
            roll.quantity = made;
            roll.quality = at;
            roll.creation_time = created;
            state.item_rolls.push_back(std::move(roll));
        }
    };
    for (const auto& output : plan.outputs) {
        if (!output.count) continue;
        roll_out(output.item, output.count,
                 definitions_.canonical_quality(output.item, output.quality.value_or(definitions_.at(output.item).default_quality)));
    }
    // The byproducts: the recipe's t99 table rolled once a unit, at the job's base quality -- the first output's, as the
    // starting places' stations give every roll of a job one quality (world/processing_jobs.h roll_processing_items).
    // INFERRED: retail's one Crush Granite claim with a byproduct gave Raw Copper x1 q1 beside Sand x1 q1
    // (design generator:45-46), a Common job, where the job's quality and Copper's own default are
    // both 1; what quality retail gives the byproducts of an Uncommon or better job is UNKNOWN. No quality planned (no
    // general cost weighed): the item's own default.
    if (recipe.distribution)
        for (const auto& byproduct : aoc::world::roll_recipe_distribution(*recipe.distribution, static_cast<uint32_t>(plan.quantity), draw))
            roll_out(byproduct.item, static_cast<uint32_t>(byproduct.count),
                     definitions_.canonical_quality(byproduct.item,
                                                    plan.output_quality.value_or(definitions_.at(byproduct.item).default_quality)));
    merge_rolls(state.item_rolls);
    // The stored state decodes with the codec's bound; a job past it could never be read back.
    if (state.item_rolls.size() > aoc::protocol::emit::CraftItemStateCodec::kMaxRolls)
        return refuse(StationCraft::kCalloutNotCraftable, fmt::format("{} rolls are more than a job can hold", state.item_rolls.size()));   // world/recipe_craft.h:300

    ProcessingJobRecord job;
    job.character_id = player.id;
    job.station_key = station.key;
    // What each job is now (the queue_size check below, the new job's first 299) is read on the clock as it is, as the
    // tick, the claim and a cancel read it; only the new job's StartTime is floored (captured StartTimes are whole seconds
    // on retail's clock). A job the crafter's Processing Speed shortened ends at a fractional second, so on a floored
    // clock it would still run for up to a second after the tick had told it Complete.
    const double now = sink_.synchronized_seconds();
    state.start_time = std::floor(now);
    job.effective_start = state.start_time;
    auto& jobs = jobs_of(client_key, player.id);
    adopt_legacy(jobs, station);
    // The station definition's queue_size bounds the Pending jobs behind the running one, as at the starting places'
    // stations (world/processing_jobs.h admits: refused only when one runs and the waiting fill the size).
    if (const auto cap = sink_.queue_size(station)) {
        size_t pending = 0;
        bool running = false;
        for (const auto& other : jobs) {
            if (other.station_key != station.key || !on_queue(other)) continue;
            const auto status = status_at(other, now);
            pending += status == Status::Pending;
            running = running || status == Status::InProgress;
        }
        if (running && pending >= *cap) {
            const auto why = fmt::format("one job runs and {} wait at {}, the station's queue_size is {}", pending, station.key, *cap);
            // The starting places' stations tell a full queue in these words (world/processing_jobs.h:432, processing_jobs.inl:277-278); the log line is ours.
            return refuse("This station's queue is full.", why);
        }
    }
    for (const auto& other : jobs)
        if (other.station_key == station.key && on_queue(other)) job.effective_start = std::max(job.effective_start, end_of(other));
    for (const auto& other : jobs) job.seq = std::max(job.seq, other.seq);
    ++job.seq;
    job.state = std::move(state);
    // The output and quality the XpRolls above were read at, which the claim reads its XP at again (`awards_of`): an
    // upgraded roll can head the rolls, and a claim that stopped part way leaves only the rest. The quality as the
    // output's base roll carries it (`canonical_quality` keeps its band, so the XP is the XpRolls' own).
    // The base output and quality the queue-time XpRolls were computed for, retained in the stored row for history
    // and wire compatibility; claims pay the stored `xp_rolls` directly (`awards_of`, #1512).
    job.base = aoc::storage::pg::ProcessingJobBase{plan.output_item, definitions_.canonical_quality(plan.output_item, base_quality)};
    // What the job takes, as it was (item, quality, count, reagent flag): refunded in full if its station is gone
    // before a claim pays from it (`settle_orphans`), and non-reagent materials refunded on player cancel (#1537).
    // Stored on the row in the same transaction as the take.
    for (size_t i = 0; i < plan.takes.size(); ++i) {
        const auto& take = plan.takes[i];
        const bool reagent = i >= plan.reagent_takes_begin;
        std::optional<uint32_t> quality;
        uint64_t item = 0;
        inventory->for_each_carried([&](const aoc::items::ItemInstance& stack) {
            if (item || stack.id != take.expected_id) return;
            item = stack.variant.item_id;
            if (stack.creation) quality = stack.creation->quality;
        });
        if (!item) return refuse(kCalloutNotTaken, fmt::format("the stack {} it takes is not carried", take.expected_id));
        const auto same = std::find_if(job.taken.begin(), job.taken.end(), [&](const aoc::storage::pg::ProcessingJobTaken& t) {
            return t.item_id == item && t.quality == quality && t.reagent == reagent;
        });
        if (same != job.taken.end()) same->quantity += take.quantity;
        else job.taken.push_back({item, quality, take.quantity, reagent});
    }

    // The job row, the costs taken, the fee and the treasury's share of it are ONE transaction
    // (sink_.store_job_with_copper): the inventory save carries economy.adjust, the credit and the row, so no job is ever free, no materials are taken for no job, and a failure of
    // any of the three stores none of them. What a crash can cost the player is nothing.
    const bool pays = plan.copper_cost != 0;
    std::optional<aoc::items::InventorySnapshot> taken;
    std::string failure = "the costs could not be taken";
    bool purse_short = false;  // AR001: the stored purse no longer covers the fee, though the plan read the balance a moment ago
    int64_t credited = 0;
    try {
        credited = sink_.store_job_with_copper(job, pays ? -static_cast<int64_t>(plan.copper_cost) : 0, [&] {
            taken = inventory_.take_stacks(player.id, player.class_name, backpack_capacity_, plan.takes);
        }, {station.node, plan.surcharge});
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        failure = ex.what();
        purse_short = ex.is(aoc::storage::pg::kInsufficientFunds);
        taken.reset();
    } catch (const std::exception& ex) {
        failure = ex.what();
        taken.reset();
    }
    if (!taken) {
        spdlog::error("[Processing] {}: 943 for {:#x} failed, nothing was stored (the job, {} copper and the costs "
                      "go together): {}", client_key, request.recipe, plan.copper_cost, failure);
        // Told as the world's processing station tells it: the copper words for AR001, the take's otherwise (processing_jobs.inl:310-319).
        sink_.refuse_craft(cs, client_key, purse_short ? StationCraft::short_of_copper(plan.copper_cost) : std::string(kCalloutNotTaken), failure, false);
        return;
    }
    sink_.apply_inventory(player.id, *taken);
    jobs.push_back(job);

    // Retail's reply (docs/crafting-wire.md): the Removes, 266, 299 with the one new job, the wallet.
    bool sent = sink_.send_storage_change(cs, cs.addr, client_key, *inventory, *taken, "", false);
    if (plan.copper_cost) sent = sink_.send_currency_callout(cs, cs.addr, client_key, plan.currency_tier, -plan.copper_cost) && sent;
    const auto wire = wire_state(job, now);
    sent = sink_.send_station_update(cs, cs.addr, client_key, station.actor, {wire}) && sent;
    sink_.offer_wallet(cs, cs.addr, client_key, sink_.copper(player.id));
    if (!sent) cs.equipment_restore_sent = false;
    const auto status = static_cast<Status>(wire.status);
    if (status == Status::Pending || status == Status::InProgress)  // tracked: told_ holds what the client shows
        told_[client_key][job.state.craft_id] = {status, station.actor};
    // What the claim will give, the byproducts among it: "Sand x5 q1, Raw Copper x1 q1".
    std::string rolled;
    for (const auto& roll : job.state.item_rolls)
        rolled += fmt::format("{}{} x{} q{}", rolled.empty() ? "" : ", ", shown_item_name(definitions_, roll.instance.variant.item_id),
                              roll.quantity, roll.quality);
    spdlog::info("[Processing] {} queues {} x{} ({:#x}) at {} as {} ({}), {} s from {}{}, cost {} copper ({} to the treasury of {:#x}); "
                 "rolls {}{}{}",
                 client_key, recipe.name, plan.quantity, recipe.id, station.key, job.state.craft_id,
                 status == Status::Pending ? "Pending" : "InProgress", job.state.duration, job.effective_start,
                 aoc::world::processing_speed_text(speed), plan.copper_cost, credited, static_cast<uint64_t>(station.node), rolled,
                 aoc::world::processing_ratings_text(ratings),
                 recipe.distribution ? fmt::format(" (byproducts from {})", recipe.distribution->name) : std::string());
}

void ProcessingJobs::claim(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos) {
    try {
        claim_job(cs, client_key, data, end, pos);
    } catch (const std::exception& ex) {
        spdlog::warn("[Processing] {}: 842 failed: {}", client_key, ex.what());
    }
}

void ProcessingJobs::claim_job(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos) {
    ProcessingRequest request;
    try {
        request = aoc::protocol::emit::CraftItemStateCodec::read_processing_request(data, end, pos);
    } catch (const std::exception& ex) {
        spdlog::warn("[Processing] {}: undecodable 842 refused: {}", client_key, ex.what());
        return;
    }
    // Every captured claim is RequestType 4 (Claimed): bWarehouse 0 into the bags, bWarehouse 1 into the warehouse (red ink pkt689, ruby
    // pkt488). Cancel (5) is what the client's Cancel Job dialog sends on Yes (HandleCancelAccepted, exe protocol-ref: mov r9b,5, bWarehouse 0),
    // never captured on the wire.
    if (request.request_type == static_cast<uint8_t>(Status::Cancelled)) return cancel_job(cs, client_key, request);
    if (request.request_type != static_cast<uint8_t>(Status::Claimed)) {
        const auto why = fmt::format("842 RequestType {} is not a claim or a cancel", request.request_type);
        spdlog::warn("[Processing] {}: {}", client_key, why);
        return sink_.refuse_craft(cs, client_key, "That cannot be done here.", why, false);   // processing_jobs.inl:503
    }
    const auto player = sink_.player(client_key);
    if (!player) return;
    const auto station = sink_.station_for_actor(request.station);
    if (!station || !station->processing) {
        spdlog::warn("[Processing] {}: 842 refused, {:#x} is not a processing station", client_key, request.station.ObjectId);
        return;
    }
    if (reach_cm_ > 0 && !aoc::anticheat::within_reach(cs.position_current, station->at, reach_cm_)) {
        aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                               fmt::format("claims at {} from beyond {:.0f} cm", station->class_path, reach_cm_));
        return;
    }
    // A dead player's claim is refused without words and without a 174: a processing station's window holds no craft to interrupt (processing_jobs.inl:525-527, crafting_stations.inl:725-727). The job stays as it is.
    if (sink_.dead(cs, client_key, "claim a job", false)) return;
    auto& jobs = jobs_of(client_key, player->id);
    adopt_legacy(jobs, *station);
    // The job is found by CraftId; the echoed rolls are never trusted. Not one a refund has begun on: it has no rolls,
    // and a claim of it would clear what it still owes and delete it (a cancel under "materials" leaves one at a
    // station that stands). Nor a spent one.
    const auto found = std::find_if(jobs.begin(), jobs.end(), [&](const ProcessingJobRecord& job) {
        return job.state.craft_id == request.state.craft_id && job.station_key == station->key && on_queue(job);
    });
    if (found == jobs.end()) {
        spdlog::warn("[Processing] {}: 842 refused, no job {} at {}", client_key, request.state.craft_id, station->key);
        return;
    }
    const double now = sink_.synchronized_seconds();
    if (status_at(*found, now) != Status::Complete) {
        spdlog::warn("[Processing] {}: 842 refused, job {} is not complete ({} s left)", client_key, found->state.craft_id,
                     end_of(*found) - now);
        return;
    }
    // bWarehouse 1 (the destination dialog's Send to Warehouse): into the warehouse the station's F listed, as retail's
    // (claim_240_add_warehouse_redink_pkt695), never into the bags.
    if (request.warehouse) return claim_to_warehouse(cs, client_key, *player, *station, jobs, found, request, now);

    const std::optional<aoc::items::InventorySnapshot> before = sink_.inventory(player->id);
    if (!before) return;
    const auto original = *found;
    const auto& rolls = original.state.item_rolls;
    // Retail's plain claim is all or nothing (the 842 handler, exe protocol-ref: ClaimFits protocol-ref with bWarehouse 0 asks every roll
    // of the job's stored ItemRolls for a place; one without refuses the claim whole with UI.UnableToProcessRequest, grants nothing and
    // leaves the job as it was). The same dry run the starting places' claim does (craft_items_refusal, craft_items' own staging on a copy
    // of the stored bags) asks it before anything is written.
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    for (const auto& roll : rolls)
        // kPlotProcessingClaim: a resource joins an equal stack by same_stack alone (another node's stamp does not keep it apart); queue_job asks its room the same way
        outputs.push_back(aoc::world::claim_output(roll.instance.variant.item_id, roll.quantity, roll.quality, aoc::world::kPlotProcessingClaim));
    if (const auto no_room = inventory_.craft_items_refusal(player->id, player->class_name, backpack_capacity_, {}, outputs)) {
        sink_.refuse_craft(cs, client_key, kCalloutWarehouseNoRoom,
                           fmt::format("the claim of job {} ({}) is refused whole, nothing granted and the job unchanged: {}{}",
                                       original.state.craft_id, station->key, *no_room,
                                       no_room->find("resource bag") != std::string::npos ? " (processed materials go in a worn resource bag)" : ""),
                           false);
        spdlog::warn("[Processing] {}: claim of {} refused whole, the rolls do not all fit: {}", client_key, original.state.craft_id, *no_room);
        return;
    }
    // ONE stored step (#1792): every roll into the bags and the job's row emptied -- no rolls, no XP, nothing it took: `spent`, off the
    // queue for good -- in one transaction, the queue's own (store_job_with_copper, no fee, no treasury share), as the starting places'
    // claim gives its rolls and deletes its row together (GameServer::claim_processing_job). A write that fails stores neither: the job
    // keeps every roll for the next claim, across a relog or a restart. Before, each roll was written off the row and then granted, and
    // a failed grant whose write-back failed too lost that roll at the next read of the store.
    auto emptied = original;
    emptied.state.item_rolls.clear();
    emptied.state.xp_rolls.clear();
    emptied.taken.clear();
    aoc::items::EquipmentService::CraftResult made;
    try {
        sink_.store_job_with_copper(emptied, 0, [&] {
            made = inventory_.craft_items(player->id, player->class_name, backpack_capacity_, {}, outputs, [&] { return sink_.new_item_id(); },
                                          sink_.now_ticks());
        }, {station->node, 0});
    } catch (const std::exception& ex) {
        const std::string why = ex.what();
        if (!sink_.nothing_committed(ex)) {
            // In doubt (the connection died around the COMMIT): the store says whether the rolls went in, so the jobs and the bags are read
            // again from it and the bags sent again.
            spdlog::error("[Processing] {}: claim of job {} ENDED IN DOUBT: the jobs and the bags are read again from the store: {}", client_key,
                          original.state.craft_id, why);
            told_[client_key].erase(original.state.craft_id);
            jobs_.erase(player->id);
            sink_.resync_inventory(player->id);
            cs.equipment_restore_sent = false;
        }
        // Told as the starting places tell a claim the store refused (processing_jobs.cpp claim_processing_job), the callout alone, no 174.
        sink_.refuse_craft(cs, client_key, aoc::items::store_says_no_room(why) ? kCalloutClaimNoRoom : kCalloutClaimNotGiven,
                           fmt::format("the claim of job {} ({}) stored nothing, the job keeps every roll: {}{}", original.state.craft_id, station->key,
                                       why, why.find("resource bag") != std::string::npos ? " (processed materials go in a worn resource bag)" : ""),
                           false);
        return;
    }
    // Stored: the rolls are given and the row is spent. Its delete is tidying: one that fails leaves a spent row, never shown, claimed or
    // refunded (`on_queue`).
    sink_.apply_inventory(player->id, made.inventory);
    told_[client_key].erase(original.state.craft_id);
    jobs.erase(found);
    try {
        sink_.delete_job(original.state.craft_id);
    } catch (const std::exception& ex) {
        spdlog::warn("[Processing] {}: claimed job {} could not be deleted (it stays, spent): {}", client_key, original.state.craft_id, ex.what());
    }
    // The Destinies' processing tasks: what the claim gave, a roll at a time.
    std::vector<std::tuple<uint64_t, uint32_t, uint32_t>> given;
    for (const auto& roll : rolls) {
        given.emplace_back(roll.instance.variant.item_id, roll.quantity, roll.quality);
        sink_.items_made(client_key, "Process", roll.instance.variant.item_id, roll.quantity, roll.quality);
    }
    sink_.outputs_made(client_key, "Process", original.state.recipe_id, given);
    // Retail's order: 299 (Claimed), a 240 per roll, then the XP. A send that fails or throws costs the client its view of the bags -- they
    // go again (equipment_restore_sent) -- and never the XP: the job is gone from the store already (#1767, a throw here once skipped it).
    auto reply = wire_state(original, now);
    reply.status = static_cast<uint8_t>(Status::Claimed);
    bool sent = false;
    try {
        sent = sink_.send_station_update(cs, cs.addr, client_key, request.station, {reply});
        for (size_t i = 0; i < rolls.size(); ++i)
            sent = sink_.send_storage_batch(cs, cs.addr, client_key, after_rolls(made, rolls, i), after_rolls(made, rolls, i + 1)) && sent;
    } catch (const std::exception& ex) {
        sent = false;
        spdlog::warn("[Processing] {}: the claim of job {} could not be told: {}", client_key, original.state.craft_id, ex.what());
    }
    if (!sent) cs.equipment_restore_sent = false;
    const auto xp_log = experience_.grant(client_key, awards_of(client_key, player->id, original));
    spdlog::info("[Processing] {} claims {} at {}: {} rolls{}{}", client_key, original.state.craft_id, station->key, rolls.size(),
                 sent ? "" : " (not all told: the containers go again)", xp_log);
}

std::vector<CraftExperience::Award> ProcessingJobs::awards_of(const std::string& client_key, const std::string& player_id,
                                                              const ProcessingJobRecord& job) {
    // Queue-time XP everywhere (#1512): pay the XpRolls fixed at queue time, matching retail's Complete 299
    // XpRolls and the starting-area stations (roll_processing_xp / claim_processing_job). A scroll active at
    // queue time keeps its bonus even if it expires before claim; a scroll used after queueing does not alter it.
    (void)client_key;
    (void)player_id;
    std::vector<CraftExperience::Award> awards;
    awards.reserve(job.state.xp_rolls.size());
    for (const auto& roll : job.state.xp_rolls)
        if (roll.xp > 0) awards.push_back({roll.type_id, roll.xp});
    return awards;
}

void ProcessingJobs::claim_to_warehouse(ClientState& cs, const std::string& client_key, const IStationCraftSink::Player& player,
                                        const IStationCraftSink::Station& station, Records& jobs, Records::iterator found,
                                        const ProcessingRequest& request, double now) {
    using Outcome = aoc::world::WarehouseClaimResult::Outcome;
    const auto original = *found;
    const std::string craft = original.state.craft_id;
    // The job's rolls as stored (the echoed ones are never trusted), each with its own CreatedTime, which every stack it makes keeps.
    std::vector<aoc::world::WarehouseClaimLine> lines;
    for (const auto& roll : original.state.item_rolls)
        lines.push_back({roll.instance.variant.item_id, roll.quantity, roll.quality, roll.creation_time});
    const auto awards = awards_of(client_key, player.id, original);
    // ONE transaction in the sink: the row's delete (it must find the row) and every warehouse container the claim changes. Nothing sent yet.
    const auto result = sink_.claim_to_warehouse(client_key, player.id, craft, station.node, lines);
    if (result.outcome == Outcome::NoRoom || result.outcome == Outcome::Unavailable) {
        // Retail's server runs the client's own fit first and says this alone when it fails: no 299, no 240, the job untouched, and no
        // fallback to the bags (protocol-ref). The client locks the button for the same fit, so a player who sees it unlocked has room.
        spdlog::warn("[Processing] {}: Claim to Warehouse of job {} at {} refused: {}", client_key, craft, station.key, result.why);
        return sink_.refuse_craft(cs, client_key, kCalloutWarehouseNoRoom,
                                  fmt::format("the Claim to Warehouse of job {} at {}: {}", craft, station.key, result.why), false);
    }
    if (result.outcome != Outcome::Done) {
        if (result.outcome == Outcome::Unknown)
            spdlog::error("[Processing] {}: Claim to Warehouse of job {} ENDED IN DOUBT: the jobs are read again from the store", client_key, craft);
        sink_.refuse_craft(cs, client_key, kCalloutClaimNotGiven,
                           fmt::format("the Claim to Warehouse of job {} at {} was not stored: {}", craft, station.key, result.why), false);
        // The store says whether the job is still there: the next jobs_of reads it (a claim of a row already gone is refused by the delete).
        jobs_.erase(player.id);
        return;
    }
    // Stored: the row is gone (the door's transaction deleted it), and so are the cache's job and what the client was told of it.
    told_[client_key].erase(craft);
    jobs.erase(found);
    // The Destinies' processing tasks: what the claim gave, wherever it went.
    for (const auto& [item, quantity, quality] : result.given) sink_.items_made(client_key, "Process", item, quantity, quality);
    sink_.outputs_made(client_key, "Process", original.state.recipe_id, result.given);
    // Retail's order (red ink pkt694, pkt695, pkt698, pkt699): 299 Claimed, a 240 a roll a container, the last roll first, then the XP.
    auto reply = wire_state(original, now);
    reply.status = static_cast<uint8_t>(Status::Claimed);
    const bool shown = sink_.send_station_update(cs, cs.addr, client_key, request.station, {reply});
    size_t sent = 0;
    for (const auto& batch : result.batches) {
        if (!sink_.send_event_batch(cs, cs.addr, client_key, batch)) break;
        ++sent;
    }
    const auto xp_log = experience_.grant(client_key, awards);
    spdlog::info("[Processing] {} claims {} at {} into the warehouse of node {:#x}: {}; {} of {} batch(es) of storage events (240){}{}", client_key,
                 craft, station.key, static_cast<uint64_t>(result.node), result.where, sent, result.batches.size(),
                 shown ? "" : " (the 299 could not be sent)", xp_log);
}

std::optional<std::pair<int64_t, int64_t>> ProcessingJobs::station_place(const std::string& station_key) {
    static constexpr std::string_view kPrefix = "station:";
    if (!station_key.starts_with(kPrefix)) return std::nullopt;
    const auto first = station_key.find(':', kPrefix.size());
    const auto second = first == std::string::npos ? first : station_key.find(':', first + 1);
    if (second == std::string::npos) return std::nullopt;
    try {
        size_t used = 0;
        const auto node_text = station_key.substr(kPrefix.size(), first - kPrefix.size());
        const auto plot_text = station_key.substr(first + 1, second - first - 1);
        const auto node = std::stoull(node_text, &used, 16);
        if (used != node_text.size()) return std::nullopt;
        const auto plot = std::stoull(plot_text, &used, 16);
        if (used != plot_text.size()) return std::nullopt;
        return std::pair{static_cast<int64_t>(node), static_cast<int64_t>(plot)};
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::vector<std::pair<size_t, double>> ProcessingJobs::moved_up(const std::vector<ProcessingJobRecord>& jobs,
                                                                const std::string& station_key, double now) {
    std::vector<size_t> at;  // the station's jobs on its queue (not being refunded, not spent), in seq order
    for (size_t i = 0; i < jobs.size(); ++i)
        if (jobs[i].station_key == station_key && on_queue(jobs[i])) at.push_back(i);
    std::stable_sort(at.begin(), at.end(), [&](size_t a, size_t b) { return jobs[a].seq < jobs[b].seq; });
    std::vector<std::pair<size_t, double>> out;
    // As queue_job places a job queued now: not before the whole second now (captured StartTimes are whole seconds),
    // nor before the end of the job ahead of it.
    double prev_end = std::floor(now);
    for (const auto i : at) {
        const auto& job = jobs[i];
        if (status_at(job, now) != Status::Pending) {  // started: it stays, and nothing behind it starts before its end
            prev_end = std::max(prev_end, end_of(job));
            continue;
        }
        const double start = std::min(job.effective_start, prev_end);  // never later than it was
        if (start < job.effective_start) out.emplace_back(i, start);
        prev_end = std::max(prev_end, start + job.state.duration);
    }
    return out;
}

void ProcessingJobs::cancel_job(ClientState& cs, const std::string& client_key, const ProcessingRequest& request) {
    // Every refusal of a cancel is told, the callout alone and no 174 (a processing station's window holds no craft under way to
    // interrupt, crafting_stations.inl:725-727), in the starting places' words (processing_jobs.inl:503-527, world/processing_jobs.h
    // cancellable); retail's are NOT IN THE SOURCES (no capture holds a cancel). The log line is ours.
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        spdlog::warn("[Processing] {}: 842 cancel of job {} refused: {}", client_key,
                     request.state.craft_id.empty() ? std::string("none") : request.state.craft_id, why);
        sink_.refuse_craft(cs, client_key, callout, why, false);
    };
    const auto player = sink_.player(client_key);
    if (!player) return;
    const auto station = sink_.station_for_actor(request.station);
    if (!station || !station->processing)
        return refuse("That station is not here.", fmt::format("{:#x} is not a processing station", request.station.ObjectId));   // processing_jobs.inl:513
    if (reach_cm_ > 0 && !aoc::anticheat::within_reach(cs.position_current, station->at, reach_cm_)) {
        aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                               fmt::format("cancels at {} from beyond {:.0f} cm", station->class_path, reach_cm_));
        return refuse("You are too far from the station.", fmt::format("beyond {:.0f} cm of {}", reach_cm_, station->key));   // processing_jobs.inl:522
    }
    // A dead player's cancel is refused without words, as the world's stations refuse one (processing_jobs.inl:525-527).
    if (sink_.dead(cs, client_key, "cancel a job", false)) return;
    auto& jobs = jobs_of(client_key, player->id);
    adopt_legacy(jobs, *station);
    // The job is found among the character's by its CraftId, else by the 943's ClientTransactionId, as the starting
    // places' `cancelled_job` finds it (world/processing_jobs.h:572-577); then it must be at this station
    // (`cancellable`, world/processing_jobs.h:532-540). A job a refund has begun on, or a spent one, has nothing left to cancel.
    auto found = jobs.end();
    if (!request.state.craft_id.empty())
        found = std::find_if(jobs.begin(), jobs.end(), [&](const ProcessingJobRecord& job) {
            return on_queue(job) && job.state.craft_id == request.state.craft_id;
        });
    if (found == jobs.end() && !request.state.client_transaction_id.empty())
        found = std::find_if(jobs.begin(), jobs.end(), [&](const ProcessingJobRecord& job) {
            return on_queue(job) && job.state.client_transaction_id == request.state.client_transaction_id;
        });
    if (found == jobs.end())
        return refuse("That job is not yours to cancel.",   // world/processing_jobs.h:583
                      fmt::format("no job {} (transaction {}) is queued", request.state.craft_id,
                                  request.state.client_transaction_id));
    if (found->station_key != station->key)
        return refuse("That job was queued at another station.",   // world/processing_jobs.h:586
                      fmt::format("job {} is at {}, the 842 names {}", found->state.craft_id, found->station_key, station->key));
    const double now = sink_.synchronized_seconds();
    const auto was = status_at(*found, now);
    const auto craft = found->state.craft_id;
    if (was == Status::Complete) {
        // A Cancel pressed after the job's end, before its Complete push reached the window (the row's own tick never
        // turns it to Claim, entry tick protocol-ref): refused, and the Complete state sent so the row turns to Claim.
        refuse("That job is done: claim it instead.", fmt::format("job {} at {} is Complete", craft, station->key));   // world/processing_jobs.h:542
        sink_.send_station_update(cs, cs.addr, client_key, request.station, {wire_state(*found, now)});
        told_[client_key].erase(craft);
        return;
    }

    // The commit, the only step that can refuse. Under "materials" (shipped default, #1537): general and tag
    // materials come back (reagents and fee are kept), stored as being refunded (no rolls, non-reagent `taken`
    // kept) and given back below, stored first, as an orphan's (`give_back`); a stack that finds no room stays
    // owed and comes back on a later 5 s pass. Under "none": the row is deleted and nothing is given back.
    const auto job = *found;
    const auto* recipe = recipes_.find(job.state.recipe_id);
    auto refundable = sink_.cancel_gives_back() ? cancel_refund_takes(job, recipe)
                                                : std::vector<aoc::storage::pg::ProcessingJobTaken>{};
    const size_t refundable_count = refundable.size();
    const bool refund = !refundable.empty();
    try {
        if (refund) {
            auto refunded = job;
            refunded.state.item_rolls.clear();
            refunded.state.xp_rolls.clear();
            refunded.taken = std::move(refundable);
            sink_.save_job(refunded);
            *found = refunded;
        } else {
            sink_.delete_job(craft);
        }
    } catch (const std::exception& ex) {
        // Nothing changed: the row, the cache and what the client was told are as before.
        return refuse("The job could not be cancelled; try again in a moment.",   // processing_jobs.inl:727
                      fmt::format("job {}'s row could not be {}: {}", craft, refund ? "written" : "deleted", ex.what()));
    }
    told_[client_key].erase(craft);
    if (!refund) jobs.erase(found);

    // Retail's reply, INFERRED from the client's handler (HandleCraftStatesUpdated protocol-ref: a state carrying the
    // row's ClientTransactionId with Status 5 empties the row): the job as it was last sent, Status Cancelled, no rolls.
    auto reply = wire_state(job, now);
    reply.status = static_cast<uint8_t>(Status::Cancelled);
    const bool shown = sink_.send_station_update(cs, cs.addr, client_key, request.station, {reply});

    std::string given;
    if (refund) {
        auto it = found;  // the row stays in the cache, as being refunded, until give_back has given it all back
        GiveBack pass;
        try {
            pass = give_back(cs, client_key, *player, jobs, it, "it was cancelled");
        } catch (const std::exception& ex) {
            // The row is stored as being refunded, and the cache follows every write give_back stored (the erase is its
            // last step, so `found` still stands): what the row owes now is what the store says, and the 5 s pass gives
            // that back, nothing twice.
            spdlog::error("[Processing] {}: the refund of cancelled job {} failed part way: {}", client_key, craft, ex.what());
            pass.left = found->taken.size();
            pass.given = refundable_count - pass.left;
            pass.stopped = ex.what();
        }
        if (pass.unread || pass.left) {
            const auto owed = pass.unread ? (pass.stopped.empty() ? std::string("the inventory was not read")
                                                                  : "the inventory was not read: " + pass.stopped)
                                          : pass.stopped;
            given = fmt::format("gave back {}, {} owed ({})", pass.given, pass.left, owed);
            // OURS, under "materials": the cancel stands, and what did not fit is owed on the row; the 5 s
            // settle_orphans pass gives it back wherever the station stands (`refunding`).
            sink_.refuse_craft(cs, client_key, "Your bags have no room for all the materials; the rest comes back when there is room.",
                               fmt::format("the cancel of job {} {}", craft, given), false);
        } else {
            given = fmt::format("gave back {} stack(s)", pass.given);
        }
    } else {
        given = !sink_.cancel_gives_back() ? "nothing given back (processing_cancel_refund is \"none\")"
                : job.taken.empty()        ? "nothing was taken to give back"
                                           : "nothing given back (reagents are kept)";
    }

    // The waiting jobs move up. INFERRED (DESIGN R9): retail starts the next one at once after a cancel, as it is SEEN
    // to after a completion (299 Complete, then the next InProgress in one packet, resonite pkt262); no capture holds a
    // cancel. A job moved to now is pushed InProgress; one still Pending is pushed by `tick` when its new start comes. A
    // write that fails stops the move there, so no two jobs overlap.
    size_t moved = 0;
    for (const auto& [index, start] : moved_up(jobs, station->key, now)) {
        auto next = jobs[index];
        next.effective_start = start;
        try {
            sink_.save_job(next);
        } catch (const std::exception& ex) {
            spdlog::error("[Processing] {}: job {} could not be moved up to {} after the cancel of {} (it and the jobs behind it "
                          "keep their times): {}", client_key, next.state.craft_id, start, craft, ex.what());
            break;
        }
        jobs[index] = next;
        ++moved;
        const auto status = status_at(next, now);
        told_[client_key][next.state.craft_id] = {status, request.station};
        // It was Pending, so the client never showed it running: a 299 of Status 2 promotes it (P1.md).
        if (status == Status::InProgress)
            sink_.send_station_update(cs, cs.addr, client_key, request.station, {wire_state(next, now)});
    }

    // What the client echoed is logged as it came (Status, CraftId, ClientTransactionId): no capture holds a cancel, so
    // the first live one records what the row's state carries (DESIGN R6, INFERRED: Status 1 or 2, no rolls).
    spdlog::info("[Processing] {} cancels {} ({} x{}) at {}: it was {}, {:.0f} s left; {}; the reagents and fee are kept; {} job(s) moved up; "
                 "the 842 echoed Status {}, craft {}, transaction {}, {} item roll(s){}{}",
                 client_key, craft, recipe ? recipe->name : fmt::format("{:#x}", job.state.recipe_id), job.state.quantity,
                 station->key, was == Status::Pending ? "Pending" : "InProgress", end_of(job) - now, given, moved,
                 static_cast<unsigned>(request.state.status), request.state.craft_id.empty() ? std::string("none") : request.state.craft_id,
                 request.state.client_transaction_id.empty() ? std::string("none") : request.state.client_transaction_id,
                 request.state.item_rolls.size(),
                 request.warehouse ? " (bWarehouse 1 on a cancel: ignored)" : "", shown ? "" : " (the 299 could not be sent)");
}

void ProcessingJobs::settle_orphans(ClientState& cs, const std::string& client_key) {
    // A connection's first tick only schedules its check (no lookup); each check after takes its character's jobs
    // from the cache and asks which of their stations still stand.
    const double now = sink_.synchronized_seconds();
    const auto due = next_orphan_check_.find(client_key);
    if (due == next_orphan_check_.end()) {
        next_orphan_check_[client_key] = now + kOrphanCheckSeconds;
        return;
    }
    if (now < due->second) return;
    due->second = now + kOrphanCheckSeconds;
    const auto player = sink_.player(client_key);
    if (!player) return;
    // Only jobs already loaded (enter_world, a station's open): a heartbeat never reads the store, which could wait
    // out a connect timeout under client_mu_ (NodeLevelService::level_if_loaded).
    if (!jobs_.contains(player->id)) return;
    auto& jobs = jobs_of(client_key, player->id);
    std::map<std::pair<int64_t, int64_t>, std::optional<std::set<std::string>>> standing;  // per plot, one lookup
    for (auto it = jobs.begin(); it != jobs.end();) {
        const auto place = station_place(it->station_key);
        if (!place) {
            ++it;
            continue;
        }
        auto keys = standing.find(*place);
        if (keys == standing.end()) keys = standing.emplace(*place, sink_.station_keys(place->first, place->second)).first;
        // A refund once begun carries on wherever the station stands: the job has no rolls left to claim.
        if (!refunding(*it) && (!keys->second || keys->second->contains(it->station_key))) {
            ++it;
            continue;
        }
        // A job that records nothing it took was queued before migration 87, or a claim (or this refund) has paid
        // from it: it stays under its station key untouched, as retail keeps every job (docs/crafting.md, C3, "A job
        // whose station is gone"), and shows again if a station of its class comes back to the plot.
        if (it->taken.empty()) {
            if (kept_orphans_.insert(it->state.craft_id).second)
                spdlog::warn("[Processing] {}: job {}'s station {} is gone and the job records nothing it took "
                             "(queued before migration 87, or paid from): kept, not moved", client_key,
                             it->state.craft_id, it->station_key);
            ++it;
            continue;
        }
        // A refund begun earlier (an orphan's, or a cancel's under "materials") is named as such: its station may stand.
        const auto cause = refunding(*it) ? std::string("a refund begun earlier goes on")
                                          : fmt::format("its station {} is gone", it->station_key);
        const auto pass = give_back(cs, client_key, *player, jobs, it, cause);
        if (pass.unread) return;
        if (!pass.removed) ++it;  // removed: `it` already points past the job
    }
}

ProcessingJobs::GiveBack ProcessingJobs::give_back(ClientState& cs, const std::string& client_key,
                                                   const IStationCraftSink::Player& player, Records& jobs,
                                                   Records::iterator& it, const std::string& cause) {
    GiveBack pass;
    // Stored first, as a claim: the job is written without a stack before the stack is granted, so a failure
    // between the two loses that stack at worst and never grants it twice.
    auto before = sink_.inventory(player.id);
    if (!before) {
        pass.unread = true;
        pass.left = it->taken.size();
        return pass;
    }
    const auto original = *it;
    auto job = original;
    auto left = job.taken;
    // The rolls go with the first write: a job a refund has given back from has nothing to claim, a station of
    // its class back on the plot does not show it, and the next passes give back the rest (`refunding`).
    job.state.item_rolls.clear();
    job.state.xp_rolls.clear();
    std::vector<std::pair<aoc::items::InventorySnapshot, aoc::items::InventorySnapshot>> changes;
    std::string stopped;
    while (!left.empty()) {
        auto stack = left.front();
        bool stored = false;
        bool interrupted = false;  // the grant failed after writing part of the stack
        uint32_t got = 0;
        try {
            job.taken.assign(left.begin() + 1, left.end());
            sink_.save_job(job);
            stored = true;
            // The cache follows each write as it is stored: if anything after it throws (the bags' apply, a send), the
            // next pass gives back what the store still owes, never a stack granted already.
            *it = job;
            const auto result = inventory_.grant_up_to(player.id, player.class_name, backpack_capacity_, stack.item_id,
                                                       stack.quantity, [&] { return sink_.new_item_id(); },
                                                       sink_.now_ticks(), stack.quality);
            got = result.granted;
            if (got) {
                changes.emplace_back(*before, result.inventory);
                before = result.inventory;
            }
            if (got < stack.quantity) stopped = "no room";
        } catch (const aoc::items::EquipmentService::NoRoom&) {
            stopped = "no room";
        } catch (const std::exception& ex) {
            stopped = ex.what();
            interrupted = stored && wrote_any(sink_, player.id, stack.item_id, *before);
        }
        if (stopped.empty()) {
            left.erase(left.begin());
            continue;
        }
        if (interrupted) {  // read back as part written (`wrote_any`): what it wrote is not given twice
            spdlog::warn("[Processing] {}: job {} ({}): the grant of {:#x} x{} failed part way, counted as given back",
                         client_key, job.state.craft_id, cause, stack.item_id, stack.quantity);
            left.erase(left.begin());
        } else {
            left.front().quantity -= got;
        }
        if (changes.empty() && !interrupted) {  // nothing given back: the job is as it was, rolls and all
            job.state.item_rolls = original.state.item_rolls;
            job.state.xp_rolls = original.state.xp_rolls;
        }
        if (stored) {
            job.taken = left;
            try {
                sink_.save_job(job);
                *it = job;
            } catch (const std::exception& ex) {
                spdlog::error("[Processing] {}: job {} ({}) could not be written back with what it still owes: {}",
                              client_key, job.state.craft_id, cause, ex.what());
            }
        }
        break;
    }
    if (!changes.empty()) {
        sink_.apply_inventory(player.id, changes.back().second);
        for (const auto& [from, to] : changes) sink_.send_storage_batch(cs, cs.addr, client_key, from, to);
    }
    pass.given = original.taken.size() - left.size();
    pass.left = left.size();
    pass.stopped = stopped;
    job.taken = left;
    if (left.empty()) {
        try {
            sink_.delete_job(job.state.craft_id);
            told_[client_key].erase(job.state.craft_id);
            spdlog::info("[Processing] {}: job {} ({}): its materials were given back, the job removed", client_key,
                         job.state.craft_id, cause);
            it = jobs.erase(it);
            pass.removed = true;
            return pass;
        } catch (const std::exception& ex) {
            // Spent (no rolls, no XP, nothing owed): it stays in the store but is off the station's queue, never shown,
            // queued behind or claimed (`on_queue`).
            spdlog::error("[Processing] {}: refunded job {} ({}) could not be deleted (it stays, spent): {}", client_key,
                          job.state.craft_id, cause, ex.what());
        }
    } else {
        spdlog::warn("[Processing] {}: job {} ({}); {} stack(s) not given back yet ({}), kept for the next pass", client_key,
                     job.state.craft_id, cause, left.size(), stopped);
    }
    *it = job;
    return pass;
}

void ProcessingJobs::enter_world(const std::string& client_key) {
    try {
        if (const auto player = sink_.player(client_key)) jobs_of(client_key, player->id);
    } catch (const std::exception& ex) {
        spdlog::warn("[Processing] {}: jobs not read at world entry (the orphan check waits for a station's open): {}",
                     client_key, ex.what());
    }
}

void ProcessingJobs::tick(ClientState& cs, const std::string& client_key) {
    try {
        settle_orphans(cs, client_key);
    } catch (const std::exception& ex) {
        spdlog::warn("[Processing] {}: orphan check failed: {}", client_key, ex.what());
    }
    const auto pushes = told_.find(client_key);  // nothing to push for this connection: no snapshot, no lookup
    if (pushes == told_.end() || pushes->second.empty()) return;
    try {
        const auto player = sink_.player(client_key);
        const auto owned = player ? jobs_.find(player->id) : jobs_.end();
        if (owned == jobs_.end()) return;
        const double now = sink_.synchronized_seconds();
        auto& told_jobs = pushes->second;
        for (const auto& job : owned->second) {
            const auto told = told_jobs.find(job.state.craft_id);
            if (told == told_jobs.end()) continue;
            // A refund has begun on it (an orphan's, or a cancel's on another connection of the character), or it is
            // spent: it has nothing to claim, so no window is shown a Claim on it.
            if (!on_queue(job)) {
                told_jobs.erase(told);
                continue;
            }
            const auto status = status_at(job, now);
            if (status == told->second.status) continue;
            const auto station = told->second.station;
            const auto was = told->second.status;
            told->second.status = status;
            // P1.md: an entry the client shows running (+0x1701 set) turns into Claim on ANY second 299, so a job it
            // already runs is never told InProgress again. Only a Pending one (+0x1701 unset) is promoted with a
            // 299 of Status 2, StartTime re-stamped to the effective start; completion is a Status 3 with the rolls.
            const bool promotes = status == Status::InProgress && was == Status::Pending;
            const bool push = promotes || (status == Status::Complete && kPushCompletion);
            if (status == Status::Complete) told_jobs.erase(told);
            if (!push) continue;
            sink_.send_station_update(cs, cs.addr, client_key, station, {wire_state(job, now)});
            spdlog::info("[Processing] {}: job {} is now {}", client_key, job.state.craft_id,
                         status == Status::InProgress ? "InProgress" : "Complete");
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Processing] {}: tick failed: {}", client_key, ex.what());
    }
}

namespace {
ProcessingJobs::Listed listed_of(const ProcessingJobRecord& job, double now) {
    ProcessingJobs::Listed out;
    out.craft_id = job.state.craft_id;
    out.station_key = job.station_key;
    out.recipe = job.state.recipe_id;
    out.quantity = job.state.quantity;
    out.status = ProcessingJobs::status_at(job, now);
    out.seconds_left = out.status == ProcessingJobs::Status::Pending      ? static_cast<double>(job.state.duration)
                       : out.status == ProcessingJobs::Status::InProgress ? end_of(job) - now
                                                                          : 0.0;
    for (const auto& roll : job.state.item_rolls) out.rolls.emplace_back(roll.instance.variant.item_id, roll.quantity, roll.quality);
    return out;
}
}  // namespace

std::vector<ProcessingJobs::Listed> ProcessingJobs::listed(const std::string& client_key) {
    std::vector<Listed> out;
    const auto player = sink_.player(client_key);
    if (!player) return out;
    const double now = sink_.synchronized_seconds();
    for (const auto& job : jobs_of(client_key, player->id))
        if (!refunding(job)) out.push_back(listed_of(job, now));
    return out;
}

std::vector<ProcessingJobs::Listed> ProcessingJobs::finish_all(const std::string& client_key) {
    std::vector<Listed> out;
    const auto player = sink_.player(client_key);
    if (!player) return out;
    const double now = sink_.synchronized_seconds();
    for (auto& job : jobs_of(client_key, player->id)) {
        if (refunding(job) || status_at(job, now) == Status::Complete) continue;
        auto finished = job;
        // Ends at the whole second now or just before it, never after: the duration is a float, and a job that ended a
        // rounding past now would still be InProgress.
        finished.effective_start = std::floor(now) - std::ceil(static_cast<double>(job.state.duration));
        try {
            sink_.save_job(finished);
        } catch (const std::exception& ex) {
            spdlog::warn("[Processing] {}: job {} could not be finished (!finishjobs): {}", client_key, job.state.craft_id, ex.what());
            continue;
        }
        out.push_back(listed_of(job, now));
        const auto* recipe = recipes_.find(job.state.recipe_id);
        spdlog::info("[Processing] {}: job {} ({} x{}) at {} is done now (!finishjobs), {:.0f} s early", client_key, job.state.craft_id,
                     recipe ? recipe->name : fmt::format("{:#x}", job.state.recipe_id), job.state.quantity, job.station_key,
                     out.back().seconds_left);
        job = std::move(finished);
    }
    return out;
}

std::vector<CraftItemState> ProcessingJobs::states(const std::string& client_key, const IStationCraftSink::Station& station) {
    std::vector<CraftItemState> out;
    try {
        const auto player = sink_.player(client_key);
        if (!player) return out;
        const double now = sink_.synchronized_seconds();
        auto& jobs = jobs_of(client_key, player->id);
        adopt_legacy(jobs, station);
        for (const auto& job : jobs) {
            if (job.station_key != station.key || !on_queue(job)) continue;
            out.push_back(wire_state(job, now));
            // The snapshot is what the client now shows: push_changes promotes or completes only a job it was told of, and
            // after a reconnect queue_job's record is gone. (A Complete job has nothing left to push.)
            const auto status = status_at(job, now);
            if (status == Status::Pending || status == Status::InProgress) told_[client_key][job.state.craft_id] = {status, station.actor};
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Processing] {}: jobs of {} not readable: {}", client_key, station.key, ex.what());
    }
    return out;
}

}  // namespace aoc::net
