// Out-of-line GameServer members split from node_foliage.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/gathering/gatherable_ground.h"

#include <numeric>


// Mints the state actor for `node`'s foliage at `level` and registers its
// components for the harvest. The actor is named by the level
// (IFA_NodeLayoutReplicator_<guid>_<level>, FName number 1): live probe of the
// running client's GObjects, 2026-10-12 -- Winstead at level 3 holds `..._3`,
// and after `!nodelevel Winstead 2` the client rebuilt it as `..._2` and
// renamed the old one `..._2_0_Destroying_UAID_...`.
//
// `previous`, the node's actor of the level just left, hands its depletion on
// to every component of the same number and species: Winstead plants the same
// components at levels 0-4, and a level-up should not regrow every felled tree.
void GameServer::open_node_foliage(const aoc::world::CityNodeRecord& node, uint8_t level,
                       const FoliageCellActor* previous) {
    aoc::world::NodeFoliage plant = node_foliage_catalog_.plant(
        node, level, aoc::net::NodeLayoutReplicators::kNodeCulture, aoc::net::NodeLayoutReplicators::kNodeSeason,
        catalogs_.node_layouts(config_.design_directory));
    auto& state = node_foliage_[node.guid];
    state.level = level;
    state.actors.clear();
    for (const auto actor : state.stand_ins) gatherable_actors().despawn(actor, clients_);
    state.stand_ins.clear();
    if (plant.components.empty()) return;
    ++node_foliage_generation_;
    size_t off_ground = 0;
    {
        aoc::world::FoliageCell cell;
        cell.foliage_name = aoc::world::NodeFoliageCatalog::ifa_name(node.guid, level);
        cell.foliage_name_number = 1;  // the FName number of retail's h19 (captured_node_ifa_winstead_f720.json)
        cell.x_cm = plant.x_cm; cell.y_cm = plant.y_cm; cell.z_cm = plant.z_cm;
        cell.half_extent_cm = plant.half_extent_cm;
        std::vector<aoc::world::NodeFoliageRegistry::Component> registered;
        for (const auto& comp : plant.components) {
            aoc::world::FoliageCellComponent identity;
            identity.uuid_name = "IntrepidGatherableFISMC";
            identity.uuid_number = comp.number;
            identity.dde_record_name = comp.dde_record_name;
            identity.dde_record_id = comp.dde_record_id;
            cell.components.push_back(identity);
            registered.push_back({identity, comp.positions});
        }
        // A new generation gets a new GUID: the old actor may still be open on a connection.
        const auto guid_key = "ifa:" + cell.foliage_name + "#1:g" + std::to_string(node_foliage_generation_);
        const auto block = allocate_player_block(guid_key);
        if (!block.is_valid()) {
            spdlog::error("[NodeFoliage] {}: NetGUID allocation failed", cell.foliage_name);
            return;
        }
        const auto actor = aoc::net::NpcEmitter::mint(block, /*component_count=*/0, /*has_appearance=*/false).actor;
        FoliageCellActor entry{cell, actor, {}};
        entry.component_state.resize(cell.components.size());
        entry.node = node.guid;
        entry.yaw_deg = plant.yaw_deg;
        entry.guid_key = guid_key;
        if (previous)
            for (size_t i = 0; i < entry.cell.components.size(); ++i)
                for (size_t j = 0; j < previous->cell.components.size(); ++j)
                    if (previous->cell.components[j].uuid_number == entry.cell.components[i].uuid_number &&
                        previous->cell.components[j].dde_record_id == entry.cell.components[i].dde_record_id) {
                        entry.component_state[i] = previous->component_state[j];
                        break;
                    }
        auto& placed = foliage_cell_actors_.emplace(actor.ObjectId, std::move(entry)).first->second;
        if (aoc::world::FoliageRegrowthIndex::any_timed(placed.component_state))
            track_foliage_regrowth(actor.ObjectId);
        // Retail's own definitions stand some settlement plants off their town's ground (#1465: the Flat_D daffodils
        // on River_C towns): our tuning holds them suppressed, so the client does not draw them
        // (config/gathering-tuning.json node_foliage_off_ground). Already suppressed by `previous`: left as it is.
        if (const auto& rule = gathering_tuning().node_foliage_off_ground; rule.enabled) {
            const auto off = aoc::world::off_ground(plant, rule.tolerance_cm,
                                                    [this](double x, double y) { return node_platforms().landscape(x, y); });
            // Each stands again as its species' actor on the town's ground, at its x and y
            // (world/gathering/gatherable_ground.h gatherable_replacement_def).
            for (const auto& o : off) {
                placed.component_state[o.component].suppress(o.instance);
                const auto& comp = plant.components[o.component];
                const auto& at = comp.positions[o.instance];
                const auto def = aoc::world::gatherable_replacement_def(
                    gathering_catalog(), comp.dde_record_id,
                    [this](uint64_t id) { return gatherable_actor_pid_catalog().find(id) != nullptr; });
                const auto floor = node_platforms().landscape(at[0], at[1]);
                if (def == 0 || !floor) continue;
                if (const auto stood = gatherable_actors().spawn(def, 0, at[0], at[1], *floor); stood.ok)
                    state.stand_ins.push_back(stood.actor);
            }
            off_ground = off.size();
        }
        foliage_cell_grid_stale();
        for (size_t i = 0; i < placed.cell.components.size(); ++i)
            foliage_component_index_[{placed.cell.foliage_name, placed.cell.foliage_name_number,
                                      placed.cell.components[i].uuid_name, placed.cell.components[i].uuid_number}] =
                FoliageComponentRef{&placed, &placed.component_state[i]};
        node_foliage_registry_.set(cell.foliage_name, 1, std::move(registered));
        state.actors.push_back(actor.ObjectId);
    }
    spdlog::info("[NodeFoliage] {} level {}: {} component(s), {} instance(s), {} off the ground and suppressed ({} "
                 "stood on it in their place), {} actor(s)", node.label(), static_cast<unsigned>(level), plant.components.size(),
                 std::accumulate(plant.components.begin(), plant.components.end(), size_t{0},
                                 [](size_t n, const auto& c) { return n + c.positions.size(); }),
                 off_ground, state.stand_ins.size(), state.actors.size());
}


// Called once, at the end of start()'s native block, after the nodes' levels
// are final (the minimum level is applied).
void GameServer::initialize_node_foliage() {
    if (!config_.native_mode || is_relay_mode()) return;
    node_foliage_catalog_ = aoc::world::NodeFoliageCatalog::load(config_.design_directory);
    if (node_foliage_catalog_.size() == 0) return;
    const auto levels = node_levels_.levels();
    const auto& cities = city_node_catalog();
    for (const auto guid : cities.settlements_on_map(aoc::net::NodeLayoutReplicators::kMap)) {
        const auto* record = cities.record(guid);
        if (!record) continue;
        const auto stored = levels.find(guid);
        open_node_foliage(*record, stored == levels.end() ? uint8_t{0} : stored->second);
    }
}


// NodeLevelRelay::level_changed: the actor's name carries the level, so a new
// level is a new actor. The node's old actors are retired -- the client renamed
// and destroyed its own -- through `retire_node_foliage_views`, and a new one
// minted under the new name (none when the node plants nothing at that level).
void GameServer::node_foliage_level_changed(int64_t node_guid, uint8_t level) {
    const auto it = node_foliage_.find(node_guid);
    if (it == node_foliage_.end() || it->second.level == level) return;
    const auto* record = city_node_catalog().record(node_guid);
    if (!record) return;
    const FoliageCellActor* previous = nullptr;
    for (const auto actor : it->second.actors) {
        const auto entry = foliage_cell_actors_.find(actor);
        if (entry == foliage_cell_actors_.end()) continue;
        previous = &entry->second;
        entry->second.retired = true;
        for (const auto& c : entry->second.cell.components)
            foliage_component_index_.erase(aoc::world::GatherableComponentRef{
                entry->second.cell.foliage_name, entry->second.cell.foliage_name_number, c.uuid_name, c.uuid_number});
        node_foliage_registry_.erase(entry->second.cell.foliage_name, entry->second.cell.foliage_name_number);
        node_foliage_retiring_[actor] = node_guid;
    }
    open_node_foliage(*record, level, previous);
}


// Whether `cs` still holds a retired actor of `node` -- a view not yet
// destroyed, or a Destroyed close the client has not acknowledged (its channel
// index still closing in the pool). The new actor, which may carry the same name
// (level 3 -> 2 -> 3), does not open before the old one is gone from the
// client for good.
bool GameServer::node_foliage_awaiting_destroy(const ClientState& cs, int64_t node) const {
    for (const auto& [actor, retiring_node] : node_foliage_retiring_)
        if (retiring_node == node && (cs.foliage_views.count(actor) || cs.population_channels.is_closing(actor)))
            return true;
    return false;
}


// Pass 0 of tick_foliage_cells for one connection: takes each retired actor
// it still has to a Destroyed close. A Destroyed close is never sent to a
// dormant channel in retail (docs/gathering-wire.md "Destroying a dormant
// actor": a dormant actor is reopened -- bOpen, same GUID, no exports,
// SerializeNewActor -- and destroyed while awake), so a view whose channel
// stands closed is woken with exactly that reopen first; under a reopen mode
// that leaves the channel open the close goes out directly
// (`node_foliage_retire_step`). The channel index then goes into the pool's
// quarantine (`release_channel`) and comes back once the close is acknowledged.
void GameServer::retire_node_foliage_views(ClientState& cs, const std::string& client_key) {
    const bool closes = foliage_closes_after_open(foliage_reopen_mode());
    for (const auto& [actor, node] : node_foliage_retiring_) {
        (void)node;
        const auto view_it = cs.foliage_views.find(actor);
        auto step = aoc::world::node_foliage_retire_step(
            view_it != cs.foliage_views.end(), view_it != cs.foliage_views.end() && view_it->second.dormant,
            view_it != cs.foliage_views.end() && view_it->second.delivery.opened, closes);
        if (step == aoc::world::NodeFoliageRetire::None) continue;
        auto& view = view_it->second;
        const auto entry = foliage_cell_actors_.find(actor);
        const auto channel = channel_for(cs, actor, 0);
        if (entry == foliage_cell_actors_.end() || !channel) {
            cs.foliage_views.erase(view_it);
            cs.active_foliage_views.deactivate(actor);
            continue;
        }
        if (step == aoc::world::NodeFoliageRetire::Wake) {
            const auto ch_sequence = aoc::net::NpcEmitter::first_open_sequence(reliable_sequence_sent(cs, channel));
            view.delivery = {};
            view.delivery.fragments = build_foliage_cell_payload(entry->second, view.client_keys, channel, ch_sequence,
                                                                 /*with_exports=*/false, /*fresh=*/false);
            view.dormant = false;
            cs.active_foliage_views.activate(actor);
            step = aoc::world::NodeFoliageRetire::Deliver;
        }
        if (step == aoc::world::NodeFoliageRetire::Deliver) {
            deliver_population_view(cs, client_key, view.delivery, channel);
            continue;  // the Destroyed close follows on a later tick, once the open is through
        }
        // Remembered, so a lost close is sent again; the index is quarantined until it is acknowledged.
        if (send_channel_close(cs, cs.addr, client_key, channel, aoc::net::NpcEmitter::kCloseReasonDestroyed,
                               /*paused=*/false, /*remember=*/true)) {
            release_channel(cs, actor);
            cs.foliage_views.erase(view_it);
            cs.active_foliage_views.deactivate(actor);
        }
    }
}


// End of a tick: a retired actor no connection holds a view of, or waits on a
// close for, any more is forgotten, and its NetGUID block given back.
void GameServer::reap_retired_node_foliage() {
    for (auto it = node_foliage_retiring_.begin(); it != node_foliage_retiring_.end();) {
        const auto actor = it->first;
        const bool held = std::any_of(clients_.begin(), clients_.end(), [actor](const auto& kv) {
            return kv.second.foliage_views.count(actor) != 0 || kv.second.population_channels.is_closing(actor);
        });
        if (held) { ++it; continue; }
        if (const auto entry = foliage_cell_actors_.find(actor); entry != foliage_cell_actors_.end()) {
            foliage_regrowth_index_.untrack(actor);
            native_pc_allocator_.release_player_block(entry->second.guid_key);
            foliage_cell_actors_.erase(entry);
            foliage_cell_grid_stale();
        }
        it = node_foliage_retiring_.erase(it);
    }
}
