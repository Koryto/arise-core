// Out-of-line GameServer members split from commissions.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/live_rates/data/live_rates.h"
#include "features/commissions/wire/quest_limit_callout.h"
#include "protocol/emit/commission_board_codec.h"

uint64_t GameServer::quest_component_guid(const std::string& client_key) {
    return allocate_player_block(client_key).base + kQuestConsumerOffset;
}


const aoc::world::CommissionCatalog& GameServer::commission_catalog() {
    return catalogs_.commission_catalog(config_.design_directory);
}


/// A new FGuid, never zero.
aoc::world::CommissionGuid GameServer::new_commission_guid() {
    static std::mt19937_64 guids{aoc::util::random_seed64()};
    aoc::world::CommissionGuid out{};
    do {
        const uint64_t high = guids(), low = guids();
        out = {static_cast<uint32_t>(high >> 32), static_cast<uint32_t>(high), static_cast<uint32_t>(low >> 32),
               static_cast<uint32_t>(low)};
    } while (!(out[0] | out[1] | out[2] | out[3]));
    return out;
}


/// Stands every board and box design/commissions.json places at the places
/// config/crafting.json stands, and builds each open once: a placement the
/// emitters refuse stops the server here.
bool GameServer::initialize_commission_boards() {
    if (commissions_initialized_) return true;
    if (!config_.native_mode || is_relay_mode()) return true;
    commissions_initialized_ = true;
    try {
        const auto& settings = crafting_settings();
        if (!settings.commission_boards) {
            spdlog::info("[Commission] No commission board stands: config/crafting.json's commission_boards is off");
            return true;
        }
        const auto& catalog = commission_catalog();
        if (catalog.empty()) return true;  // DesignLibrary has said why
        const auto place_name = [this](const std::string& key) {
            const auto* place = crafting_catalog().place(key);
            return place ? place->display_name : key;
        };
        // A placement only a player's report gives (Lionhold's two boards,
        // R2-7) waits for the operator: CraftingSettings::stands, under
        // config/crafting.json's commission_reported_placements. A row whose
        // place stands and that does not is held back, and said so.
        const auto held_back = [&](const auto& row, const std::string& id) {
            if (settings.stands(row)) return false;
            spdlog::info("[Commission] {} does not stand: its placement is a player's report, not retail's ({}); "
                         "config/crafting.json's commission_reported_placements stands it", id, row.placement_source);
            return true;
        };
        std::vector<CommissionSite> sites;
        for (size_t i = 0; i < catalog.boards().size(); ++i) {
            const auto& row = catalog.boards()[i];
            if (!settings.stands_at(row.place)) continue;
            if (held_back(row, row.id)) continue;
            const auto allocation = allocate_player_block(fmt::format("commission:{}:{:#x}", row.id, row.spawn));
            if (!allocation.is_valid()) throw std::runtime_error(row.id + ": NetGUID allocation failed");
            CommissionSite site;
            site.board = true;
            site.row = i;
            site.id = row.id;
            site.place = row.place;
            site.place_name = place_name(row.place);
            site.kind = row.kind;
            auto& p = site.board_placement;
            p.actor = aoc::net::CommissionBoardEmitter::mint(allocation);
            p.class_path = row.class_path;
            p.class_checksum = catalog.board_class().class_checksum;
            p.x_cm = row.position_cm[0];
            p.y_cm = row.position_cm[1];
            p.z_cm = row.position_cm[2];
            p.yaw_deg = row.yaw_deg;
            p.board_guid = aoc::net::CommissionBoardEmitter::board_guid_for(row.spawn, row.node);
            p.board_record = row.definition;
            p.node = row.node;
            p.interaction_def = catalog.board_class().interaction_def;
            p.input = catalog.board_class().input;
            aoc::net::CommissionBoardEmitter::build_open(p, aoc::net::kPopulationFirstChannel,
                                                         aoc::net::NpcEmitter::kFirstChannelSequence, {});
            sites.push_back(std::move(site));
        }
        for (size_t i = 0; i < catalog.boxes().size(); ++i) {
            const auto& row = catalog.boxes()[i];
            if (!settings.stands_at(row.place)) continue;
            if (held_back(row, "box " + row.id)) continue;
            const auto allocation = allocate_player_block(fmt::format("turnin:{}:{:#x}", row.id, row.spawn));
            if (!allocation.is_valid()) throw std::runtime_error(row.id + ": NetGUID allocation failed");
            CommissionSite site;
            site.board = false;
            site.row = i;
            site.id = row.id;
            site.place = row.place;
            site.place_name = place_name(row.place);
            site.kind = row.legacy ? "legacy" : "commission";
            auto& p = site.box_placement;
            const auto& box = catalog.box_class();
            p.actor = aoc::net::TurnInBoxEmitter::mint(allocation);
            p.class_path = box.class_path;
            p.class_checksum = box.class_checksum;
            p.x_cm = row.position_cm[0];
            p.y_cm = row.position_cm[1];
            p.z_cm = row.position_cm[2];
            p.yaw_deg = row.yaw_deg;
            p.box_guid = aoc::net::TurnInBoxEmitter::box_guid_for(row.spawn, row.node);
            p.node = row.node;
            if (row.legacy) {
                p.actor_def = box.legacy_actor_def;
                p.input = box.legacy_input;
                p.mounted_interaction_mode = box.legacy_mounted_interaction_mode;
            } else {
                p.actor_def = box.actor_def;
                p.interaction_def = box.interaction_def;
                p.input = box.input;
            }
            aoc::net::TurnInBoxEmitter::build_open(p, aoc::net::kPopulationFirstChannel,
                                                   aoc::net::NpcEmitter::kFirstChannelSequence, {});
            sites.push_back(std::move(site));
        }
        commission_sites_ = std::move(sites);
        std::map<std::string, std::pair<size_t, size_t>> per_place;
        for (const auto& site : commission_sites_) {
            const auto at = site.at();
            if (site.board) {
                const auto& row = catalog.boards()[site.row];
                std::string offers;
                for (const auto quest : row.commissions)
                    if (const auto* c = catalog.commission(quest)) offers += (offers.empty() ? "" : ", ") + c->title;
                spdlog::info("[Commission] {} stands ({}, {} {:#x}, actor={:#x} interactable={:#x}, at ({}, {}, {}) "
                             "yaw {}{}): offers {}", site.label(), site.board_placement.class_path.substr(
                                 site.board_placement.class_path.rfind('.') + 1),
                             row.definition_name, row.definition, site.actor().ObjectId, site.interactable().ObjectId,
                             at[0], at[1], at[2], site.yaw(),
                             row.reported ? "; placed from a player's report, not retail's: " + row.placement_source
                                          : std::string{},
                             offers);
                ++per_place[site.place_name].first;
            } else {
                const auto& row = catalog.boxes()[site.row];
                spdlog::info("[Commission] {} stands ({} box, IAD {:#x}, actor={:#x} interactable={:#x}, at ({}, {}, "
                             "{}) yaw {}{})", site.label(), site.kind, site.box_placement.actor_def,
                             site.actor().ObjectId, site.interactable().ObjectId, at[0], at[1], at[2], site.yaw(),
                             row.reported ? "; placed from a player's report, not retail's: " + row.placement_source
                                          : std::string{});
                ++per_place[site.place_name].second;
            }
        }
        size_t boards = 0, boxes = 0;
        for (const auto& [place, counts] : per_place) {
            spdlog::info("[Commission] {}: {} board(s), {} drop box(es)", place, counts.first, counts.second);
            boards += counts.first;
            boxes += counts.second;
        }
        spdlog::info("[Commission] {} commission boards and {} drop boxes stand at {} places; {} commissions",
                     boards, boxes, per_place.size(), catalog.commissions().size());
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[Commission] Commission boards rejected (startup aborted): {}", error.what());
        return false;
    }
}


std::optional<double> GameServer::distance_to_point(const ClientState& cs, const std::array<double, 3>& p) const {
    if (!cs.position_current) return std::nullopt;
    const auto& at = *cs.position_current;
    return std::sqrt((at[0] - p[0]) * (at[0] - p[0]) + (at[1] - p[1]) * (at[1] - p[1]) +
                     (at[2] - p[2]) * (at[2] - p[2]));
}


/// One connection's pass over the boards and boxes, from tick_world_objects,
/// by the stations' rules (tick_crafting_stations).
void GameServer::tick_commission_boards(ClientState& cs, const std::string& client_key) {
    if (commission_sites_.empty() || !cs.position_current) return;
    const double close_radius = world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
    std::vector<size_t> close, open;
    for (size_t i = 0; i < commission_sites_.size(); ++i) {
        const auto distance = distance_to_point(cs, commission_sites_[i].at());
        const auto view = cs.commission_views.find(i);
        if (view != cs.commission_views.end() && view->second.opened) {
            if (distance && *distance > close_radius) close.push_back(i);
        } else if (view != cs.commission_views.end() || (distance && *distance <= world_object_radius_cm_)) {
            open.push_back(i);
        }
    }
    // Nothing to close or open, nothing to say: the character is read only then, not copied whole every pass.
    if (close.empty() && open.empty()) return;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    for (const auto index : close) let_go_of_commission_site(cs, client_key, index, who);
    int attempted = 0;
    for (const auto index : open) {
        if (attempted >= world_object_opens_per_tick_) break;
        const auto& site = commission_sites_[index];
        if (!cs.population_channels.may_open(site.actor().ObjectId)) continue;
        const auto channel = acquire_channel(cs, site.actor().ObjectId);
        if (!channel) {
            if (!cs.commission_channel_refused)
                spdlog::warn("[Commission] {} waits for a channel for {}: the pool gives none (open {}, closing {}, "
                             "retired {}, stranded {})", site.label(), who, cs.population_channels.open(),
                             cs.population_channels.closing(), cs.population_channels.retired(),
                             cs.population_channels.stranded());
            cs.commission_channel_refused = true;
            break;
        }
        auto& view = cs.commission_views[index];
        std::string said;
        if (view.fragments.empty()) {
            const auto sequence = next_open_sequence(cs, channel, view.reopen);
            const auto& settings = crafting_settings();
            aoc::net::CraftingStationMaps maps;
            if (trade_settings().station_ic_maps == "viewer" && state)
                maps.viewer = aoc::protocol::emit::CharacterGuidCodec::parse(state->identity.id);
            said = maps.viewer ? "the viewer in the IC maps" : "the IC maps empty";
            if (settings.commission_ic_h3) said += ", h3";
            if (site.board) {
                auto placement = site.board_placement;
                if (!settings.commission_board_class_fallback.empty()) {
                    placement.class_path = settings.commission_board_class_fallback;
                    said += ", as " + placement.class_path.substr(placement.class_path.rfind('.') + 1);
                }
                if (settings.commission_ic_h3)
                    placement.effect_status = aoc::net::CommissionBoardEmitter::kRetailEffectStatus;
                view.fragments = aoc::net::CommissionBoardEmitter::build_open(placement, channel, sequence, maps);
            } else {
                auto placement = site.box_placement;
                if (settings.commission_ic_h3) placement.effect_status = aoc::net::TurnInBoxEmitter::kRetailEffectStatus;
                view.fragments = aoc::net::TurnInBoxEmitter::build_open(placement, channel, sequence, maps);
            }
        }
        ++attempted;
        if (deliver_open(cs, client_key, channel, view)) {
            cs.commission_channel_refused = false;
            spdlog::info("[Commission] {} opens for {} ch={} actor={:#x} ({}){}", site.label(), who, channel,
                         site.actor().ObjectId, said, view.reopen ? " (reopen)" : "");
        } else {
            spdlog::warn("[Commission] {} to {} paused after {} fragments; retry next tick", site.label(), who,
                         view.next);
        }
    }
}


/// Closes site `index` for this connection and gives its channel back.
bool GameServer::let_go_of_commission_site(ClientState& cs, const std::string& client_key, size_t index, const std::string& who) {
    const auto& site = commission_sites_[index];
    const auto actor = site.actor().ObjectId;
    const auto channel = channel_for(cs, actor, 0);
    if (!channel || !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) return false;
    spdlog::info("[Commission] {} closes for {} ch={} actor={:#x}", site.label(), who, channel, actor);
    release_channel(cs, actor);
    cs.commission_views.erase(index);
    // The windows are by id, and a board and the drop box beside it have the
    // same one: the site's kind says which window is its own.
    if (site.board && cs.commission_board && cs.commission_board->board == site.id) cs.commission_board.reset();
    if (!site.board && cs.turn_in_window && cs.turn_in_window->board == site.id) cs.turn_in_window.reset();
    return true;
}


aoc::storage::pg::QuestStore& GameServer::quest_store() {
    if (!quest_store_) quest_store_.emplace(config_.require_database());
    return *quest_store_;
}


/// This connection's character's commissions: read from the store the first
/// time (a failed read is tried again 30 s later). Null while they cannot
/// be read.
aoc::world::CommissionBook* GameServer::commission_book(ClientState& cs, const aoc::world::CharacterSnapshot& state) {
    const auto& id = state.identity.id;
    if (cs.commissions_of == id) return &commission_books_[id];
    const auto now = std::chrono::steady_clock::now();
    if (now < cs.commissions_retry) return nullptr;
    std::vector<aoc::world::CommissionInstance> rows;
    try {
        rows = quest_store().load(id);
    } catch (const std::exception& ex) {
        cs.commissions_retry = now + std::chrono::seconds(30);
        spdlog::warn("[Commission] {}'s commissions could not be read ({}); tried again in 30 s", state.identity.name,
                     ex.what());
        return nullptr;
    }
    auto& book = commission_books_[id];
    book.restore(std::move(rows));
    cs.commissions_of = id;
    for (const auto& c : book.active())
        spdlog::info("[Commission] {}'s commission is back (character_quests): {}", state.identity.name,
                     commission_text(c));
    return &book;
}


void GameServer::store_commission(const aoc::world::CharacterSnapshot& state, const aoc::world::CommissionInstance& c) {
    try {
        quest_store().save(state.identity.id, c);
    } catch (const std::exception& ex) {
        spdlog::warn("[Commission] {}'s commission {} could not be stored ({}); it lasts until the server stops",
                     state.identity.name, aoc::world::commission_guid_hex(c.instance), ex.what());
    }
}

void GameServer::forget_commission(const aoc::world::CharacterSnapshot& state, const aoc::world::CommissionGuid& instance) {
    try {
        quest_store().remove(state.identity.id, instance);
    } catch (const std::exception& ex) {
        spdlog::warn("[Commission] {}'s commission {} could not be deleted from the store ({}); the next read brings "
                     "it back", state.identity.name, aoc::world::commission_guid_hex(instance), ex.what());
    }
}


/// "2/4", and for a commission with a second objective "10/10 then 3/10".
std::string GameServer::commission_counts(const aoc::world::CommissionInstance& c) {
    if (!c.next) return fmt::format("{}/{}", c.count, c.target);
    return fmt::format("{}/{} then {}/{}", c.count, c.target, c.next->count, c.next->target);
}


/// "Outside Society (RVR_BASE_COM_AvensEnd_Slay_Bandits_Common) 2/4 Active at avens_end:starting_area".
std::string GameServer::commission_text(const aoc::world::CommissionInstance& c) {
    const auto* commission = commission_catalog().commission(c.quest);
    return fmt::format("{} ({}) {} {} at {}", commission ? commission->title : fmt::format("{:#x}", c.quest),
                       commission ? commission->name : std::string("?"), commission_counts(c),
                       aoc::world::commission_status_name(c.status), c.board);
}


/// What the character carries, by item record -- the backpack, the quest storage and the worn bags
/// (InventorySnapshot::for_each_carried): what a Collect counts, a story quest's (refresh_story_holding) and a
/// commission's (CommissionProgress::holding) alike. A character with no stored inventory carries nothing (an empty
/// map); nullopt while the bags cannot be read.
std::optional<std::map<uint64_t, int64_t>> GameServer::carried_item_counts(const aoc::world::CharacterSnapshot& state) {
    std::map<uint64_t, int64_t> held;
    try {
        if (const auto inventory = inventory_repository().load(state.identity.id))
            inventory->for_each_carried([&](const aoc::items::ItemInstance& it) { held[it.variant.item_id] += it.quantity; });
    } catch (const std::exception& ex) {
        spdlog::warn("[Collect] {}'s bags could not be read for a Collect objective: {}", state.identity.name, ex.what());
        return std::nullopt;
    }
    return held;
}


// ---- the QuestConsumerComponent ------------------------------------------

/// The controller's QuestConsumerComponent, exported by name under the
/// controller as retail's is -- XPTracker + 6 -- in an exports-only bunch on
/// the controller's channel, before any block names it.
bool GameServer::export_quest_component(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    const auto block = allocate_player_block(client_key);
    auto entry = emit::ExportEntry::asset(quest_component_guid(client_key), "QuestConsumerComponent");
    entry.outer = std::make_unique<emit::ExportEntry>();
    entry.outer->guid.ObjectId = block.player_controller;
    entry.outer->guid.ServerId = 60;
    entry.outer->guid.Randomizer = aoc::protocol::randomizer_for(block.player_controller);
    std::vector<emit::ExportEntry> entries;
    entries.push_back(std::move(entry));
    emit::BunchWriter exports;
    emit::PackageMapExporter::write_export_section(exports, entries);
    const bool sent = send_export_bunch(cs, cs.addr, client_key, kControllerChannel, exports);
    spdlog::info("[Commission] QuestConsumerComponent {:#x} exported under the controller for {}{}",
                 quest_component_guid(client_key), client_key, sent ? "" : ": NOT sent, tried again");
    return sent;
}


/// One block on the controller channel with the given fields.
bool GameServer::send_quest_fields(ClientState& cs, const std::string& client_key,
                       const std::vector<std::pair<uint32_t, const aoc::protocol::emit::BunchWriter*>>& fields,
                       size_t& bits) {
    namespace emit = aoc::protocol::emit;
    bits = 0;
    if (!cs.quests.exported && !(cs.quests.exported = export_quest_component(cs, client_key))) return false;
    const auto block = emit::QuestCodec::component_block(quest_component_guid(client_key), emit::QuestCodec::fields(fields));
    bits = block.bit_pos();
    return send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel, block);
}


uint32_t GameServer::quest_replication_id(ClientState& cs, const aoc::world::CommissionGuid& instance) {
    const auto key = aoc::world::commission_guid_hex(instance);
    const auto it = cs.quests.ids.find(key);
    if (it != cs.quests.ids.end()) return it->second;
    return cs.quests.ids[key] = cs.quests.next_id++;
}


/// "fields 2, 3 and 4" or "fields 2 and 4", for the log.
const char* GameServer::quest_fields_text(bool with_markers) {
    return with_markers ? "fields 2, 3 and 4" : "fields 2 and 4";
}


/// "circle at (-845417, 652661) radius 22712", each marker the map shows,
/// as the wire rounds it -- a commission's own, or a point's of a multi-step go-to.
std::string GameServer::commission_circles_text(const std::vector<aoc::world::CommissionMarker>& markers) {
    std::string out;
    for (const auto& m : markers)
        out += fmt::format("{}{} at ({}, {}) radius {:.0f}", out.empty() ? "" : ", ",
                           m.display == 1 ? "circle" : "point", std::llround(m.center[0]), std::llround(m.center[1]),
                           m.radius);
    return out;
}


/// Who a commission's Currency is shown and paid to at `node` (world::commission_currency_paid; docs/mayor-commissions.md
/// "Currency"): a citizen or the mayor of it (node_citizen_of), and the rank of their reputation with it. nullopt under
/// AOC_COMMISSION_CURRENCY=off (read once), and for no character: then no Currency is shown or paid.
std::optional<aoc::world::CommissionPayee> GameServer::commission_payee(const std::string& character_id, int64_t node) const {
    static const bool off = aoc::config::dev_settings::choice("AOC_COMMISSION_CURRENCY") == "off";
    if (off || character_id.empty()) return std::nullopt;
    return aoc::world::CommissionPayee{node_citizen_of(character_id, node), node_reputations_.rank(character_id, node)};
}


aoc::world::CommissionXpScale GameServer::commission_xp_scale(const std::string& client_key) {
    aoc::world::CommissionXpScale out;
    const auto mults = character_states_.read(client_key, [](const aoc::world::Character& c) {
        return std::pair<double, double>{c.adventuring_xp_multiplier(), c.custom_xp_multiplier()};
    });
    const double adv_char = mults ? mults->first : 1.0;
    const double custom_char = mults ? mults->second : 1.0;
    out.adventuring = adv_char * custom_char * aoc::live_rates::factor(aoc::live_rates::Rate::XpCharacter);
    out.profession = custom_char * aoc::live_rates::factor(aoc::live_rates::Rate::XpProfession);
    out.node_xp = [this, client_key](int32_t raw) {
        return node_experience_amount(node_xp_for_player(raw, client_key));
    };
    return out;
}


/// The Currency `commission`'s field-2 item shows `character_id` at `node` now, each CurrencyDef id and amount
/// (commission_reward_wire's lines for commission_payee): what complete_commission would pay this moment. Empty for a row
/// without currency, and under AOC_COMMISSION_CURRENCY=off.
std::vector<std::pair<uint64_t, int32_t>> GameServer::commission_currency_shown(const std::string& character_id,
                                                                    const aoc::world::Commission& commission,
                                                                    uint64_t node) const {
    std::vector<std::pair<uint64_t, int32_t>> out;
    if (commission.reward.currency.empty()) return out;
    if (const auto payee = commission_payee(character_id, static_cast<int64_t>(node)))
        for (const auto& paid : aoc::world::commission_currency_paid(commission.reward, *payee))
            out.emplace_back(paid.currency, paid.amount);
    return out;
}


/// Fields 2 and 4 with `changed` (whole items) against what the client
/// holds; `with_quest` false sends field 4 alone. With the quest, a
/// commission that has map markers (a kill's circles, a go-to's override
/// circle; a turn-in has none) or is a Gather (an empty item, no circles:
/// pkt476), whose objective is not done and whose markers the client does not
/// hold yet -- an accept, or world entry after a login -- adds its field-3
/// item, the fields in retail's order 2, 3, 4 (pkt202); a done one adds none
/// (the client hides a marker whose objective is no longer Active).
/// One commission is one block. World entry sends all the character holds, and
/// CommissionQuestBlocks deals them into as many blocks as one reliable payload
/// takes (ReliableActorFragments::kMaxPayloadBits). They go in order, each
/// block's keys and marker ids moved on once it went, and the first that does
/// not go ends the send: the next block builds on the one before it.
/// `bits` is the size of the blocks tried, one that did not go included;
/// `markers_sent` is how many field-3 items went and `blocks_sent` how many
/// blocks. True when every block went. A commission whose block alone does not
/// fit is left out and said in the log, and does not make it false: sending it
/// again would leave it out again.
bool GameServer::send_commission_items(ClientState& cs, const std::string& client_key,
                           const std::vector<const aoc::world::CommissionInstance*>& changed, bool with_quest,
                           size_t& bits, size_t* markers_sent, size_t* blocks_sent) {
    bits = 0;
    if (markers_sent) *markers_sent = 0;
    if (blocks_sent) *blocks_sent = 0;
    if (!cs.quests.exported && !(cs.quests.exported = export_quest_component(cs, client_key))) return false;
    aoc::net::CommissionQuestBlocks::Request request;
    request.commissions = changed;
    request.with_quest = with_quest;
    request.map_markers = crafting_settings().commission_map_markers;
    request.held_markers = &cs.quests.marker_ids;
    request.definitions = &design_catalogs().definitions;
    // A mayoral commission's quest shows the Currency it pays this character at its node (a citizen's reputation, the scrip).
    request.payee = [&](uint64_t node) { return commission_payee(cs.char_id, static_cast<int64_t>(node)); };
    request.xp_scale = commission_xp_scale(client_key);
    request.replication_id = [&](const aoc::world::CommissionGuid& instance) { return quest_replication_id(cs, instance); };
    request.keys = {cs.quests.cache_key, cs.quests.markers_key, cs.quests.variables_key};
    request.component = quest_component_guid(client_key);
    const auto built = aoc::net::CommissionQuestBlocks::build(commission_catalog(), request);
    for (const auto& refused : built.refused) {
        const auto state = character_states_.snapshot(client_key);
        spdlog::warn("[Commission] {}'s {} is not sent: its block alone is {} bits, past the {} bits one reliable payload "
                     "takes", state ? state->identity.name : client_key, commission_text(*refused.instance), refused.bits,
                     aoc::protocol::emit::ReliableActorFragments::kMaxPayloadBits);
    }
    for (const auto& block : built.blocks) {
        bits += block.bits();
        if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel, block.payload)) return false;
        cs.quests.cache_key = block.after.cache;
        cs.quests.markers_key = block.after.markers;
        cs.quests.variables_key = block.after.variables;
        if (blocks_sent) ++*blocks_sent;
        // The Currency each of its quests showed (none for most), for refresh_commission_currency, which looks only at a
        // quest the client holds from a block that went: one left out for its size is never sent again each second.
        if (with_quest)
            for (const auto* c : block.commissions) {
                const auto* row = commission_catalog().commission(c->quest);
                auto shown = row ? commission_currency_shown(cs.char_id, *row, c->node)
                                 : std::vector<std::pair<uint64_t, int32_t>>{};
                cs.quests.currency_shown[aoc::world::commission_guid_hex(c->instance)] = std::move(shown);
            }
        if (block.markers.empty()) continue;
        const auto state = character_states_.snapshot(client_key);
        const std::string who = state ? state->identity.name : client_key;
        for (const auto& item : block.markers) {
            cs.quests.marker_ids.insert(item.id);
            const auto circles = commission_circles_text(item.step ? item.step->markers : item.commission->markers);
            spdlog::info("[Commission] {}'s map shows {}: {} (ObjectiveMarkerCache, field 3, item {}, {} bits)", who,
                         item.commission->title, circles.empty() ? "(no circles, a Gather's empty item)" : circles, item.id,
                         block.markers_bits);
        }
        if (markers_sent) *markers_sent += block.markers.size();
    }
    return true;
}


/// The quest's deletes from fields 2 and 4 (pkt575), and from field 3 when
/// the client holds its map markers -- the circle goes. Retail was not seen
/// deleting field 3 (its client hides a marker whose objective is not
/// Active); the delete keeps the client's cache as the server's. A multi-step
/// go-to has one field-3 item for each point it sent a circle for, under the
/// point's own ReplicationID (commission_step_guid of the row's objective
/// instance): every one the client holds goes, a point already reached
/// included (the client hid its circle and still holds the item), and the
/// point's id is forgotten with the quest's. `commission_row` is the row as
/// the book held it, so the points are named from it: callers hand it over
/// before the book forgets it.
/// `markers_removed`, when given, says whether field 3's went too.
bool GameServer::send_commission_removed(ClientState& cs, const std::string& client_key,
                             const aoc::world::CommissionInstance& commission_row, size_t& bits,
                             bool* markers_removed) {
    namespace emit = aoc::protocol::emit;
    if (markers_removed) *markers_removed = false;
    const auto key = aoc::world::commission_guid_hex(commission_row.instance);
    const auto it = cs.quests.ids.find(key);
    if (it == cs.quests.ids.end()) {
        bits = 0;
        return true;  // the client never held it
    }
    // The field-3 items the client holds for it: its own, and a point's for each point a circle was sent for.
    std::vector<uint32_t> circles;
    std::vector<std::string> step_keys;
    if (cs.quests.marker_ids.count(it->second) > 0) circles.push_back(it->second);
    if (const auto* commission = commission_catalog().commission(commission_row.quest)) {
        for (uint32_t k = 0; k < commission->steps.size(); ++k) {
            auto step_key = aoc::world::commission_guid_hex(
                aoc::world::commission_step_guid(commission_row.objective_instance, k));
            const auto step_id = cs.quests.ids.find(step_key);
            if (step_id == cs.quests.ids.end()) continue;
            if (cs.quests.marker_ids.count(step_id->second) > 0) circles.push_back(step_id->second);
            step_keys.push_back(std::move(step_key));
        }
    }
    const bool marked = !circles.empty();
    emit::QuestFastArray<emit::QuestInstanceWire> quests;
    emit::QuestFastArray<emit::QuestObjectiveMarkerWire> markers;
    emit::QuestFastArray<emit::QuestVariablesWire> variables;
    quests.base_key = static_cast<int32_t>(cs.quests.cache_key);
    quests.array_key = cs.quests.cache_key + 1;
    quests.deleted = {it->second};
    markers.base_key = static_cast<int32_t>(cs.quests.markers_key);
    markers.array_key = cs.quests.markers_key + 1;
    markers.deleted = circles;
    variables.base_key = static_cast<int32_t>(cs.quests.variables_key);
    variables.array_key = cs.quests.variables_key + 1;
    variables.deleted = {it->second};
    const auto f2 = emit::QuestCodec::quest_cache(quests);
    const auto f3 = emit::QuestCodec::marker_cache(markers);
    const auto f4 = emit::QuestCodec::variables_array(variables);
    std::vector<std::pair<uint32_t, const emit::BunchWriter*>> fields{{emit::QuestCodec::kQuestCacheField, &f2}};
    if (marked) fields.push_back({emit::QuestCodec::kMarkerCacheField, &f3});
    fields.push_back({emit::QuestCodec::kVariablesField, &f4});
    if (!send_quest_fields(cs, client_key, fields, bits)) return false;
    cs.quests.cache_key += 1;
    cs.quests.variables_key += 1;
    if (marked) {
        cs.quests.markers_key += 1;
        for (const auto id : circles) cs.quests.marker_ids.erase(id);
        if (markers_removed) *markers_removed = true;
    }
    for (const auto& step_key : step_keys) cs.quests.ids.erase(step_key);
    cs.quests.ids.erase(it);
    cs.quests.currency_shown.erase(key);
    return true;
}


/// Field 2 again for each held commission whose Currency is not what its item last showed (cs.quests.currency_shown): the
/// player's rank or citizenship with the commission's node moved since it went -- a completion's or a buy order's reputation,
/// a crate's, `!noderep`, a join, a renounce, `!mayor`. complete_commission pays at the standing of the moment it completes,
/// so the journal follows that standing and shows what completing pays (retail's accept-time or completion-time rule is
/// UNKNOWN, docs/mayor-commissions.md "Currency"). From settle_commissions, each second; the client replaces the item it
/// holds under the same ReplicationID. A send that did not go is tried again the next second.
void GameServer::refresh_commission_currency(ClientState& cs, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state, const aoc::world::CommissionBook& book) {
    std::vector<const aoc::world::CommissionInstance*> stale;
    std::string said;
    for (const auto& c : book.active()) {
        const auto* row = commission_catalog().commission(c.quest);
        if (!row || row->reward.currency.empty()) continue;
        // Only a quest whose field-2 item went: one the client does not hold goes with world entry's or the accept's own send.
        const auto shown = cs.quests.currency_shown.find(aoc::world::commission_guid_hex(c.instance));
        if (shown == cs.quests.currency_shown.end()) continue;
        const auto now = commission_currency_shown(cs.char_id, *row, c.node);
        if (shown->second == now) continue;
        stale.push_back(&c);
        std::string lines;
        for (const auto& [currency, amount] : now)
            lines += fmt::format("{}{} {}", lines.empty() ? "" : " + ", amount,
                                 currency == aoc::world::kNodeCurrencyDef ? "scrip" : "reputation");
        said += fmt::format("{}{} now {}", said.empty() ? "" : "; ", row->title, lines.empty() ? "none" : lines);
    }
    if (stale.empty()) return;
    size_t bits = 0;
    const bool sent = send_commission_items(cs, client_key, stale, true, bits);
    spdlog::info("[Commission] {}'s standing with a node moved: field 2 goes again ({} bits){} with the Currency it pays: {}",
                 state.identity.name, bits, sent ? "" : ", NOT sent", said);
}


/// A quest toast: ECalloutType 15, EChatCategory 6, the title and NCS/<key>
/// (Quest_Toast_Started, _Completed, _Abandoned), as retail's.
bool GameServer::send_quest_toast(ClientState& cs, const std::string& client_key, const std::string& title, const char* key,
                      uint64_t toast) {
    namespace emit = aoc::protocol::emit;
    if (cs.callouts.full()) return false;
    emit::Callout callout;
    callout.title = title;
    callout.localized_table = "NCS";
    callout.localized_key = key;
    callout.type = 15;
    callout.chat_category = 6;
    callout.toast_record = toast;
    callout.creation_ticks = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    callout.key = new_commission_guid();
    const auto next = cs.callouts.next();
    const auto payload = emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id, callout);
    if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel,
                              controller_rpc_block(emit::CalloutCodec::kCalloutQueueReplicationField, payload)))
        return false;
    cs.callouts.added();
    return true;
}


/// The book is full: retail's toast (quest_limit_callout). At 30 the client's card takes no click and says nothing, so no 718
/// or 382 comes for accept_refusal to answer; this says it when a board opens on a full book and on the accept that fills one,
/// moments this server chose (#601, docs/crafting.md, C5 "A character's commissions").
void GameServer::send_quest_limit_toast(const std::string& client_key, const std::string& who, const std::string& where) {
    const bool sent = send_stamped_callout(client_key, aoc::protocol::emit::quest_limit_callout());
    spdlog::info("[Commission] {} holds {} commissions at {}: Quest_Limit_Reached {}", who,
                 aoc::world::CommissionBook::kMaxActive, where, sent ? "sent" : "not sent");
}


/// Retail's node-XP line after a completion (pkt532): Node/PlayerNodeExperience
/// with the node's name and the amount, type 0, chat 48. It only says what
/// the reward names: the node earns it in earn_node_experience (node_experience.inl). The amount is said at
/// AOC_NODE_XP_RATE, as the node earns it.
bool GameServer::send_node_experience_callout(ClientState& cs, const std::string& client_key, const std::string& node_name,
                                  int32_t amount) {
    namespace emit = aoc::protocol::emit;
    amount = node_experience_amount(amount);
    if (cs.callouts.full() || amount <= 0) return false;
    emit::Callout callout;
    callout.localized_table = "Node";
    callout.localized_key = "PlayerNodeExperience";
    callout.format_args = {{"NodeName", node_name}, {"ExpAmount", std::to_string(amount)}};
    callout.type = 0;
    callout.chat_category = 48;
    callout.creation_ticks = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    callout.key = new_commission_guid();
    const auto next = cs.callouts.next();
    const auto payload = emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id, callout);
    if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel,
                              controller_rpc_block(emit::CalloutCodec::kCalloutQueueReplicationField, payload)))
        return false;
    cs.callouts.added();
    return true;
}


/// The heartbeat: once the character is in the world, its commissions read
/// and the active ones sent -- fields 2 and 4 whole, and field 3 with the map
/// circles of those not done, in as many blocks as one reliable payload takes
/// (send_commission_items), the first against the keys the connection holds
/// (0 after a login), each next one against the block before. Once they are
/// all sent, each second: a go-to commission whose holder stands in its area
/// is advanced by one (CommissionBook::arriving, which asks
/// world/goto_arrival.h), so the client is told it is done and the 719
/// completes it like any done one; a multi-step go-to whose holder stands in
/// the area of a point that is awake reaches that point instead
/// (CommissionProgress::reach) and is done at its last.
void GameServer::settle_commissions(ClientState& cs, const std::string& client_key) {
    if (!cs.world_bootstrap_complete || commission_catalog().empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < cs.commissions_next) return;
    cs.commissions_next = now + std::chrono::seconds(1);
    if (cs.quests.sent) {
        // The go-to commissions the character has arrived at. One that stands nowhere known costs nothing, and a dead
        // one arrives nowhere (as in settle_story_quests). advance_commission changes an instance in place and adds or
        // erases none, so the pointers arriving() returns hold (credit_commission_kill walks its kills the same way).
        if (!cs.position_current) return;
        // A loaded book with nothing in it settles nothing below (no currency to refresh, nothing held, nowhere to
        // arrive): not a copy of the whole character every second for it.
        if (const auto id = character_states_.id_of(client_key); id && *id == cs.commissions_of) {
            const auto loaded = commission_books_.find(*id);
            if (loaded != commission_books_.end() && loaded->second.active().empty()) return;
        }
        const auto state = character_states_.snapshot(client_key);
        if (!state || state->dead) return;
        auto* book = commission_book(cs, *state);
        if (!book) return;
        // A held mayoral commission whose Currency moved with the player's standing shows what it pays now.
        refresh_commission_currency(cs, client_key, *state, *book);
        // The Collect objectives that count, from what the bags hold: every 3 s, and the bags are read only for a character
        // that has one (CommissionProgress::holding).
        if (now >= cs.commission_holding_next) {
            cs.commission_holding_next = now + std::chrono::seconds(3);
            commission_progress_.holding(cs, client_key, *state);
        }
        const auto& at = *cs.position_current;
        for (const auto& arrival : book->arriving(commission_catalog(), at[0], at[1])) {
            const auto why = fmt::format("arrived in its area ({:.0f} m from its centre)", arrival.distance_cm / 100);
            if (arrival.steps.empty())
                advance_commission(cs, client_key, *state, *book, *arrival.instance, 1, why);
            else
                commission_progress_.reach(cs, client_key, *state, *arrival.instance, arrival.steps, why);
        }
        return;
    }
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    if (!cs.quests.exported) {
        cs.quests.exported = export_quest_component(cs, client_key);
        if (!cs.quests.exported) return;
    }
    auto* book = commission_book(cs, *state);
    if (!book) return;
    std::vector<const aoc::world::CommissionInstance*> active;
    for (const auto& c : book->active()) active.push_back(&c);
    if (active.empty()) {
        cs.quests.sent = true;  // nothing held, nothing to send
        return;
    }
    // Sent is true only once every block went. A block that did not go, or a send that threw, leaves it false and the
    // next second sends again: from the keys the blocks that went left, so the circles they carried are not sent twice
    // (their marker ids are kept), and their quests and variables go again as whole items, which replace the client's
    // under the same ReplicationID.
    size_t bits = 0, markers = 0, blocks = 0;
    const bool sent = send_commission_items(cs, client_key, active, true, bits, &markers, &blocks);
    cs.quests.sent = sent;
    std::string said;
    for (const auto* c : active) said += (said.empty() ? "" : "; ") + commission_text(*c);
    spdlog::info("[Commission] {}'s {} commission(s) go to the QuestConsumerComponent ({}, {} bits in {} block(s){}): {}",
                 state->identity.name, active.size(), quest_fields_text(markers > 0), bits, blocks,
                 sent ? "" : ", NOT sent", said);
}


// ---- F on a board or a box ------------------------------------------------

/// The site whose interactable a 78 names.
std::optional<size_t> GameServer::commission_site_of(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable) const {
    for (size_t i = 0; i < commission_sites_.size(); ++i) {
        const auto ic = commission_sites_[i].interactable();
        if (ic.ObjectId == interactable.ObjectId && ic.ServerId == interactable.ServerId &&
            ic.Randomizer == interactable.Randomizer)
            return i;
    }
    return std::nullopt;
}


/// A C5 board's site as the board site the list, the window and the accept work on. Its refresh window is the one
/// board class's (design/commissions.json's board_class) all of C5's boards share; a node board's is its t61 record's,
/// NodeBoardInteraction::site_of. The list, the window and the accept read the window from the site alone.
aoc::world::CommissionBoardSite GameServer::commission_board_site_of(const CommissionSite& site) {
    const double refresh = aoc::world::commission_refresh_time(synchronized_seconds(),
                                                               commission_catalog().board_class().refresh_minutes);
    return {commission_catalog().boards()[site.row], site.board_placement.board_guid, site.label(), refresh};
}


/// The board whose id is `id`, with where it stands and what it offers; nothing
/// for an id no board has. The one place a 718 finds the board of a preview:
/// a C5 board's id is its row's ("<place>:<kind>"), a node's is "plot:" and its
/// spawn key (NodeBoardInteraction::board_site). A drop box has the id of the
/// board beside it and is never the answer.
std::optional<aoc::world::CommissionBoardSite> GameServer::commission_board_site(const std::string& id) {
    for (const auto& site : commission_sites_)
        if (site.board && site.id == id) return commission_board_site_of(site);
    if (node_board_interaction_) return node_board_interaction_->board_site(id);
    return std::nullopt;
}


/// How far F reaches: a board's ICD 360 + 100 cm, a box's 200 + 30 plus this
/// server's own 1.5 m (TurnInBoxClass::press_reach_cm, which the nodes' boxes
/// reach by as well).
double GameServer::commission_reach_cm(const CommissionSite& site) {
    const auto& catalog = commission_catalog();
    return site.board ? catalog.board_class().reach_cm() : catalog.box_class().press_reach_cm();
}


/// A drop box's window (191, with its node), and `id` kept as the open one:
/// a box of C5's and any other's open the same.
void GameServer::open_turn_in_window(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const std::string& id, const std::string& label, uint64_t node) {
    namespace emit = aoc::protocol::emit;
    const std::string& who = state.identity.name;
    const auto parameters = emit::CommissionBoardCodec::open_turn_in_window_parameters(node);
    if (!send_controller_rpc(cs, cs.addr, client_key, emit::CommissionBoardCodec::kClientOpenCommissionTurnInWindow,
                             parameters)) {
        spdlog::warn("[Commission] The window of {} could not be sent to {}", label, who);
        return;
    }
    cs.turn_in_window = ClientState::CommissionWindow{id, std::chrono::steady_clock::now()};
    spdlog::info("[Commission] {} opens {} (ClientOpenCommissionTurnInWindow 191, {} bits, node {:#x})", who, label,
                 parameters.bit_pos(), node);
}


/// A board's list for this character (handle 56) and its window (190), the
/// board's id kept as the open one, and the offers said in the log. `site` is
/// any board's: a C5 board's, or another's that a resolver answers. True once
/// the window went out; false when it did not open (the commissions could not
/// be read, which a callout says, or the window could not be sent).
bool GameServer::open_commission_board(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           const aoc::world::CommissionBoardSite& site) {
    namespace emit = aoc::protocol::emit;
    const std::string& who = state.identity.name;
    auto* book = commission_book(cs, state);
    if (!book) {
        send_trade_callout(cs, client_key, "Your commissions could not be read; try again shortly.");
        spdlog::info("[Commission] {} opens {}: refused, the commissions were not read", who, site.label);
        return false;
    }
    const bool list_sent = send_board_list(cs, client_key, site, *book);
    const bool dialog = send_controller_rpc(cs, cs.addr, client_key,
                                            emit::CommissionBoardCodec::kClientOpenCommissionBoardDialog,
                                            emit::CommissionBoardCodec::open_board_dialog_parameters())
                            .has_value();
    cs.commission_board = ClientState::CommissionWindow{site.row.id, std::chrono::steady_clock::now()};
    if (book->full()) send_quest_limit_toast(client_key, who, site.label);
    std::string offers;
    for (const auto quest : site.row.commissions) {
        const auto* c = commission_catalog().commission(quest);
        if (!c) continue;
        const auto* mine = book->find_quest(quest);
        offers += (offers.empty() ? "" : ", ") +
                  fmt::format("{} ({} x{}{})", c->title, aoc::world::commission_objective_type_name(c->type), c->count,
                              mine ? fmt::format(", yours {}/{}", mine->count, mine->target)
                                   : book->completed_since(quest, site.refresh)
                                         ? std::string(", completed already")
                                         : std::string{});
    }
    spdlog::info("[Commission] {} opens {}: CurrentCommissionBoard (handle 56) {}, ClientOpenCommissionBoardDialog "
                 "(190){}; offers {}", who, site.label, list_sent ? "sent" : "unchanged or not sent",
                 dialog ? "" : " could not be sent", offers);
    return dialog;
}


/// A 78 on a board's or a box's IC, from `handle_interact` before the
/// stations: a board's list and its window, or a box's window. True when the
/// 78 named one, whatever came of it.
bool GameServer::handle_commission_interact(ClientState& cs, const std::string& client_key,
                                const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    const auto index = commission_site_of(request.interactable);
    if (!index) return false;
    const auto& site = commission_sites_[*index];
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    spdlog::info("[Commission] {} presses F on {} (ZoneID {})", who, site.label(),
                 request.zone_id ? std::to_string(*request.zone_id) : std::string("none sent"));
    const auto view = cs.commission_views.find(*index);
    if (view == cs.commission_views.end() || !view->second.opened) {
        spdlog::info("[Commission] {} is not open to {}; ignored", site.label(), who);
        return true;
    }
    const auto distance = distance_to_point(cs, site.at());
    const double reach = commission_reach_cm(site);
    if (!distance || *distance > reach) {
        spdlog::info("[Commission] {} asks {} for its window from {}, past its {:.0f} cm; refused", who, site.label(),
                     distance ? fmt::format("{:.0f} cm", *distance) : std::string("nowhere known"), reach);
        return true;
    }
    if (!state) return true;
    if (!site.board) {
        open_turn_in_window(cs, client_key, *state, site.id, site.label(), site.box_placement.node);
        return true;
    }
    open_commission_board(cs, client_key, *state, commission_board_site_of(site));
    return true;
}


/// The previews of `site`'s board for this connection, by its id, new at each refresh (send_board_list puts a held
/// commission's back).
ClientState::CommissionPreviews& GameServer::board_previews(ClientState& cs, const aoc::world::CommissionBoardSite& site,
                                                double refresh) {
    auto& previews = cs.commission_previews[site.row.id];
    if (previews.refresh != refresh) {
        previews.refresh = refresh;
        previews.by_quest.clear();
        for (const auto quest : site.row.commissions) previews.by_quest[quest] = new_commission_guid();
    }
    return previews;
}


/// The board's list for this character (handle 56), sent when it differs
/// from the last one sent. True when it went out.
bool GameServer::send_board_list(ClientState& cs, const std::string& client_key, const aoc::world::CommissionBoardSite& site,
                     const aoc::world::CommissionBook& book) {
    namespace emit = aoc::protocol::emit;
    const auto& catalog = commission_catalog();
    auto& previews = board_previews(cs, site, site.refresh);
    // A commission held shows its card held on every board that lists it (#772, #1152).
    aoc::world::keep_held_previews(book, previews.by_quest);
    const auto list = aoc::world::commission_board_list(catalog, site.row, site.board_guid, previews.by_quest, &book,
                                                        site.refresh, &design_catalogs().definitions,
                                                        commission_xp_scale(client_key));
    if (!crafting_settings().commission_board_list) {
        spdlog::info("[Commission] The list of {} is not sent: config/crafting.json's commission_board_list is off",
                     site.label);
        return false;
    }
    const auto block = emit::CommissionBoardCodec::list_block(list);
    const std::string shadow = std::to_string(block.bit_pos()) + ":" +
                               std::string(reinterpret_cast<const char*>(block.data()), (block.bit_pos() + 7) / 8);
    if (shadow == cs.commission_list_sent) return false;
    if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel, block)) {
        spdlog::warn("[Commission] The list of {} could not be sent", site.label);
        return false;
    }
    cs.commission_list_sent = shadow;
    spdlog::info("[Commission] CurrentCommissionBoard of {} sent: {} commissions, {} bits (refresh {:.0f})",
                 site.label, list.previews.size(), block.bit_pos(), site.refresh);
    return true;
}


// ---- 718 accept -----------------------------------------------------------

/// Says no: the callout and the log line.
void GameServer::refuse_commission(ClientState& cs, const std::string& client_key, const std::string& who,
                       const std::string& what, const std::string& callout, const std::string& why) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    spdlog::info("[Commission] {} is refused {}: {} -- \"{}\"{}", who, what, why, callout,
                 shown ? "" : " (the callout could not be sent)");
}


/// The board nearest the player, and how far; nothing when none is known.
std::optional<std::pair<size_t, double>> GameServer::nearest_commission_board(const ClientState& cs) const {
    std::optional<std::pair<size_t, double>> best;
    for (size_t i = 0; i < commission_sites_.size(); ++i) {
        if (!commission_sites_[i].board) continue;
        const auto d = distance_to_point(cs, commission_sites_[i].at());
        if (d && (!best || *d < best->second)) best = {{i, *d}};
    }
    return best;
}


/// Accepts `commission` from the board `site` for this character: stored,
/// added to fields 2 and 4, the Started toast. Why not, else.
std::optional<std::string> GameServer::accept_commission(ClientState& cs, const std::string& client_key,
                                             const aoc::world::CharacterSnapshot& state,
                                             const aoc::world::CommissionBoardSite& site,
                                             const aoc::world::Commission& commission,
                                             const aoc::world::CommissionGuid& preview, const char* via) {
    auto* book = commission_book(cs, state);
    if (!book) return std::string("Your commissions could not be read; try again shortly.");
    const auto& catalog = commission_catalog();
    const double now = synchronized_seconds();
    if (const auto refusal = book->accept_refusal(commission, site.refresh)) return refusal;
    auto& made = book->accept(commission, site.row, new_commission_guid(), new_commission_guid(), preview,
                              std::ceil(now), commission.next ? new_commission_guid() : aoc::world::CommissionGuid{});
    const auto copy = made;
    if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.progress(state.identity.id, aoc::telemetry::Milestone::CommissionAccept, commission.name, static_cast<int64_t>(copy.node), commission.count);
    store_commission(state, copy);
    size_t bits = 0, markers = 0;
    const bool sent = send_commission_items(cs, client_key, {&copy}, true, bits, &markers);
    const bool toast = send_quest_toast(cs, client_key, commission.title, "Quest_Toast_Started",
                                        catalog.toasts().started);
    spdlog::info("[Commission] {} accepts {} at {} ({}): instance {}, preview {}, objective {} x{} -- "
                 "QuestConsumerComponent {} {} ({} bits), Quest_Toast_Started {}", state.identity.name,
                 commission_text(copy), site.label, via, aoc::world::commission_guid_hex(copy.instance),
                 aoc::world::commission_guid_hex(preview), commission.objective_name, commission.count,
                 quest_fields_text(markers > 0), sent ? "sent" : "NOT sent", bits, toast ? "sent" : "not sent");
    if (book->full()) send_quest_limit_toast(client_key, state.identity.name, site.label);
    // A Collect counts what the bags hold already (fish caught before the commission was taken).
    commission_progress_.holding(cs, client_key, state);
    return std::nullopt;
}


/// 718 ServerNCSBoardAcceptCommission: the preview it names, at the board
/// whose list this connection holds -- accepted only while the board's list
/// for the window now still offers its quest. A dialog held open over a
/// refresh keeps the previews of the window before, and a commission that
/// fell off the list is refused, one completed in that window among them
/// (completed_since is held against this window's refresh and would let it
/// through, a repeat every window).
void GameServer::handle_accept_commission(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                              size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string who = state->identity.name;
    const auto guid = emit::CommissionBoardCodec::read_guid_parameter(data, data_len, pos, payload_bits);
    if (!guid)
        return refuse_commission(cs, client_key, who, "an accept", "The commission could not be read.",
                                 fmt::format("a ServerNCSBoardAcceptCommission (718) of {} bits this server cannot "
                                             "read", payload_bits));
    spdlog::info("[Commission] {} asks to accept preview {} (ServerNCSBoardAcceptCommission 718, {} bits)", who,
                 aoc::world::commission_guid_hex(*guid), payload_bits);
    // Boards that list the same commission share a held one's preview (keep_held_previews, #1152), and keep it until their
    // refresh after the commission is abandoned or done: a guid more than one board names is the open window's board's card.
    const std::string* board = nullptr;
    uint64_t quest = 0;
    for (const auto& [id, previews] : cs.commission_previews)
        for (const auto& [q, preview] : previews.by_quest)
            if (preview == *guid && (!board || (cs.commission_board && id == cs.commission_board->board))) {
                board = &id;
                quest = q;
            }
    std::optional<aoc::world::CommissionBoardSite> site;
    if (board) site = commission_board_site(*board);
    const auto* commission = commission_catalog().commission(quest);
    if (!site || !commission)
        return refuse_commission(cs, client_key, who, "an accept", "That commission is no longer offered.",
                                 "no board list of this connection names that preview");
    const auto& offered = site->row.commissions;
    if (std::find(offered.begin(), offered.end(), quest) == offered.end())
        return refuse_commission(cs, client_key, who, "an accept", "That commission is no longer offered.",
                                 fmt::format("{} is not on {}'s list for the window from {:.0f}", commission->name,
                                             site->label, site->refresh));
    const auto distance = distance_to_point(cs, site->row.position_cm);
    if (!distance || *distance > 1000)
        return refuse_commission(cs, client_key, who, "an accept", "You are too far from the board.",
                                 distance ? fmt::format("{:.0f} cm from {}", *distance, site->label)
                                          : std::string("where the player stands is not known"));
    if (const auto refusal = accept_commission(cs, client_key, *state, *site, *commission, *guid, "718"))
        return refuse_commission(cs, client_key, who, "an accept", *refusal,
                                 commission->name + " was not accepted");
    // The list does not change on an accept; the client marks it itself by
    // the quest's QuestPreviewGuid.
}


// ---- progress ---------------------------------------------------------------

/// Adds `n` to one of this character's Active commissions, stores it and
/// sends field 4's item again (and field 2's at the count); what happened.
std::string GameServer::advance_commission(ClientState& cs, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, aoc::world::CommissionBook& book,
                               aoc::world::CommissionInstance& c, uint32_t n, const std::string& why,
                               bool stored) {
    const int step = c.step();
    const auto added = book.credit(c, n, std::ceil(synchronized_seconds()));
    if (!added) return commission_text(c) + ": nothing to add";
    // Field 2 goes again when an objective finished: the next one woke, or the commission is done.
    return report_commission(cs, client_key, state, c, added, why, stored, c.done() || c.step() != step);
}


/// A commission whose count has just moved by `added`: stored (unless `stored`: the caller's transaction did it), field 4's
/// item sent again, and field 2's too when `with_quest`; what happened.
std::string GameServer::report_commission(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                              const aoc::world::CommissionInstance& c, uint32_t added, const std::string& why,
                              bool stored, bool with_quest) {
    const auto copy = c;
    if (!stored) store_commission(state, copy);
    size_t bits = 0;
    const bool sent = send_commission_items(cs, client_key, {&copy}, with_quest, bits);
    const auto said = fmt::format("{} (+{}, {}) -- {} {} ({} bits){}", commission_text(copy), added, why,
                                  copy.done() ? "RepQuestVariables done and ReplicatedQuestCache bRewardAggregated"
                                              : "RepQuestVariables Count",
                                  sent ? "sent" : "NOT sent", bits,
                                  copy.done() ? "; complete it from the quest journal" : "");
    spdlog::info("[Commission] {}'s {}", state.identity.name, said);
    return said;
}


/// A kill (from award_kill): each of the killer's Active kill commissions
/// whose `spawns` hold the creature's spawn record counts it (for a
/// starter-board kill the records its targets place, for a node board's or a
/// mayor's kill the credit records of its TagQuery, and then only when the row's `assets`
/// hold the creature's asset: Commission::credits_kill_of).
void GameServer::credit_commission_kill(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                            uint64_t actor) {
    if (!actor || commission_catalog().empty() || !crafting_settings().commission_kill_credit) return;
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end() || !entry->second.placement.spawn_record) return;
    const auto& placement = entry->second.placement;
    auto* book = commission_book(cs, state);
    if (!book) return;
    for (auto* c : book->crediting_kill(commission_catalog(), placement.spawn_record, placement.definition_guid))
        advance_commission(cs, client_key, state, *book, *c, 1,
                           fmt::format("kill of {} {}, spawn record {:#x}, asset {:#x}",
                                       placement.display_name.empty() ? placement.archetype : placement.display_name,
                                       placement.id, placement.spawn_record, placement.definition_guid));
}


// ---- 719 complete, 374 abandon ------------------------------------------------

// Each reward goes to the container its item belongs in, as retail's do
// (the fighter's complete_commission): a resource -- a glint,
// Certificate_T*_Glint, tagged "item.resource.cert" -- into a worn resource
// bag that takes it (pkt531: Dim Glint x1 to the bag's cell 0), anything
// else -- the coffers and the Commissioner's Cache, untagged -- into the
// backpack (pkt530: the cache x3 to slot 7). craft_items routes them so.

/// The rewards of `commission` bound for a resource bag (`resource`) or the
/// backpack, as "Dim Glint x1, Dull Glint x8".
std::string GameServer::reward_lines(const aoc::world::Commission& commission, bool resource) {
    std::string out;
    for (const auto& item : commission.reward.items)
        if (equipment_service().is_resource({item.item, 0}) == resource)
            out += (out.empty() ? "" : ", ") + item_display_name(item.item) + fmt::format(" x{}", item.count);
    return out;
}


/// Why the rewards cannot go where they belong before anything is made: a
/// resource with no worn bag to go in -- every worn resource bag takes every
/// resource (ItemDefinition::bag_accepts). Room is craft_items' to find.
std::optional<std::string> GameServer::reward_bag_refusal(const aoc::world::CharacterSnapshot& state,
                                              const aoc::world::Commission& commission) {
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state.identity.id);
    } catch (const std::exception&) {}  // craft_items reads it again, and says why
    if (!inventory) return std::nullopt;
    for (const auto& item : commission.reward.items) {
        const aoc::items::ItemVariant variant{item.item, 0};
        if (!equipment_service().is_resource(variant)) continue;
        bool taken = false;
        for (const auto slot : aoc::items::kResourceBagSlots)
            taken = taken || (equipment_service().resource_bag(*inventory, slot) &&
                              equipment_service().bag_accepts(*inventory, slot, variant));
        if (!taken)
            return fmt::format("{} goes in a resource bag, and you wear none that takes it. Wear one, then complete "
                               "the commission again.", item_display_name(item.item));
    }
    return std::nullopt;
}


/// Where each new stack went, for the log: "Worn Riverlands Mercenary's
/// Coffer x1 to backpack slot 7, Dim Glint x1 to resource bag 23 cell 0".
std::string GameServer::reward_places(const aoc::items::EquipmentService::CraftResult& made) {
    std::string out;
    for (const auto& item : made.made) {
        std::string where = "?";
        for (const auto& [slot, held] : made.inventory.backpack)
            if (held.id == item.id) where = fmt::format("backpack slot {}", slot);
        for (const auto& [slot, held] : made.inventory.quest)
            if (held.id == item.id) where = fmt::format("quest storage slot {}", slot);
        for (const auto& [bag, cells] : made.inventory.resource_bags)
            for (const auto& [cell, held] : cells)
                if (held.id == item.id) where = fmt::format("resource bag {} cell {}", static_cast<int>(bag), cell);
        for (const auto& [slot, held] : made.inventory.equipment)
            if (held.id == item.id) where = fmt::format("equipment slot {}", static_cast<int>(slot));
        out += (out.empty() ? "" : ", ") + item_display_name(item.variant.item_id) +
               fmt::format(" x{} to {}", item.quantity, where);
    }
    return out;
}


/// What a mayoral commission's completion paid, after its 236 Adds and before its XP, in buy_order_announce_payment's order
/// (retail's of a crate delivery and a buy-order turn-in; INFERRED for a commission, no capture holds one): OwnerInfo's
/// reputation (field 13), then for the scrip the 266 in Node_Currency_Tier and the wallet, then the 115 Node/ReputationGained
/// callout. Nothing for a commission that paid neither. False when a message that was due did not go.
bool GameServer::announce_commission_payout(ClientState& cs, const std::string& client_key, int64_t node, int64_t scrip,
                                int64_t reputation) {
    namespace emit = aoc::protocol::emit;
    static_assert(aoc::world::kNodeCurrencyDef == emit::ConstructionCodec::kRewardCurrency,
                  "the scrip a commission pays is the one the 266's Node_Currency_Tier shows");
    bool sent = true;
    if (reputation > 0)
        if (const auto now = character_states_.snapshot(client_key))
            sent = replicate_reputation(cs, cs.addr, client_key, *now) && sent;
    if (scrip > 0) {
        if (!send_controller_rpc(cs, cs.addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                 emit::VendorCodec::currency_callout_parameters(emit::ConstructionCodec::kRewardTier, scrip))) {
            spdlog::warn("[Commission] The 266 for {}'s {} scrip could not be sent", client_key, scrip);
            sent = false;
        }
        if (const auto now = character_states_.snapshot(client_key))
            sent = replicate_wallet(cs, cs.addr, client_key, *now) && sent;
    }
    if (reputation <= 0) return sent;
    const auto stamp = aoc::net::new_callout_stamp();
    const auto callout = emit::ConstructionCodec::reputation_gained_callout(city_node_catalog().label(node), reputation,
                                                                           stamp.ticks, stamp.key);
    if (!aoc::net::send_callout(cs, client_key, callout,
                                [&](ClientState& to, const std::string& key, uint32_t field, const emit::BunchWriter& p) {
                                    return send_controller_rpc(to, to.addr, key, field, p).has_value();
                                })) {
        spdlog::warn("[Commission] The reputation callout for {} could not be sent", client_key);
        sent = false;
    }
    return sent;
}


/// Completes a done commission: the rewards (236 Adds) onto the equal stacks
/// held, else as new stacks, each in its own container, the XP, the node-XP
/// line, the Completed toast, the deletes -- retail's order (the fighter's
/// pkt525-575). Why not, else; a container that cannot take its rewards
/// gives nothing, and the commission stays done, to complete again.
/// A mayoral commission also pays its Currency (commission_payee, docs/mayor-commissions.md "Currency"): the scrip and a
/// citizen's reputation, stored with the items, and announced after the 236 Adds (announce_commission_payout).
std::optional<std::string> GameServer::complete_commission(ClientState& cs, const std::string& client_key,
                                               const aoc::world::CharacterSnapshot& state,
                                               const aoc::world::CommissionGuid& instance, const char* via) {
    auto* book = commission_book(cs, state);
    if (!book) return std::string("Your commissions could not be read; try again shortly.");
    auto* c = book->find(instance);
    if (!c) return std::string("That commission is not one of yours.");
    const auto* commission = commission_catalog().commission(c->quest);
    if (!commission) return std::string("That commission is not known here.");
    if (!c->done())
        return fmt::format("Finish its objective first: {}.", commission_counts(*c));
    const std::string& id = state.identity.id;
    // The rewards, in one stored step, each where it belongs.
    if (auto refusal = reward_bag_refusal(state, *commission)) {
        spdlog::info("[Commission] {}'s rewards for {} are not given: {} ({})", state.identity.name, commission->name,
                     reward_lines(*commission, true), "no worn resource bag takes them");
        return refusal;
    }
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    for (const auto& item : commission->reward.items) {
        aoc::items::EquipmentService::CraftOutput made;
        made.item_id = item.item;
        made.quantity = item.count;
        made.quality = item.quality;
        made.top_up = true;  // a second coffer joins the first (docs/inventory-domain.md "Grants top up an equal stack")
        outputs.push_back(made);
    }
    // A mayoral commission's Currency (docs/mayor-commissions.md "Currency"), at the player's citizenship and rank with the
    // commission's node now: the scrip into the wallet (economy.adjust) and the reputation onto their standing with the node
    // (NodeReputations::grant), both in the transaction below. A wallet not read this session gives nothing yet.
    const auto paid_node = static_cast<int64_t>(c->node);
    int64_t scrip = 0, reputation = 0;
    if (const auto payee = commission_payee(id, paid_node))
        for (const auto& paid : aoc::world::commission_currency_paid(commission->reward, *payee)) {
            if (paid.currency == aoc::world::kNodeCurrencyDef) scrip += paid.amount;
            else if (paid.currency == aoc::world::kNodeReputationCurrency) reputation += paid.amount;
        }
    if (scrip > 0 && !stored_.wallet_restored(id)) {
        spdlog::info("[Commission] {}'s rewards for {} are not given: the stored wallet was not read this session",
                     state.identity.name, commission->name);
        return std::string("Your wallet could not be read; complete the commission again shortly.");
    }
    // The completion is stored in the transaction that gives the rewards (the inventory save's companion): a write that fails gives
    // nothing and leaves the commission done to complete again, never the rewards given and the commission still claimable after a
    // restart. The completed instance is staged on a copy of the book; the book itself completes once the commit is through.
    const double completed_at = synchronized_seconds();
    auto staged_book = *book;
    const auto staged = staged_book.complete(instance, completed_at);
    // A mayoral commission (C3) counts one completion on the bought commission it was taken from -- the quest's preview is that
    // one's guid -- at its node, up to the record's MayoralCompletionCount, stored in the same transaction as the rewards; memory
    // takes it after the commit. One that expired meanwhile pays the player and counts nothing (staged_completion).
    const auto mayoral_node = static_cast<int64_t>(c->node);
    std::optional<aoc::world::NodeMayorCommissions> node_count;
    if (commission->mayoral && mayor_commissions_)
        node_count = mayor_commissions_->staged_completion(mayoral_node, c->preview, commission->mayoral->completion_count);
    aoc::items::EquipmentService::CraftResult made;
    // The reputation is the same transaction's (buy_order_settle's shape); memory takes it only after the commit.
    const auto grant = reputation > 0 ? node_reputations_.grant(id, paid_node, static_cast<float>(reputation))
                                      : aoc::net::NodeReputations::Also{};
    std::vector<aoc::net::CharacterPersistence::MoneyChange> money;
    if (scrip > 0) money.push_back({aoc::world::kNodeCurrencyDef, scrip, {aoc::storage::pg::MoneyReason::CommissionReward}});
    const auto companion = [&](aoc::storage::pg::Session& session) {
        if (staged) aoc::storage::pg::QuestStore::save(session, id, *staged);
        if (node_count) aoc::storage::pg::MayorCommissionStore::write(session, mayoral_node, *node_count);
        if (grant) grant(session);
    };
    try {
        // The inventory save's transaction, as it always was; the scrip's economy.adjust joins it when there is scrip.
        stored_.store_with_money(postgres_inventory(), id, money, [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Commission}, [&] {
                made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity, {}, outputs,
                                                       &GameServer::random_item_instance_id, fdatetime_now_ticks());
            });
        }, companion);
    } catch (const std::exception& ex) {
        // craft_items' three room refusals: "No room in the worn resource bags", "Backpack full", "Quest items full".
        // Anything else (the quest row, the mayoral count, the wallet's economy.adjust, the reputation row) rolled back
        // too, and making bag room would not help: the player is told to try again, the log says what failed.
        const std::string what = ex.what();
        spdlog::info("[Commission] {}'s rewards for {} could not be made: {}", state.identity.name, commission->name,
                     what);
        if (what.find("resource bag") != std::string::npos)
            return fmt::format("Your resource bag has no room for {}. Make room, then complete the commission again.",
                               reward_lines(*commission, true));
        if (what.find("Backpack") != std::string::npos)
            return fmt::format("Your backpack has no room for {}. Make room, then complete the commission again.",
                               reward_lines(*commission, false));
        if (what.find("Quest items full") != std::string::npos)
            return std::string("Your bags have no room for the rewards; the commission waits.");
        return std::string("Your rewards could not be stored; complete the commission again shortly.");
    }
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Commission, id, fmt::format("{:#x}", commission->quest), commission->name, aoc::drop_log::items_of(made.made));
    if (grant) node_reputations_.committed(id, paid_node);
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    if (node_count) {
        // The completion that reaches the count retires the commission into a completed cooling entry (staged_completion).
        int32_t count = 0;
        for (const auto& active : node_count->active)
            if (active.instance_guid == c->preview) count = active.completions;
        std::string retired;
        if (!count) {
            count = commission->mayoral->completion_count;
            for (const auto& cooling : node_count->cooling)
                if (cooling.completed && cooling.record == commission->quest)
                    retired = fmt::format(", completed, cooling until {}", cooling.cooldown_end);
        }
        // A War Preparations that reached its count gives the node a war token here: adopt calls back, and the node summary
        // (AvailableWars) is pushed to whoever holds it (game_server.cpp, set_war_tokens_changed).
        mayor_commissions_->adopt(mayoral_node, std::move(*node_count));
        spdlog::info("[MayorCommissions] {:#x} {:#x} completion {}/{}{} ({} completed {})", static_cast<uint64_t>(mayoral_node),
                     commission->quest, count, commission->mayoral->completion_count, retired, state.identity.name, commission->name);
    } else if (commission->mayoral) {
        spdlog::info("[MayorCommissions] {:#x}: {}'s completion of {} counts on no node (the bought commission no longer runs "
                     "there -- expired, or completed {} times --, or the mayoral commissions are unavailable)",
                     static_cast<uint64_t>(mayoral_node), state.identity.name, commission->name, commission->mayoral->completion_count);
    }
    const bool events = send_trade_storage_events(cs, cs.addr, client_key, state, made.before, made.inventory);
    if (!events) cs.equipment_restore_sent = false;
    const bool payout = announce_commission_payout(cs, client_key, paid_node, scrip, reputation);
    // The XP: Adventuring, and a profession's (a gathering turn-in's Mining,
    // to Miner) under its certification's cap.
    int64_t adventuring = 0, profession = 0;
    uint64_t profession_type = 0;
    for (const auto& xp : commission->reward.experience) {
        if (xp.leveling_type == aoc::protocol::emit::ExperienceReplicationCodec::kAdventuring) adventuring += xp.amount;
        else {
            profession += xp.amount;
            profession_type = xp.leveling_type;
        }
    }
    const auto xp_said = grant_artisan_xp(state, profession_type, profession, adventuring, aoc::telemetry::XpSource::Commission);
    // The node of the board it was accepted at earns what the reward names (inferred, protocol notes "Node
    // experience"): the commission's own node, a C5 board's place's and any other board's. The line names a C5 board's
    // place; another board's node by the city nodes' names.
    const auto node_xp = node_xp_for_player(commission->reward.node_xp, client_key);
    earn_node_experience(c->node, node_xp);
    const auto* place = crafting_catalog().place(c->board.substr(0, c->board.find(':')));
    auto node_name = place ? place->display_name : city_node_catalog().label(static_cast<int64_t>(c->node));
    if (node_name.empty()) node_name = c->board;
    // A GM's accept of a row by biome has no node (GmBoardAccept::resolve): nothing earned, so nothing is said.
    const bool node_line = (place || c->node != 0) && send_node_experience_callout(cs, client_key, node_name, node_xp);
    const bool toast = send_quest_toast(cs, client_key, commission->title, "Quest_Toast_Completed",
                                        commission_catalog().toasts().completed);
    size_t bits = 0;
    bool circle = false;
    const bool removed = send_commission_removed(cs, client_key, *c, bits, &circle);
    const auto done = book->complete(instance, completed_at);   // stored with the rewards above
    if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.progress(id, aoc::telemetry::Milestone::CommissionComplete, commission->name, static_cast<int64_t>(c->node), scrip, reputation);
    spdlog::info("[Commission] {} completes {} ({}): {}{}; XP {}; node-XP line {}; Quest_Toast_Completed {}; {} "
                 "deletes {} ({} bits{}); rewards are retail's sample ({}); paid {} Node_Currency and {} reputation with {:#x}{}",
                 state.identity.name, done ? commission_text(*done) : commission->name, via, reward_places(made),
                 events ? " (236 Adds sent)" : " (the containers go again)", xp_said, node_line ? "sent" : "not sent",
                 toast ? "sent" : "not sent", quest_fields_text(circle), removed ? "sent" : "NOT sent", bits,
                 circle ? ", the map circle goes" : "", "design/commissions.json", scrip, reputation,
                 static_cast<uint64_t>(paid_node), payout ? "" : " (a payout message was not sent)");
    destinies_.on_event(client_key, aoc::destinies::event::quest_completed("Commission"));   // the Destinies' CompleteQuest tasks
    return std::nullopt;
}


/// 719 ServerNCSCompleteCommission: the quest it names, wherever the player
/// stands. Retail's Complete button is the quest journal's
/// (WBP_CommissionRewards in WBP_JournalQuestDetails; "Collect All" sends one
/// 719 a commission): UCommissionRewards::HandleCompleteCommissionClicked
/// sends the quest's InstanceGuid and nothing else, and the fighter's 719
/// (pkt525) follows no board interaction. No board, no distance.
void GameServer::handle_complete_commission(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                                size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string who = state->identity.name;
    const auto guid = emit::CommissionBoardCodec::read_guid_parameter(data, data_len, pos, payload_bits);
    if (!guid)
        return refuse_commission(cs, client_key, who, "a completion", "The commission could not be read.",
                                 fmt::format("a ServerNCSCompleteCommission (719) of {} bits this server cannot read",
                                             payload_bits));
    spdlog::info("[Commission] {} asks to complete {} (ServerNCSCompleteCommission 719, {} bits)", who,
                 aoc::world::commission_guid_hex(*guid), payload_bits);
    if (refused_while_dead(cs, client_key, "complete a commission")) return;
    // The Destinies window's Claim button sends this same RPC with a milestone quest's instance (features/destinies, docs/destinies.md "Claim").
    if (destinies_.on_claim(client_key, *guid)) return;
    if (const auto refusal = complete_commission(cs, client_key, *state, *guid, "719"))
        return refuse_commission(cs, client_key, who, "a completion", *refusal, "not completed");
}


/// Abandons one: out of the book and the store, the deletes, the toast.
std::optional<std::string> GameServer::abandon_commission(ClientState& cs, const std::string& client_key,
                                              const aoc::world::CharacterSnapshot& state,
                                              const aoc::world::CommissionGuid& instance, const char* via) {
    auto* book = commission_book(cs, state);
    if (!book) return std::string("Your commissions could not be read; try again shortly.");
    const auto gone = book->abandon(instance);
    if (!gone) return std::string("That commission is not one of yours.");
    forget_commission(state, instance);
    size_t bits = 0;
    bool circle = false;
    const bool removed = send_commission_removed(cs, client_key, *gone, bits, &circle);
    const auto* commission = commission_catalog().commission(gone->quest);
    if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.progress(state.identity.id, aoc::telemetry::Milestone::CommissionAbandon, commission ? std::string_view(commission->name) : std::string_view{}, static_cast<int64_t>(gone->node), 0, 0, gone->quest);
    const bool toast = commission && send_quest_toast(cs, client_key, commission->title, "Quest_Toast_Abandoned",
                                                      commission_catalog().toasts().abandoned);
    spdlog::info("[Commission] {} abandons {} ({}): {} deletes {} ({} bits{}), Quest_Toast_Abandoned {}",
                 state.identity.name, commission_text(*gone), via, quest_fields_text(circle),
                 removed ? "sent" : "NOT sent", bits, circle ? ", the map circle goes" : "",
                 toast ? "sent" : "not sent");
    return std::nullopt;
}


/// 374 ServerAbandonQuests: each quest it names that is one of this
/// character's commissions.
void GameServer::handle_abandon_quests(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                           size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const auto request = emit::CommissionBoardCodec::read_abandon(data, data_len, pos, payload_bits);
    if (!request) {
        spdlog::warn("[Commission] {} sent a ServerAbandonQuests (374) of {} bits this server cannot read; ignored",
                     state->identity.name, payload_bits);
        return;
    }
    spdlog::info("[Commission] {} asks to abandon {} quest(s) (ServerAbandonQuests 374, state {}, {} bits)",
                 state->identity.name, request->quests.size(),
                 request->state ? std::to_string(*request->state) : std::string("not sent"), payload_bits);
    for (const auto& guid : request->quests) {
        // A story quest's (story_quests.inl), when it is none of the
        // commissions.
        if (abandon_story_quest(cs, client_key, guid, "374")) continue;
        if (const auto refusal = abandon_commission(cs, client_key, *state, guid, "374"))
            spdlog::info("[Commission] {}'s abandon of {}: {}", state->identity.name,
                         aoc::world::commission_guid_hex(guid), *refusal);
    }
}


// ---- 994 turn-in ------------------------------------------------------------

/// The bits of a 994, for the log: a derived layout shows up at once when
/// it is wrong (R3).
std::string GameServer::payload_bit_text(const uint8_t* data, size_t pos, uint64_t bits) {
    std::string out;
    for (uint64_t i = 0; i < bits && i < 8192; ++i) out.push_back(((data[(pos + i) >> 3] >> ((pos + i) & 7)) & 1) ? '1' : '0');
    return out;
}


/// 994 ServerTurnInItems at a drop box: each delivery's stacks, found by
/// their GUIDs in the bags, taken in one stored step up to what the
/// objective still needs; the Removes; the count. A delivery that takes
/// nothing is sent back in 295.
void GameServer::handle_turn_in_items(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                          size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string who = state->identity.name;
    const auto request = emit::CommissionBoardCodec::read_turn_in(data, data_len, pos, payload_bits);
    spdlog::info("[Commission] {} turns in (ServerTurnInItems 994, {} bits{}): {}", who, payload_bits,
                 request ? "" : ", NOT readable", payload_bit_text(data, pos, payload_bits));
    const auto reject = [&](const std::string& callout, const std::string& why) {
        bool rejected = false;
        if (request)
            rejected = send_controller_rpc(cs, cs.addr, client_key,
                                           emit::CommissionBoardCodec::kClientTurnInCommissionItemsRejection,
                                           emit::CommissionBoardCodec::turn_in_parameters(*request))
                           .has_value();
        refuse_commission(cs, client_key, who, "a turn-in", callout,
                          why + (rejected ? " (295 sent)" : request ? " (295 could not be sent)" : ""));
    };
    if (!request) return reject("The delivery could not be read.", "the 994's layout (derived, R3) did not read");
    for (const auto& d : request->deliveries) {
        std::string lines;
        for (const auto& item : d.items) {
            lines += fmt::format(" item {:#x} ({} selected, {} location(s):", item.record, item.selected.size(),
                                 item.locations.size());
            for (const auto& at : item.locations)
                lines += fmt::format(" {} x{} at {}", aoc::world::commission_guid_hex(at.item), at.quantity,
                                     static_cast<int>(at.location));
            lines += ")";
        }
        spdlog::info("[Commission]   delivery: context {}, objective {:#x};{}", aoc::world::commission_guid_hex(d.context),
                     d.objective, lines);
    }
    if (refused_while_dead(cs, client_key, "turn items in")) return;
    // The box nearest to the player and how far, with its name for the log: C5's, or a node's (PlotActors).
    std::optional<std::pair<std::string, double>> box;
    for (const auto& site : commission_sites_) {
        if (site.board) continue;
        const auto d = distance_to_point(cs, site.at());
        if (d && (!box || *d < box->second)) box.emplace(site.label(), *d);
    }
    if (plot_actors_ && node_board_interaction_ && cs.position_current)
        if (const auto node_box = plot_actors_->nearest_box(*cs.position_current))
            if (!box || node_box->second < box->second)
                box.emplace(node_board_interaction_->box_label(node_box->first), node_box->second);
    if (!box || box->second > 1000)
        return reject("Deliver items at a Commission Drop Box.",
                      box ? fmt::format("{:.0f} cm from the nearest box", box->second)
                          : std::string("where the player stands is not known"));
    auto* book = commission_book(cs, *state);
    if (!book) return reject("Your commissions could not be read; try again shortly.", "the store was not read");
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state->identity.id);
    } catch (const std::exception& ex) {
        return reject("Your bags could not be read.", std::string("the inventory was not read: ") + ex.what());
    }
    if (!inventory) return reject("Your bags could not be read.", "no stored inventory");
    // Every stack held, by its GUID (32 hex digits; the plan compares them in lower case).
    // One plan for the whole request: a commission several deliveries name is taken for once, up to its target
    // (aoc::world::CommissionDeliveryPlan), not up to its target once per delivery.
    std::vector<aoc::world::CommissionDeliveryPlan::Held> held;
    inventory->for_each_carried([&](const aoc::items::ItemInstance& stack) {
        held.push_back({stack.id, stack.variant.item_id, stack.quantity});
    });
    aoc::world::CommissionDeliveryPlan plan(held);
    std::string why;
    for (const auto& d : request->deliveries) {
        // The context is the quest's InstanceGuid (the research's reading),
        // else its objective's; else the 994's QuestRecordId names it.
        aoc::world::CommissionInstance* c = book->find(d.context);
        if (!c)
            for (const auto& each : book->active())
                if (each.objective_instance == d.context || (each.next && each.next->instance == d.context))
                    c = book->find(each.instance);
        if (!c && request->quest_record) c = book->find_quest(*request->quest_record);
        const auto* commission = c ? commission_catalog().commission(c->quest) : nullptr;
        if (!c || !commission) {
            why += fmt::format("{}context {} is none of this character's commissions", why.empty() ? "" : "; ",
                               aoc::world::commission_guid_hex(d.context));
            continue;
        }
        // The objective that counts now: a fishing commission takes a delivery once its Collect is done (its TurnIn woke).
        // It takes any item its filter names (a mayoral War commission's 13 resources; an Artisan turn-in's one).
        const auto wanted = commission->turn_in_items_at(c->step());
        if (commission->type_at(c->step()) != aoc::world::CommissionObjectiveType::TurnIn ||
            c->status != aoc::world::CommissionStatus::Active) {
            why += fmt::format("{}{} takes no delivery ({}, {})", why.empty() ? "" : "; ", commission->title,
                               aoc::world::commission_objective_type_name(commission->type_at(c->step())),
                               aoc::world::commission_status_name(c->status));
            continue;
        }
        // EItemLocation::ResourceWarehouse (client type layout): the client offers the node warehouse's
        // stacks too, but only carried stacks are held here, so such a stack would be refused as "none held" and handed
        // back with no word why (#444). Say so instead; taking from the warehouse is not built.
        constexpr uint8_t kResourceWarehouse = 14;
        for (const auto& item : d.items)
            for (const auto& at : item.locations)
                if (at.location == kResourceWarehouse)
                    return reject("Take the items out of the warehouse first.",
                                  fmt::format("the delivery names {} in the resource warehouse",
                                              aoc::world::commission_guid_hex(at.item)));
        // A line's locations carry the amount the player chose from each stack; its selected FItemInstances name the
        // same stacks whole. Both were planned, so a stack named in both was taken past the amount chosen, up to all
        // of it (#444: 14 chosen, 19 taken). The locations rule where there are any; selected only stands in without.
        std::vector<std::pair<std::string, uint32_t>> named;
        for (const auto& item : d.items) {
            if (item.record && !std::binary_search(wanted.begin(), wanted.end(), item.record)) continue;
            for (const auto& at : item.locations)
                named.push_back({aoc::world::commission_guid_hex(at.item), static_cast<uint32_t>(std::max(0, at.quantity))});
            if (item.locations.empty())
                for (const auto& selected : item.selected) named.push_back({selected.instance.id, selected.quantity});
        }
        // The slot lock of a trade (docs/player-trade.md:3352-3368): a stack of the player's offer among the stacks a delivery names refuses the whole turn-in, with the 295 and the callout of any other
        // refusal. Nothing is taken or counted yet: the plan is applied only after every delivery has been read.
        for (const auto& stack : named)
            if (trade_service_.offered(client_key, stack.first))
                return reject(std::string(aoc::player_trade::kOfferedItemCalloutText),
                              fmt::format("the delivery names {}, which is in the offer of its trade", stack.first));
        if (!plan.allocate(*c, wanted, named))
            why += fmt::format("{}{}: none of the stacks named is {}{} held", why.empty() ? "" : "; ", commission->title,
                               item_display_name(commission->item_at(c->step())),
                               wanted.size() > 1 ? fmt::format(" or another of its {} items", wanted.size()) : std::string{});
    }
    std::vector<aoc::items::InventorySession::Take> takes;
    for (const auto& t : plan.takes()) takes.push_back({t.id, t.quantity});
    if (takes.empty()) return reject("Nothing you hold can be delivered for this commission.", why.empty() ? "nothing named" : why);
    // The counts the delivery makes are stored in the transaction that takes its items (the inventory save's
    // companion): a failed write leaves both the items and the counts as they were, never items gone uncounted.
    std::vector<aoc::world::CommissionInstance> counted;
    for (const auto& [c, n] : plan.credits()) {
        auto copy = *c;
        if (book->credit(copy, n, std::ceil(synchronized_seconds()))) counted.push_back(std::move(copy));
    }
    aoc::items::EquipmentService::CraftResult made;
    try {
        postgres_inventory().with_companion(
            [&](aoc::storage::pg::Session& session) {
                for (const auto& c : counted) aoc::storage::pg::QuestStore::save(session, state->identity.id, c);
            },
            [&] {
                postgres_inventory().with_reason({aoc::storage::pg::ItemReason::CommissionTurnIn}, [&] {
                    made = equipment_service().craft_items(state->identity.id, state->identity.class_name,
                                                           kBackpackStorage.capacity, takes, {},
                                                           &GameServer::random_item_instance_id, fdatetime_now_ticks());
                });
            });
    } catch (const std::exception& ex) {
        return reject("The delivery could not be taken.", std::string("the inventory and the count were not stored: ") + ex.what());
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state->identity.id,
                                                                                                 made.inventory);
    if (!send_trade_storage_events(cs, cs.addr, client_key, *state, made.before, made.inventory))
        cs.equipment_restore_sent = false;
    for (const auto& [c, n] : plan.credits())
        advance_commission(cs, client_key, *state, *book, *c, n,
                           fmt::format("{} delivered at {}", n, box->first), true);
    if (!why.empty()) spdlog::info("[Commission]   not delivered: {}", why);
}


// ---- GM commands (docs/chat-commands.md) ------------------------------------

/// `!commission` and `!goboard`.
void GameServer::add_commission_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    // The commission of the character's a game master's words name, or its
    // first.
    const auto pick = [this](aoc::world::CommissionBook& book, const std::string& words)
        -> aoc::world::CommissionInstance* {
        if (words.empty()) return book.active().empty() ? nullptr : book.find(book.active().front().instance);
        for (const auto* c : commission_catalog().named(words))
            if (auto* mine = book.find_quest(c->quest)) return mine;
        return nullptr;
    };
    table.add({"!commission", "[list | accept <name> | progress [n] [name] | complete [name] | claim [name] | "
                              "give [name] | abandon [name] | reset]",
               "your commissions: lists them and what the nearest board offers; accepts one of the nearest board's "
               "without its window, or any node board's row from anywhere; adds progress (a kill or a delivery; on a Collect objective it counts the bags, "
               "on a multi-step go-to it reaches the points); makes the objective done (said of a done one, "
               "completes it); completes it with its rewards as 719 would; gives a turn-in's or a Collect "
               "objective's items; abandons one; or forgets them all",
               [this, &cs, client_key, pick](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("Character is no longer in the world");
                   if (commission_catalog().empty()) return in.reply("No commissions are loaded");
                   auto* book = commission_book(cs, *state);
                   if (!book) return in.reply("Your commissions could not be read; try again in 30 s");
                   const std::string verb = in.empty() ? "list" : aoc::world::crafting_word(in.arguments[0]);
                   const auto& catalog = commission_catalog();
                   // Up to `n` points of a multi-step go-to reached, the lowest active one at a time as an arrival reaches them
                   // (CommissionProgress::reach_lowest); crediting the row would leave a count its points do not make. What to
                   // say, from the count reached; `when_done` ends the line of a row that is Done now.
                   const auto reach_points = [&](aoc::world::CommissionInstance& row, uint32_t n, const std::string& why,
                                                 const std::string& when_done) -> std::string {
                       const auto reached = commission_progress_.reach_lowest(cs, client_key, *state, row, n, why);
                       if (!reached) return commission_text(row) + ": no point to reach";
                       return fmt::format("{}: {} point(s) reached{}", commission_text(row), reached,
                                          row.done() ? when_done : std::string{});
                   };
                   if (verb == "list") {
                       in.reply(fmt::format("{} commission(s):", book->active().size()));
                       for (const auto& c : book->active()) in.reply(commission_text(c));
                       const auto nearby = nearest_commission_board(cs);
                       if (nearby) {
                           const auto& site = commission_sites_[nearby->first];
                           std::string offers;
                           for (const auto quest : catalog.boards()[site.row].commissions)
                               if (const auto* c = catalog.commission(quest))
                                   offers += (offers.empty() ? "" : ", ") + c->title +
                                             fmt::format(" ({} x{})", aoc::world::commission_objective_type_name(c->type),
                                                         c->count);
                           in.reply(fmt::format("{} ({:.0f} m) offers: {}", site.label(), nearby->second / 100.0, offers));
                       }
                       return;
                   }
                   if (verb == "accept") {
                       const auto nearby = nearest_commission_board(cs);
                       const aoc::world::Commission* chosen = nullptr;
                       if (nearby) {
                           const auto& offered = catalog.boards()[commission_sites_[nearby->first].row].commissions;
                           for (const auto* c : catalog.named(in.join(1)))
                               if (std::find(offered.begin(), offered.end(), c->quest) != offered.end()) chosen = c;
                       }
                       if (!chosen && node_board_offers_) {
                           // No board here offers it: a node board's row, taken off the window's list (GmBoardAccept).
                           const auto taken = aoc::net::GmBoardAccept::resolve(catalog, *node_board_offers_, in.join(1), true);
                           const auto* refused = std::get_if<aoc::net::GmBoardAccept::Refused>(&taken);
                           if (refused && (refused->ambiguous || !nearby)) return in.reply(refused->text);
                           if (!refused) {
                           const auto& row = std::get<aoc::net::GmBoardAccept::Taken>(taken);
                           const auto preview = new_commission_guid();
                           spdlog::info("[Commission] {} accepts {} (GM, off the board's list): {}", state->identity.name,
                                        row.commission->name, row.site.label);
                           if (const auto refusal = accept_commission(cs, client_key, *state, row.site, *row.commission,
                                                                      preview, "!commission accept, GM"))
                               return in.reply(*refusal);
                           return in.reply(row.commission->title + " accepted from " + row.site.label + ": " +
                                           row.commission->summary);
                           }
                       }
                       if (!nearby) return in.reply("No board stands anywhere near");
                       const auto& site = commission_sites_[nearby->first];
                       if (!chosen)
                           return in.reply("The nearest board, " + site.label() + ", offers no \"" + in.join(1) +
                                           "\"; !commission lists what it offers");
                       const auto board = commission_board_site_of(site);
                       const auto previews = board_previews(cs, board, board.refresh);
                       if (const auto refusal = accept_commission(cs, client_key, *state, board, *chosen,
                                                                  previews.by_quest.at(chosen->quest),
                                                                  "!commission accept"))
                           return in.reply(*refusal);
                       return in.reply(chosen->title + " accepted: " + chosen->summary);
                   }
                   if (verb == "progress") {
                       uint32_t n = 1;
                       size_t from = 1;
                       if (in.size() > 1 && in.number(1)) {
                           n = *in.number(1);
                           from = 2;
                       }
                       if (!n || n > 1000) return in.reply("Progress is 1 to 1000");
                       auto* c = pick(*book, in.join(from));
                       if (!c) return in.reply("No commission of yours matches; !commission lists them");
                       const auto* commission = catalog.commission(c->quest);
                       // A Collect objective counts what the bags hold and nothing is credited: a credited count is taken back by
                       // the next holding() (every 3 s). Bags that could not be read are said, not the stored count.
                       if (commission && commission->type_at(c->step()) == aoc::world::CommissionObjectiveType::Collect) {
                           // from_json refuses a Collect row without filter items (commission_catalog.cpp), so there is a front().
                           const auto carried = item_display_name(commission->filter_items.front());
                           if (!commission_progress_.holding(cs, client_key, *state))
                               return in.reply(fmt::format("{} cannot count the {} you carry: your bags could not be read; "
                                                           "try again shortly", commission->title, carried));
                           return in.reply(fmt::format("{} counts the {} you carry: {}/{}{}", commission->title, carried,
                                                       c->count, c->target,
                                                       c->done() ? "; complete it from the quest journal"
                                                       : c->count < c->target ? "; !commission give puts the rest in your bags"
                                                                              : ""));
                       }
                       // A multi-step go-to reaches its lowest active point, n times (a point a reach wakes is the next lowest),
                       // as an arrival does; crediting it would leave a count its points do not make.
                       if (commission && commission->has_steps()) {
                           return in.reply(reach_points(*c, n, "!commission progress", "; complete it from the quest journal"));
                       }
                       return in.reply(advance_commission(cs, client_key, *state, *book, *c, n, "!commission progress"));
                   }
                   // `complete` makes the objective done; said again of a
                   // done one, it completes it as 719 would (`claim`).
                   if (verb == "complete" || verb == "claim") {
                       auto* c = pick(*book, in.join(1));
                       if (!c) return in.reply("No commission of yours matches; !commission lists them");
                       if (verb == "complete" && !c->done())
                           {
                               // A multi-step go-to is done by its points, all of them reached the way `progress` reaches
                               // them: crediting its Custom would send a Done quest whose points are still Active.
                               const auto* row = catalog.commission(c->quest);
                               if (row && row->has_steps()) {
                                   return in.reply(reach_points(*c, static_cast<uint32_t>(row->steps.size()), "!commission complete",
                                                                "; !commission complete again claims its rewards"));
                               }
                               auto said = advance_commission(cs, client_key, *state, *book, *c, c->remaining(),
                                                              "!commission complete");
                               // A two-objective commission (a fishing one) credited only its Collect: its TurnIn is
                               // active now, and the next `complete` fills that one.
                               return in.reply(said + (c->next && !c->done()
                                                           ? "; the TurnIn step is now active; !commission complete again fills it"
                                                           : "; !commission complete again claims its rewards"));
                           }
                       const auto text = commission_text(*c);
                       if (const auto refusal = complete_commission(
                               cs, client_key, *state, c->instance,
                               verb == "claim" ? "!commission claim" : "!commission complete"))
                           return in.reply(*refusal);
                       return in.reply(text + ": completed, rewards given");
                   }
                   if (verb == "give") {
                       // A turn-in's or a Collect objective's item, as many as it still needs, at quality 1 -- a turn-in's to
                       // deliver at a drop box, a Collect's counted from the bags at once (give_recipe_stacks does not end in a
                       // recount). The Collect counts are looked at first, so what it still needs is what the bags lack now and
                       // not at the last look (the answer is not asked: a failed read leaves the stored counts).
                       commission_progress_.holding(cs, client_key, *state);
                       aoc::world::CommissionInstance* c = nullptr;
                       if (in.size() > 1) c = pick(*book, in.join(1));
                       else
                           // A turn-in that is not done first, then a Collect objective that is not.
                           for (const auto kind : {aoc::world::CommissionObjectiveType::TurnIn,
                                                   aoc::world::CommissionObjectiveType::Collect})
                               for (const auto& each : book->active()) {
                                   const auto* commission = catalog.commission(each.quest);
                                   if (!c && commission && commission->type_at(each.step()) == kind && !each.done())
                                       c = book->find(each.instance);
                               }
                       const auto* commission = c ? catalog.commission(c->quest) : nullptr;
                       const bool collects = commission &&
                                             commission->type_at(c->step()) == aoc::world::CommissionObjectiveType::Collect;
                       if (!commission ||
                           (commission->type_at(c->step()) != aoc::world::CommissionObjectiveType::TurnIn && !collects))
                           return in.reply("No turn-in or Collect commission of yours matches; accept one at a board");
                       const uint32_t n = c->remaining();
                       if (!n) return in.reply(commission_text(*c) + ": it needs nothing more");
                       // A Collect's item is its filter's first (from_json refuses a Collect row without one).
                       const auto wanted = collects ? commission->filter_items.front() : commission->item_at(c->step());
                       const auto failed = give_recipe_stacks(cs, client_key, wanted, n, 1, {aoc::storage::pg::ItemReason::GmGive, state->identity.id});
                       if (failed.empty() && drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Gm, state->identity.id, "!commission give", commission->title, {{wanted, n, 1, -1}});
                       spdlog::info("[Commission] A game master is given {} x{} for {} (!commission give){}",
                                    item_display_name(wanted), n, commission->title,
                                    failed.empty() ? std::string{} : " -- not given: " + failed);
                       // What got in is counted whether or not all of it did. Bags that could not be read are said, not the
                       // stored count.
                       const bool read = !collects || commission_progress_.holding(cs, client_key, *state);
                       if (!failed.empty())
                           return in.reply("Not given: " + failed + " (resources go in a worn resource bag: wear one)");
                       if (!collects)
                           return in.reply(fmt::format("{} x{} in your bags: deliver them at a Commission Drop Box",
                                                       item_display_name(wanted), n));
                       if (!read)
                           return in.reply(fmt::format("{} x{} in your bags: your bags could not be read, so {} is not counted yet",
                                                       item_display_name(wanted), n, commission->title));
                       return in.reply(fmt::format("{} x{} in your bags: {} counts {}/{}{}", item_display_name(wanted), n,
                                                   commission->title, c->count, c->target,
                                                   c->done() ? "; complete it from the quest journal" : ""));
                   }
                   if (verb == "abandon") {
                       auto* c = pick(*book, in.join(1));
                       if (!c) return in.reply("No commission of yours matches; !commission lists them");
                       const auto instance = c->instance;
                       if (const auto refusal = abandon_commission(cs, client_key, *state, instance, "!commission abandon"))
                           return in.reply(*refusal);
                       return in.reply("Abandoned");
                   }
                   if (verb == "reset") {
                       // Copies: the rows go from the book below, and a multi-step go-to's points are named from the row.
                       const auto all = book->active();
                       for (const auto& removed : all) {
                           size_t bits = 0;
                           send_commission_removed(cs, client_key, removed, bits);
                       }
                       book->clear();
                       int stored = 0;
                       try {
                           stored = quest_store().remove_all(state->identity.id);
                       } catch (const std::exception& ex) {
                           spdlog::warn("[Commission] {}'s commissions could not be deleted from the store: {}",
                                        state->identity.name, ex.what());
                       }
                       cs.commission_list_sent.clear();
                       spdlog::info("[Commission] {}'s commissions are reset (!commission reset): {} removed, {} rows "
                                    "deleted", state->identity.name, all.size(), stored);
                       return in.reply(fmt::format("{} commission(s) removed, completions forgotten", all.size()));
                   }
                   in.reply("Usage: !commission [list | accept <name> | progress [n] [name] | complete [name] | "
                            "claim [name] | give [name] | abandon [name] | reset]");
               }});
    table.add({"!goboard", "[place] [board|artisan|box|artisanbox]",
               "moves you 3 m in front of a commission board or drop box at a place (the nearest by default)",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   std::string key;
                   size_t words = in.size();
                   std::string which = "board";
                   if (words) {
                       const auto last = aoc::world::crafting_word(in.arguments.back());
                       if (last == "board" || last == "artisan" || last == "box" || last == "artisanbox") {
                           which = last;
                           --words;
                       }
                   }
                   if (words) {
                       const auto* place = crafting_catalog().place_named(in.join(0, words));
                       if (!place) return in.reply("No place \"" + in.join(0, words) + "\": " +
                                                   crafting_catalog().place_keys(", "));
                       key = place->key;
                   } else if (const auto nearby = nearest_commission_board(cs)) {
                       key = commission_sites_[nearby->first].place;
                   }
                   if (key.empty()) return in.reply("Where you are is not known; name the place");
                   const CommissionSite* found = nullptr;
                   for (const auto& site : commission_sites_) {
                       if (site.place != key) continue;
                       const bool artisan = which == "artisan" || which == "artisanbox";
                       const bool box = which == "box" || which == "artisanbox";
                       if (site.board == box) continue;
                       if (site.id != key + (artisan ? ":artisan" : ":starting_area")) continue;
                       found = &site;
                   }
                   if (!found) return in.reply("No " + which + " stands at " + key);
                   constexpr double kPi = 3.14159265358979323846;
                   const auto p = found->at();
                   const double yaw = found->yaw() * kPi / 180.0;
                   const double x = p[0] + 300.0 * std::cos(yaw), y = p[1] + 300.0 * std::sin(yaw), z = p[2] + 100.0;
                   const double facing = std::fmod(found->yaw() + 180.0 + 360.0, 360.0);
                   if (const auto refused = teleport_player(client_key, x, y, z, facing)) return in.reply(*refused);
                   spdlog::info("[Commission] !goboard: {} is sent to {} at ({:.1f}, {:.1f}, {:.1f})", client_key,
                                found->label(), x, y, z);
                   in.reply("To " + found->label() + ": 3 m in front of it and 1 m up; F opens it once it has opened "
                                                     "for you");
               }});
}


// ---- the Mayoral Commission Board (C3; docs/mayor-commissions.md "The Mayoral board") --------------------------------------

/// A row's FRewardInstance as the 228 and the 229 carry it (mayor_commission_codec.h's struct; QuestCodec's has the same leaves).
aoc::protocol::emit::RewardInstance GameServer::mayoral_reward_of(const aoc::protocol::emit::RewardInstanceWire& wire) {
    aoc::protocol::emit::RewardInstance out;
    out.items = wire.items;
    out.node_experience = wire.node_xp;
    out.guild_experience = wire.guild_xp;
    for (const auto& [id, amount] : wire.experience) out.experience.push_back({{id.guid, id.type}, amount});
    for (const auto& [id, amount] : wire.currency) out.currency.push_back({{id.guid, id.type}, amount});
    for (const auto& id : wire.source_tables) out.sources.push_back({id.guid, id.type});
    return out;
}


/// When a bought mayoral commission was bought: its expiration less its record's expiration term
/// (MayorCommissionCatalog::terms(record): 24 h for a War one, 48 h for the rest), on the synchronized clock its expiration is on.
double GameServer::mayoral_bought_at(uint64_t record, int64_t expiration) const {
    return static_cast<double>(expiration - mayor_commission_catalog_->terms(record).expiration_seconds);
}

double GameServer::mayoral_bought_at(const aoc::world::MayorActiveCommission& active) const {
    return mayoral_bought_at(active.record, active.expiration);
}


/// The character completed this bought commission and its record allows one completion (world::mayoral_completed_already, keyed
/// on the purchase's CommissionInstanceGuid): the card's bPlayerAlreadyCompleted, and what a 382 for it is refused for.
bool GameServer::mayoral_completed_already(const aoc::world::CommissionBook& book, const aoc::world::Commission& row,
                                      const aoc::world::MayorActiveCommission& active) {
    return aoc::world::mayoral_completed_already(book, row, active.instance_guid);
}


/// F on a node's Mayoral board (NodeBoardInteraction, within its reach): 229 ClientReceiveMayoralCommissions with each of
/// the node's bought commissions running (MayorCommissions::client_list, read only) for this character -- the client opens
/// its "Mayoral Commission Board" window on it, and only on it -- sent by MayorCommissions::open_board, with the ordinary
/// window 190 after it only when AOC_MAYORAL_BOARD_DIALOG=1 (a probe), and the board kept as the open one for the 382. A
/// card's reward is the one its row pays (the record's table at its level); a record with no row shows the 228's
/// (client_list's), and its 382 is refused. No purchase, no card: the client says "No mayoral commissions available" itself.
void GameServer::open_mayoral_board(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                        const aoc::net::MayoralBoardPress& board) {
    const std::string& who = state.identity.name;
    if (!mayor_commissions_ || !mayor_commission_catalog_) {
        spdlog::info("[Commission] {} opens {}: nothing sent, the mayoral commissions are not loaded", who, board.label);
        return;
    }
    auto* book = commission_book(cs, state);
    if (!book) {
        send_trade_callout(cs, client_key, "Your commissions could not be read; try again shortly.");
        spdlog::info("[Commission] {} opens {}: refused, the commissions were not read", who, board.label);
        return;
    }
    const auto& catalog = commission_catalog();
    auto list = mayor_commissions_->client_list(board.node);
    std::string cards;
    const auto xp_scale = commission_xp_scale(client_key);
    for (auto& entry : list) {
        const auto* row = catalog.commission(entry.record);
        if (row) {
            entry.reward = mayoral_reward_of(aoc::world::commission_reward_wire(
                *row, catalog.types(), entry.instance_guid,
                aoc::world::commission_ticks(mayoral_bought_at(entry.record, entry.expiration)),
                &design_catalogs().definitions, commission_payee(state.identity.id, board.node), xp_scale));
            entry.player_already_completed = aoc::world::mayoral_completed_already(*book, *row, entry.instance_guid);
        }
        cards += fmt::format("{}{} {:#x} {}/{}{}{}", cards.empty() ? "" : "; ", row ? row->title : std::string("(no row)"),
                             entry.record, entry.completions, row && row->mayoral ? row->mayoral->completion_count : 0,
                             entry.player_already_completed ? ", completed already" : "",
                             book->find_quest(entry.record) ? ", held" : "");
    }
    // The 229 alone opens the client's mayoral window; AOC_MAYORAL_BOARD_DIALOG=1 adds the ordinary window (190) as a probe.
    const bool with_dialog = aoc::config::dev_settings::uint("AOC_MAYORAL_BOARD_DIALOG") != 0;
    if (!mayor_commissions_->open_board(cs, cs.addr, client_key, board.node, list, with_dialog)) {
        spdlog::warn("[Commission] The list of {} could not be sent to {}", board.label, who);
        return;
    }
    cs.mayoral_board =
        ClientState::MayoralBoardWindow{board.id, board.label, board.node, board.at, std::chrono::steady_clock::now()};
    if (book->full()) send_quest_limit_toast(client_key, who, board.label);
    spdlog::info("[Commission] {} opens {} (ClientReceiveMayoralCommissions 229, node {:#x}): {} card(s){}{}", who,
                 board.label, static_cast<uint64_t>(board.node), list.size(),
                 cards.empty() ? "; none bought, so the client says \"No mayoral commissions available\"" : ": ", cards);
}


/// The board a mayoral commission is taken at, as accept_commission takes a site: its row the Mayoral board's ("plot:" and the
/// spawn key, its node, where it stands, the one record), and a refresh no completion reaches -- the repeat rule is the bought
/// commission's own (mayoral_completed_already), not a board's window.
aoc::world::CommissionBoardSite GameServer::mayoral_site(const ClientState::MayoralBoardWindow& board, uint64_t record) const {
    aoc::world::CommissionBoardSite site;
    site.row.id = board.board;
    site.row.node = static_cast<uint64_t>(board.node);
    site.row.kind = "mayoral";
    site.row.position_cm = board.at;
    site.row.commissions = {record};
    site.label = board.label;
    site.refresh = std::numeric_limits<double>::infinity();
    return site;
}


/// 382 ServerActivateMayoralCommission: the card a player clicked on the Mayoral board this connection was sent last (229). The
/// guid is the bought commission's (CommissionInstanceGuid); it must still run at that board's node, below its completion
/// count, with a row this server plays, the player within 10 m of the board and not having completed this bought commission
/// (unless its record allows that; mayoral_completed_already). Then accept_commission takes it as a 718 takes a preview: stored, fields 2/3/4 and the Started
/// toast, with QuestPreviewGuid = the card's guid, which is how the client's card finds the player's quest. Retail's reply
/// to a 382 is not captured; this is 718's. Every refusal is a callout and a log line.
void GameServer::handle_activate_mayoral_commission(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                                        size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string who = state->identity.name;
    const auto guid = emit::CommissionBoardCodec::read_guid_parameter(data, data_len, pos, payload_bits);
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_commission(cs, client_key, who, "a mayoral commission", callout, why);
    };
    if (!guid)
        return refuse("The commission could not be read.",
                      fmt::format("a ServerActivateMayoralCommission (382) of {} bits this server cannot read", payload_bits));
    spdlog::info("[Commission] {} asks to take mayoral commission {} (ServerActivateMayoralCommission 382, {} bits)", who,
                 aoc::world::commission_guid_hex(*guid), payload_bits);
    if (!cs.mayoral_board || !mayor_commissions_ || !mayor_commission_catalog_)
        return refuse("That commission is no longer offered.", "no Mayoral board's list was sent to this connection");
    const auto board = *cs.mayoral_board;
    const auto actives = mayor_commissions_->board(board.node);
    const auto active = std::find_if(actives.begin(), actives.end(), [&](const auto& a) { return a.instance_guid == *guid; });
    if (active == actives.end())
        return refuse("That commission is no longer offered.",
                      fmt::format("no commission bought at {} runs under that guid (expired, or of another node)", board.label));
    const auto* row = commission_catalog().commission(active->record);
    if (!row || !row->mayoral)
        return refuse("This commission cannot be taken on this server yet.",
                      fmt::format("{:#x} has no row in design/commissions.json: its objectives are none the server plays",
                                  active->record));
    if (active->completions >= row->mayoral->completion_count)
        return refuse("This commission has all the completions it takes.",
                      fmt::format("{} has {} of {}", row->name, active->completions, row->mayoral->completion_count));
    const auto distance = distance_to_point(cs, board.at);
    if (!distance || *distance > 1000)
        return refuse("You are too far from the board.", distance ? fmt::format("{:.0f} cm from {}", *distance, board.label)
                                                                  : std::string("where the player stands is not known"));
    auto* book = commission_book(cs, *state);
    if (book && mayoral_completed_already(*book, *row, *active))
        return refuse("You have completed this commission already.",
                      fmt::format("{} bought at {:.0f} ({}) was completed by this character, and it allows one completion",
                                  row->name, mayoral_bought_at(*active), aoc::world::commission_guid_hex(active->instance_guid)));
    if (const auto refusal = accept_commission(cs, client_key, *state, mayoral_site(board, row->quest), *row, *guid, "382"))
        return refuse(*refusal, row->name + " was not taken");
}


/// `!mayorcom`'s answer for one node (node_commands.inl, docs/chat-commands.md): `verb` empty lists what runs there, "all"
/// starts every free slot of its pool, "done" brings every one running there to its count (MayorCommissions::gm_finish, retail's
/// ServerGMAddParticipationCompletionToMayoralCommission (555) for all instances; the reply names the node boons that gave),
/// "wartoken" gives the node one war token alone (MayorCommissions::gm_grant_war_token, retail's ServerGMGrantNodeWarToken), anything
/// else is a commission of its pool (a word of its name or title, or its id) to start -- MayorCommissions::gm_start, retail's
/// ServerGMAddAndStartMayoralCommission (546) without the treasury.
std::vector<std::string> GameServer::mayoral_command(int64_t node, const std::string& label, const std::string& verb) {
    if (!mayor_commissions_ || !mayor_commission_catalog_) return {"The mayoral commissions are not loaded"};
    const auto& catalog = commission_catalog();
    const auto level = node_levels_.level_if_loaded(node);
    const auto pool = mayor_commission_catalog_->pool(node, level);
    const auto title_of = [&catalog](uint64_t record) {
        const auto* row = catalog.commission(record);
        return row ? fmt::format("{} ({})", row->title, aoc::world::commission_objective_type_name(row->type))
                   : fmt::format("{:#x} (no row: not played here)", record);
    };
    std::vector<std::string> lines;
    if (aoc::world::crafting_word(verb) == "done") {
        const auto result = mayor_commissions_->gm_finish(node);
        const auto titles = [&title_of](const std::vector<uint64_t>& ids) {
            std::string out;
            for (const auto id : ids) out += (out.empty() ? "" : "; ") + title_of(id);
            return out;
        };
        if (result.finished.empty()) {
            if (result.countless.empty()) return {fmt::format("Nothing finished at {}: {}", label, result.refusal)};
            return {fmt::format("Nothing finished at {}: {}: {}", label, result.refusal, titles(result.countless))};
        }
        lines.push_back(fmt::format("Finished at {} (cooling as completed): {}", label, titles(result.finished)));
        if (!result.countless.empty())
            lines.push_back(fmt::format("Left running (this server knows no completion count for them): {}",
                                        titles(result.countless)));
        // What the finished ones gave the node, as it stands now: a War reward has no NodeMods, and without the reward catalog
        // (design/mayor-node-rewards.json not loaded) a finished commission gives none.
        if (result.boons.empty()) {
            lines.push_back(fmt::format("No node boon on {}: {}", label,
                                        mayor_node_rewards_ ? "their node rewards hold no node modification (a War one has none)"
                                                            : "the node rewards are not loaded"));
        } else {
            const auto now = static_cast<int64_t>(synchronized_seconds());
            std::string boons;
            for (const auto& boon : result.boons) {
                const auto* mod = mayor_node_rewards_ ? mayor_node_rewards_->mod(boon.mod) : nullptr;
                const bool characters = mod && std::any_of(mod->effects.begin(), mod->effects.end(),
                                                           [](const auto& effect) { return effect.characters; });
                boons += fmt::format("{}{} {:.1f} h{}", boons.empty() ? "" : "; ", mod ? mod->name : fmt::format("{:#x}", boon.mod),
                                     static_cast<double>(boon.until - now) / 3600.0, characters ? "" : " (no character effect)");
            }
            lines.push_back(fmt::format("Node boons on {}: {}. Their character effects go on whoever qualifies in {}'s zone within a "
                                        "second{}", label, boons, label,
                                        mayor_node_boons_ ? "" : " -- but the node boon pass is not running"));
        }
        // A War Preparations gives the node a war token instead (docs/mayor-commissions.md "War tokens"), which its summary lists:
        // gm_finish's adopt pushed it (set_war_tokens_changed).
        if (!result.war_tokens.empty()) {
            const auto name = mayor_node_rewards_ ? mayor_node_rewards_->war_name(result.war_tokens.front().war) : std::string{};
            lines.push_back(fmt::format("War token(s) given to {}: {} x {} ({} held, in its node summary's AvailableWars)",
                                        label, result.war_tokens.size(),
                                        name.empty() ? fmt::format("{:#x}", result.war_tokens.front().war) : name,
                                        result.war_tokens_held));
        }
    } else if (aoc::world::crafting_word(verb) == "wartoken") {
        // One war token and nothing else, as retail's ServerGMGrantNodeWarToken (604): no commission started, finished or taken
        // out of cooling (`done` finishes every one running at the node). The summary is pushed by gm_grant_war_token's adopt.
        const auto result = mayor_commissions_->gm_grant_war_token(node);
        if (!result.war) return {fmt::format("No war token given to {}: {}", label, result.refusal)};
        const auto name = mayor_node_rewards_ ? mayor_node_rewards_->war_name(result.war) : std::string{};
        lines.push_back(fmt::format("War token given to {}: {} ({} held, in its node summary's AvailableWars). No commission was "
                                    "started or finished", label,
                                    name.empty() ? fmt::format("{:#x}", result.war) : name, result.held));
    } else if (!verb.empty()) {
        uint64_t record = 0;
        if (aoc::world::crafting_word(verb) != "all") {
            std::vector<uint64_t> named;
            for (const auto* c : catalog.named(verb))
                if (c->mayoral && std::binary_search(pool.ids.begin(), pool.ids.end(), c->quest)) named.push_back(c->quest);
            if (named.empty()) return {fmt::format("No commission of {}'s pool (level {}, {} records) is named \"{}\"", label,
                                                   static_cast<int>(level), pool.ids.size(), verb)};
            // Several match (`war` names the five War Preparations): the first that does not run there yet.
            const auto running = mayor_commissions_->board(node);
            const auto free = std::find_if(named.begin(), named.end(), [&running](uint64_t id) {
                return std::none_of(running.begin(), running.end(), [id](const auto& a) { return a.record == id; });
            });
            record = free == named.end() ? named.front() : *free;
        }
        const auto result = mayor_commissions_->gm_start(node, record, [&catalog](uint64_t id) {
            const auto* row = catalog.commission(id);
            return row && row->mayoral;
        });
        if (result.started.empty()) return {fmt::format("Nothing started at {}: {}", label, result.refusal)};
        std::string started;
        for (const auto id : result.started) started += (started.empty() ? "" : "; ") + title_of(id);
        lines.push_back(fmt::format("Started at {}, no treasury debited: {}", label, started));
    }
    const auto now = static_cast<int64_t>(synchronized_seconds());
    const auto running = mayor_commissions_->board(node);
    lines.push_back(fmt::format("{} (level {}): {} of {} slot(s) run; its pool holds {} record(s); F on the Mayoral board in its "
                                "Mayoral Hall lists them", label, static_cast<int>(level), running.size(), pool.slots,
                                pool.ids.size()));
    for (const auto& active : running) {
        const auto* row = catalog.commission(active.record);
        lines.push_back(fmt::format("  {} {}/{}, {:.1f} h left", title_of(active.record), active.completions,
                                    row && row->mayoral ? row->mayoral->completion_count : 0,
                                    static_cast<double>(active.expiration - now) / 3600.0));
    }
    return lines;
}

