// Included inside GameServer (game_server.h), after caravan_master.inl.
//
// Pack Crates (docs/caravans.md M7.4 slice 5 part 2; features/caravans/net/crate_packing.h): what the server alone can answer for CratePacking, which CratePackingRelay (game_server.h) forwards here --
// the character a connection plays, which stabled vehicle a container is and the node of the Caravan window (the Caravan Master's), the warehouse's crate tab (the warehouse service's component and the
// database's rows), and the transaction that moves the crate (the persistence's). The 808 that reaches it is `handle_storage_event`'s (game_server_inventory.inl), which asks this component BEFORE the
// warehouse's own: the warehouse's path refused a request naming a stabled vehicle's container as "not a container of the character's", as the live round of 2026-10-03 showed. The decisions are the
// component's; this file is the character, the database and the sends. Runtime access holds client_mu_: the entry runs inside the RPC dispatch. A crate dragged between a stabled caravan's box and the
// character's BACK needs nothing here: its questions and its one transaction are the wagon's own functions in caravans.inl (`caravan_equipment_container`, `caravan_crate_on_back`, `caravan_move_crate`,
// `caravan_announce_back_change`), which CratePackingRelay (game_server.h) forwards to as the wagon's relay does.

/// What the connection's warehouse component `component` is (WarehouseService::component): nothing when the warehouse service was never built -- no window of it was ever opened -- or the component is not
/// one of the open window's.
std::optional<aoc::net::ICratePackingSink::Tab> crate_packing_warehouse_tab(const std::string& key, uint64_t component) {
    if (!warehouse_service_) return std::nullopt;
    const auto view = warehouse_service_->component(key, component);
    if (!view) return std::nullopt;
    return aoc::net::ICratePackingSink::Tab{static_cast<uint64_t>(view->node), view->record, view->crate_tab, view->capacity};
}

/// The items the character keeps in the tab `record` at `node`, READ FROM THE DATABASE now. Nothing when the read failed: `warehouse_holding` (warehouse.inl) answers a failed read with an empty holding, which
/// for a tab that holds crates is a tab that would be rewritten without them -- a move decided on it would lose every crate it did not name.
std::optional<std::map<uint32_t, aoc::items::ItemInstance>> crate_packing_warehouse_slots(const std::string& key, uint64_t node, uint64_t record) {
    const auto id = warehouse_character_id(key);
    if (id.empty()) return std::nullopt;
    try {
        const auto holding = warehouse_store().load(id, node);
        const auto found = holding.containers.find(record);
        return found == holding.containers.end() ? std::map<uint32_t, aoc::items::ItemInstance>{} : found->second;
    } catch (const std::exception& ex) {
        spdlog::warn("[CaravanMaster] The crate tab {:#x} of {} at node {:#x} could not be read: {}", record, key, node, ex.what());
        return std::nullopt;
    }
}

/// The crate between the crate tab and the vehicle's store, in ONE transaction (CharacterPersistence::store_vehicle_crates_with_rows): the warehouse's container `record` of `node` is replaced by `tab_after`
/// (WarehouseStore::replace_container, which reads the container's rows again inside the transaction and refuses when they are not `tab_before`, the tab the move was decided on: another server process can have changed it
/// since -- the reviewer review CR4b, finding E) and the vehicle's crate rows by `next` (StabledVehicleStore::write_crates), in the same commit -- the crate is in the warehouse's rows or the vehicle's at COMMIT, never in both
/// (the registry refuses it, 23505) and never in neither. THE CHARACTER IS THE ONE THE CONNECTION PLAYS: both writes name its id, and the vehicle is found by that id and its guid. `vehicles()` holds `next` only after the
/// commit; a transaction whose outcome is unknown is read again, once, in the persistence, and `done` is what the database then says.
aoc::net::ICratePackingSink::Packed crate_packing_pack(const std::string& key, const std::string& vehicle_guid, const aoc::net::CrateStore& next, uint64_t node, uint64_t record,
                                                       const std::map<uint32_t, aoc::items::ItemInstance>& tab_before, const std::map<uint32_t, aoc::items::ItemInstance>& tab_after) {
    aoc::net::ICratePackingSink::Packed out;
    if (relic_world_spawns_.rules().enabled && node_relics_) {
        for (const auto& [slot, item] : tab_after) {
            const auto was = tab_before.find(slot);
            if ((was == tab_before.end() || was->second.id != item.id) &&
                node_relics_->catalog().by_item_id(item.variant.item_id) != nullptr) {
                if (auto* cs = clients_.find(key))
                    send_trade_callout(*cs, key, "A relic can only be carried by a caravan.");
                out.why = "a relic cannot be stored in a warehouse";
                return out;
            }
        }
    }
    const auto state = character_states_.snapshot(key);
    if (!state) {
        out.why = "the character is not in the world";
        return out;
    }
    const std::string& id = state->identity.id;
    const auto stored = stored_.store_vehicle_crates_with_rows(id, vehicle_guid, next, [&](aoc::storage::pg::Session& session) {
        aoc::storage::pg::WarehouseStore::replace_container(session, id, node, record, tab_before, tab_after);
    });
    // The store memory holds is the persistence's: `next` after a commit, as it was after a refusal, what the database said after an unknown outcome.
    if (const auto* held = stored_.vehicle_crates(id, vehicle_guid)) out.store = *held;
    static_cast<aoc::net::CommitOutcome&>(out) = stored;   // an outcome that could not be read: the vehicle's rows and the tab may be `next` and `tab_after` already, and nothing says so (the reviewer review CR4b)
    return out;
}

/// The warehouse's session takes `slots` as the container `record` of `node`: the copy it answers the client's 158 and 177 from and decides its own moves on.
void crate_packing_warehouse_adopt(const std::string& key, uint64_t node, uint64_t record, const std::map<uint32_t, aoc::items::ItemInstance>& slots) {
    if (warehouse_service_) warehouse_service_->adopt(key, static_cast<int64_t>(node), record, slots);
}

/// The connection's warehouse session is forgotten (WarehouseService::forget), after a transaction whose outcome could not be read (the reviewer review CR4b, finding C): the clerk's next deposit or withdrawal is refused -- "the window is
/// not open" -- until the window is opened again, which reads the database. The warehouse service is built on first use: none, none to forget.
void crate_packing_warehouse_forget(const std::string& key) {
    if (warehouse_service_) warehouse_service_->forget(key);
}
