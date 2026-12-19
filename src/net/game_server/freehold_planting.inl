// Included inside GameServer (game_server.h), after warehouse.inl.
//
// Rooting Balls and the plants they grow (docs/freeholds.md, "Planting"): what the server alone can answer for FreeholdPlanting (src/features/freeholds/net/freehold_planting.h, reached through
// FreeholdPlantRelay in game_server.h) -- the transaction that takes one ball out of the backpack and writes the plant's row, the ball's 236, the restart's restore of the plants that stand in
// the world, the row's half of `!freehold grow`, and the save that takes a harvested plant's row out with the loot. The item's use is note_item_use's hook (consumables.inl), the
// 735 is handle_deployable_placement's first branch (caravans.inl), the pawn's 151 and the connection's forget are dispatch_client_rpcs' and forget_connection_locked's, the restore is start()'s
// and the combat loop's call is tick_gatherable_actors' (all game_server.cpp). The decisions are the component's; this file is the character, the database and the connection: it classifies the
// end of a planting (Refused, Failed, Unknown) and FreeholdPlanting says what an Unknown was, and it runs the save of a harvest while FreeholdPlanting::harvest_grant and harvest_done say which
// harvest takes the plant's row.
//
// Runtime access holds client_mu_: the hooks run inside the RPC dispatch and the tick inside the combat loop.

/// One Rooting Ball out of the stack `item_instance_id` and the plant's row `row`, in ONE transaction: the inventory's own save (EquipmentService::take_stacks) takes the ball and, as its
/// companion (PostgresInventoryRepository::with_companion), FreeholdPlantStore::insert_checked locks the estate's owner row, judges the spot once more of the rows and inserts -- so the ball is gone
/// if and only if the plant stands, and a refusal of the locked re-check or any throw rolls the ball's removal back with it. After the commit the character's list follows the removal, the way
/// every inventory change of an online character does (CharacterEquipmentSync); that follow-up is guarded on its own and never undoes the write. `before` and `after` are what the 236 describes.
///
/// How it ends, said to the component (IFreeholdPlantingSink::Planted); the relay classifies, the component decides:
///   Refused -- FreeholdPlantRefused, caught FIRST: it is a DatabaseError with no SQLSTATE, which CharacterPersistence::nothing_committed (character_persistence.cpp:31) would call a connection that
///              died. The transaction rolled back whole; the ball is where it was.
///   Failed  -- nothing_committed says so (a stale inventory, the database's refusal, an id taken, a std::invalid_argument -- a row that is no plant, a ball that is not in its slot any more),
///              or the ball could not be found or the inventory not read before any transaction began. Nothing changed.
///   Done    -- committed.
///   Unknown -- an outcome that could not be told (the connection died around the COMMIT: the exception does not say whether it landed). The inventory's cache is read again (resync) and `after`
///              is the inventory as read back (the removal's own snapshot when it returned); the equipment sync follows it, whichever way the transaction went -- the bags are what the database
///              holds now. The plant's row is NOT asked for here: FreeholdPlanting does, by the id it made for the plant (`exists`) -- a row that stands is a planting that happened, the ball is
///              out of the stack in the same transaction; one that does not is a planting that did not; a database that cannot be read again is a refusal with the Failed status and
///              an error line there, but not the Failed end's "nothing changed": the ball may be gone, and the plant, if it stands, comes back at the next start (restore_freehold_plants).
aoc::freeholds::IFreeholdPlantingSink::Planted freehold_plant(const std::string& client_key, const std::string& item_instance_id, const aoc::storage::FreeholdPlant& row,
                                                              const std::string& planter_id) {
    using Planted = aoc::freeholds::IFreeholdPlantingSink::Planted;
    Planted out;   // Failed, until the transaction is known to have committed
    const auto state = character_states_.snapshot(client_key);
    if (!state) return out;
    const std::string& id = state->identity.id;
    if (id != planter_id) {
        spdlog::warn("[Planting] The planter {} is not the character {} plays; not planted", planter_id, client_key);
        return out;
    }
    std::optional<aoc::items::InventorySnapshot> before;
    try {
        before = inventory_repository().load(id);
    } catch (const std::exception& error) {
        spdlog::warn("[Planting] The inventory of {} could not be read to take the Rooting Ball from: {}; not planted", client_key, error.what());
        return out;
    }
    if (!before) {
        spdlog::warn("[Planting] {} has no stored inventory to take the Rooting Ball from; not planted", client_key);
        return out;
    }
    // The ball's stack, by the instance id the use named: the backpack, else a worn resource bag (handle_item_used hands over an item of either).
    std::vector<aoc::items::InventorySession::StackTake> takes;
    for (const auto& [slot, stack] : before->backpack)
        if (stack.id == item_instance_id) takes.push_back({aoc::items::Container::backpack(), slot, 1u, stack.id});
    if (takes.empty())
        for (const auto bag : aoc::items::kResourceBagSlots)
            for (const auto& [slot, stack] : before->resource_bag(bag))
                if (stack.id == item_instance_id) takes.push_back({aoc::items::Container::resource_bag(bag), slot, 1u, stack.id});
    if (takes.size() != 1) {
        spdlog::warn("[Planting] The Rooting Ball {} is not in the bags of {} (moved or used up since the use); not planted", item_instance_id, client_key);
        return out;
    }
    aoc::items::InventorySnapshot after;
    bool taken = false;            // the removal ran to its end: its snapshot is `after`
    std::string companion_error;   // take_stacks answers a std::invalid_argument with "nothing" and drops its text: the companion's own is kept here
    Planted::Result ended = Planted::Result::Done;   // Unknown below, when the transaction's end cannot be told
    try {
        postgres_inventory().with_companion(
            [&](aoc::storage::pg::Session& session) {
                try {
                    freehold_plant_store_.insert_checked(session, row, planter_id);
                } catch (const std::invalid_argument& error) {
                    companion_error = error.what();
                    throw;
                }
            },
            [&] {
                const auto removed = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::FreeholdPlant}, [&] {
                    return equipment_service().take_stacks(id, state->identity.class_name, kBackpackStorage.capacity, takes);
                });
                if (!removed)
                    throw std::invalid_argument(companion_error.empty() ? std::string("the Rooting Ball is not in its slot any more") : companion_error);
                after = *removed;
                taken = true;
            });
    } catch (const aoc::storage::pg::FreeholdPlantRefused& refused) {
        out.result = Planted::Result::Refused;
        out.refusal = refused.refusal();
        return out;
    } catch (const std::exception& error) {
        if (aoc::net::CharacterPersistence::nothing_committed(error)) {
            spdlog::warn("[Planting] The planting of {} for {} was not stored: {}", row.id, client_key, error.what());
            return out;
        }
        // THE OUTCOME IS UNKNOWN: the inventory's cache is read again, here and once (resync: memory is the database's before anything else reads it). Whether the plant stands is the component's
        // to tell, by its row (FreeholdPlanting::plant_at); the bags are read back either way.
        spdlog::warn("[Planting] The planting of {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", row.id, client_key,
                     error.what());
        postgres_inventory().resync(id);
        // The removal never returned its snapshot, so what the bags hold now is read from the stored inventory: the ball is out of the stack if the planting landed, and in it if it did not.
        if (!taken) after = caravan_inventory_after_heal(id, *before);
        ended = Planted::Result::Unknown;
    }
    out.result = ended;   // Done, or Unknown
    out.before = std::move(*before);
    out.after = std::move(after);
    try {
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, out.after);
    } catch (const std::exception& error) {
        spdlog::error("[Planting] The equipment sync after the Rooting Ball left the bags of {} failed: {}", client_key, error.what());
        if (auto* cs = clients_.find(client_key)) cs->equipment_restore_sent = false;
    }
    return out;
}

/// The 236 Remove of the Rooting Ball, with the player's own character as the instigator and no toast: the send every inventory change makes (`send_storage_change`). When it cannot be described or
/// sent the containers go out again on the next heartbeat.
bool freehold_plant_item_removed(const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) {
    auto* cs = clients_.find(client_key);
    const auto state = character_states_.snapshot(client_key);
    if (!cs || !state) return false;
    if (send_storage_change(*cs, cs->addr, client_key, before, after, state->identity.id, "Freehold")) return true;
    cs->equipment_restore_sent = false;
    return false;
}

/// A restart: the plants in the ground come back at the stage their age has come to, with the rarity they were planted with, whoever is connected (FreeholdPlanting::restore: the fix of retail's lost
/// rarity, docs/freeholds.md "Planting"). Called once, at start(), after `initialize_gatherable_actors` -- the nodes are GatherableActors' -- and before any client can connect: the tick's own pass
/// shows each plant to the connections that come into range. A plant whose estate's owner cannot be read yet waits without a node and the tick stands it. The component logs how many came back.
/// The same gate the other restores use: a native-world default must not change replay/relay startup. A read of the rows that fails is logged at error level and the plants wait for the next start.
void restore_freehold_plants() {
    if (!config_.native_mode || is_relay_mode()) return;
    try {
        freehold_planting_.restore(freehold_plant_store_.load_all(), synchronized_seconds());
    } catch (const std::exception& error) {
        spdlog::error("[Planting] The plants in the ground could not be read at start: {}; none of them stands until the next start", error.what());
    }
}

/// `!freehold grow <seconds>` (docs/freeholds.md, Decision 9): every plant on the estate made `seconds` older -- the rows' planted_at first, in one statement (a restart then shows the stage the plant
/// has come to and does not undo it), then the plants in memory (FreeholdPlanting::age), whose next tick shows it. Says how many ROWS moved; nothing when the store failed (a line in the log says why;
/// the plants in memory are left as they were, so the two never disagree). A count in memory that differs from the rows' is logged: a plant left out at the restart is in the rows alone.
std::optional<std::size_t> freehold_age_plants(int64_t estate, double seconds) {
    std::size_t moved = 0;
    try {
        moved = freehold_plant_store_.age(estate, seconds);
    } catch (const std::exception& error) {
        spdlog::warn("[Planting] The plants of the estate {} could not be made {} s older: {}", estate, seconds, error.what());
        return std::nullopt;
    }
    const std::size_t aged = freehold_planting_.age(estate, seconds);
    if (aged != moved)
        spdlog::warn("[Planting] The estate {}: {} plant rows were made {} s older and {} plants in memory; the rows are the truth a restart shows", estate, moved, seconds, aged);
    return moved;
}

/// The inventory save of FreeholdPlanting::harvest_grant (IFreeholdPlantingSink::grant_removing): `grant` -- a save of the harvest's loot -- with, as that save's companion
/// (PostgresInventoryRepository::with_companion), the delete of the plant's row `plant_id` in the save's transaction (FreeholdPlantStore::remove_in), so the loot is stored if and only if
/// the row is gone. `removed` is called once the delete ran. Throws what `grant` throws, the save's error, and -- when `grant` saved nothing, so the companion never ran -- with_companion's
/// DatabaseError "saved nothing", which the component takes for a harvest that paid nothing.
void freehold_grant_removing(const std::string& plant_id, const std::function<void()>& grant, const std::function<void()>& removed) {
    postgres_inventory().with_companion(
        [&](aoc::storage::pg::Session& session) {
            aoc::storage::pg::FreeholdPlantStore::remove_in(session, plant_id);
            removed();
        },
        grant);
}

/// The grant of a harvest with the plant's row taken out in the same transaction as the loot's first save: the rule -- which harvest, and which save carries the delete -- is
/// FreeholdPlanting::harvest_grant's, and `freehold_grant_removing` is the save. `grant` is one `EquipmentService::grant_up_to` of the harvest (game_server_gathering.inl
/// `grant_gathering_reward`) and `plant_id` the plant row's id or empty; this hands the grant's result back.
aoc::items::EquipmentService::PartialGrant freehold_harvest_grant(std::string& plant_id, const std::function<aoc::items::EquipmentService::PartialGrant()>& grant) {
    std::optional<aoc::items::EquipmentService::PartialGrant> granted;   // set by `grant`, which harvest_grant runs before it returns
    freehold_planting_.harvest_grant(plant_id, [&] { granted = grant(); });
    return std::move(granted).value();
}

/// The rest of the harvest's crash window: FreeholdPlanting::harvest_done takes the plant's row out on its own when no grant did, BEFORE a ground pile is written. `plant_id` as
/// `freehold_harvest_grant` left it.
void freehold_harvest_row_gone(std::string& plant_id) { freehold_planting_.harvest_done(plant_id); }
