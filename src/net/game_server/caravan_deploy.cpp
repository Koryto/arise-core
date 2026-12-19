// Out-of-line GameServer members split from caravan_deploy.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/caravans/data/node_deploy_radii.h"

// Included inside GameServer (game_server.h), after caravan_master.inl.
//
// Using the deploy item, placing it, and 118 s later the wagon (docs/caravans.md, M7.4 slice 4 "as built"): what the server alone can answer for CaravanDeploy
// (src/features/caravans/net/caravan_deploy.h, reached through CaravanDeployRelay in game_server.h) -- the pawn's 151 that cancels the preview, the node's deploy radius, the transaction
// that takes the item out of the backpack and writes the placement into the vehicle's row, the item's 236, and the restart's restore of the vehicles that stand in the world. The item's
// use is note_item_use's hook (consumables.inl), the 735 is handle_deployable_placement's second branch (caravans.inl) and the combat loop's call is tick_caravans (caravans.inl). The
// decisions are the component's; this file is the node, the character, the database and the connection.
//
// Runtime access holds client_mu_: the hooks run inside the RPC dispatch and the tick inside the combat loop.

/// The pawn's 151 ServerCancelDeployFromItem: the client's cancel of a placement preview (the EItemActivationAction it names is read for the log). Never captured -- the boats lane's
/// inferred rule, docs/caravans-master.md A.7 -- so it is answered as a cancel: the 136's Success, and the connection's preview forgotten -- but only when its parameter reads and needs every bit of the
/// block's payload (`end` is the absolute bit the payload ends at): zero bits, a short value and stray bits are logged and keep the preview (CaravanDeploy::cancel_from_wire, the reviewer review CR4a of the
/// caravans, finding 6). With no preview up it is ignored, with a line.
void GameServer::handle_deploy_cancel(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos) {
    caravan_deploy_.cancel_from_wire(cs, client_key, data, end, pos);
}


/// Where a node's deploy radius is measured from and how far it reaches, as the node table the client was sent says: the node's own placement in the design data
/// (CityNodeRecord::location) and `VehicleDeployRadii` at the level the node is at now -- 40000 cm from level 3 (slice 0, caravans.inl `caravan_deploy_radii`), 0 below it and for a node whose
/// level is not loaded (the client's table says 0 for it too) -- and a harbour's own radius, whatever its level: the boats' (boats.inl `boat_node_deploy_radii`, 20000 cm at
/// the ten harbours while config/boats.json turns it on), which the same table carries (caravans.inl `node_table_deploy_radii`) and where a Caravan Master stands too. Read
/// without the table's log lines. Nothing for a node the catalog does not hold.
std::optional<aoc::net::ICaravanDeploySink::NodeReach> GameServer::caravan_deploy_reach(uint64_t node) {
    const auto key = static_cast<int64_t>(node);
    const auto* record = city_node_catalog().record(key);
    if (!record) return std::nullopt;
    auto radii = aoc::net::caravan_node_deploy_radii();
    for (const auto& [harbour, reach] : aoc::world::boats::node_deploy_radii(boat_catalog(), boat_settings()).nodes) radii.nodes[harbour] = reach;
    const double radius = radii.radius(key, node_levels_.level_if_loaded(key));
    return aoc::net::ICaravanDeploySink::NodeReach{record->location, radius};
}


/// The deploy item out of the backpack and the vehicle's row from "waits for the item" to "placed there, due then", in ONE transaction (CharacterPersistence::place_vehicle: the removal is
/// the inventory's own write through EquipmentService::remove_item and the row is StabledVehicleStore::place, a compare-and-set on the item and an unplaced vehicle, so that a placement
/// that lost a race rolls the removal back). After the commit the character's list holds the vehicle placed -- inside `place_vehicle` -- and the carried items follow the removal, the
/// way every inventory change of an online character does (CharacterEquipmentSync); that follow-up is guarded on its own and never undoes the write. `before` and `after` are what the 236 describes.
aoc::net::ICaravanDeploySink::Placed GameServer::caravan_deploy_place(const std::string& key, const std::string& vehicle_guid, const std::string& item_id, const aoc::net::DeployedAt& at) {
    aoc::net::ICaravanDeploySink::Placed out;
    const auto state = character_states_.snapshot(key);
    if (!state) return out;
    const std::string& id = state->identity.id;
    aoc::items::InventorySnapshot after;
    bool removed = false;   // the removal ran to its end: its snapshot is `after`
    try {
        auto before = inventory_repository().load(id);
        if (!before) {
            spdlog::warn("[Caravan] {} has no stored inventory to take the deploy item from; not placed", key);
            return out;
        }
        if (!stored_.place_vehicle(postgres_inventory(), id, vehicle_guid, item_id, at, [&] {
                postgres_inventory().with_reason({aoc::storage::pg::ItemReason::VehicleDeploy}, [&] {
                    after = equipment_service().remove_item(id, state->identity.class_name, kBackpackStorage.capacity, item_id);
                });
                removed = true;
            }))
            return out;
        out.done = true;
        // A placement whose answer was lost and that the database says committed (`place_vehicle` read it again): the removal never returned its snapshot, so what the backpack holds now is read from the stored inventory.
        if (!removed) after = caravan_inventory_after_heal(id, *before);
        out.before = std::move(*before);
        out.after = after;
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] The placement of vehicle {} for {} failed: {}", vehicle_guid, key, error.what());
        return aoc::net::ICaravanDeploySink::Placed();
    }
    try {
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, after);
    } catch (const std::exception& error) {
        spdlog::error("[Caravan] The equipment sync after the deploy item left the backpack of {} failed: {}", key, error.what());
        if (auto* cs = clients_.find(key)) cs->equipment_restore_sent = false;
    }
    return out;
}


/// The 236 Remove of the deploy item, with the player's own character as the instigator and no toast (retail's pkt187 carries none): the send every inventory change makes
/// (`send_storage_change`). When it cannot be described or sent the containers go out again on the next heartbeat.
bool GameServer::caravan_deploy_item_removed(const std::string& key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) {
    auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    if (!cs || !state) return false;
    if (send_storage_change(*cs, cs->addr, key, before, after, state->identity.id, "Caravan")) return true;
    cs->equipment_restore_sent = false;
    return false;
}


bool GameServer::caravan_deploy_has_beacon_item(const std::string& key, const std::string& item_id) {
    if (item_id.empty() || trade_service_.offered(key, item_id)) return false;
    const auto state = character_states_.snapshot(key);
    if (!state) return false;
    try {
        const auto held = inventory_repository().load(state->identity.id);
        if (!held) return false;
        return std::any_of(held->backpack.begin(), held->backpack.end(), [&](const auto& entry) {
            return same_item_guid(entry.second.id, item_id) && entry.second.variant.item_id == aoc::net::CaravanDeploy::kEmptyItem && entry.second.quantity >= 1;
        });
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] Could not check Caravan Request Beacon {} for {}: {}", item_id, key, error.what());
        return false;
    }
}


aoc::net::ICaravanDeploySink::Placed GameServer::caravan_deploy_summon_place(const std::string& key, const std::string& vehicle_guid, const std::string& item_id, const aoc::net::DeployedAt& at) {
    aoc::net::ICaravanDeploySink::Placed out;
    if (item_id.empty() || trade_service_.offered(key, item_id)) return out;
    const auto state = character_states_.snapshot(key);
    if (!state) return out;
    const std::string& id = state->identity.id;
    aoc::items::InventorySnapshot after;
    bool removed = false;
    try {
        auto before = inventory_repository().load(id);
        if (!before) {
            spdlog::warn("[Caravan] {} has no stored inventory to take the Caravan Request Beacon from; not summoned", key);
            return out;
        }
        std::string stored_item_id;
        for (const auto& [slot, item] : before->backpack) {
            if (same_item_guid(item.id, item_id) && item.variant.item_id == aoc::net::CaravanDeploy::kEmptyItem && item.quantity >= 1) {
                stored_item_id = item.id;
                break;
            }
        }
        if (stored_item_id.empty()) {
            spdlog::warn("[Caravan] {} does not carry Caravan Request Beacon {} in its backpack; not summoned", key, item_id);
            return out;
        }
        if (!stored_.summon_empty_vehicle(postgres_inventory(), id, vehicle_guid, at, [&] {
                postgres_inventory().with_reason({aoc::storage::pg::ItemReason::VehicleDeploy}, [&] {
                    after = equipment_service().remove_item(id, state->identity.class_name, kBackpackStorage.capacity, stored_item_id);
                });
                removed = true;
            }))
            return out;
        out.done = true;
        if (!removed) after = caravan_inventory_after_heal(id, *before);
        out.before = std::move(*before);
        out.after = after;
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] The beacon summon of vehicle {} for {} failed: {}", vehicle_guid, key, error.what());
        return aoc::net::ICaravanDeploySink::Placed();
    }
    try {
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, after);
    } catch (const std::exception& error) {
        spdlog::error("[Caravan] The equipment sync after the Caravan Request Beacon left the backpack of {} failed: {}", key, error.what());
        if (auto* cs = clients_.find(key)) cs->equipment_restore_sent = false;
    }
    return out;
}


/// A restart: the vehicles that stand in the world come back where they were (docs/caravans-master.md C.8: nothing reverts by itself, and the timer runs whether or not the owner is
/// connected). An Active wagon stands again at its parked place and in its parked mode (CaravanService::restore); a placed deployable stands again where it was put and its wagon is born
/// when it is due (CaravanDeploy::restore) -- at once, when the server was down past the time. Called once, at start(), before any client can connect: there is no view of any of them to open
/// onto yet, and the ticks' own pass shows each to the connections that come into range. A GM's `!caravan` wagon is one of them (every wagon is a row since slice 5 part 1). The crates in a
/// restored wagon's store are rows of its vehicle (slice 5 part 2: `load_world` reads them): it stands with the crates that were put in it. The read of those rows and the two restores are
/// CaravanRestore's (features/caravans/net/caravan_restore.h): a read that fails is NOT forgotten -- the restore stays pending and the combat loop's tick (`tick_caravans`) tries it again every 5 s until a read
/// has answered once, each failure logged at error level (the reviewer review CR4a of the caravans, finding 5: the server used to go on without one caravan until the next restart).
void GameServer::restore_caravans() {
    // Same gate the other restores use: a native-world default must not change replay/relay startup.
    if (!config_.native_mode || is_relay_mode()) return;
    caravan_restore_.begin();
}
