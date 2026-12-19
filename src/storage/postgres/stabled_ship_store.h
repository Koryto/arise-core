#pragma once
// A character's ships (docs/boats.md 4.1; migration 57, item.stabled_ships): one row per ship,
// StabledShipStore -- not feature/caravans' StabledVehicleStore (features/caravans/storage/,
// migration 49's player.stabled_vehicles), which shares the namespace;
// its parts and its fish tanks' crates as jsonb in inventory_items' own field
// names (world/boats/stabled_vehicles.h writes and reads them). Read the
// first time a session needs them (boats.inl, `stabled_ships`), written
// whenever a ship is bought, launched, put on the water, docked or reset.
//
// A ship change that goes with an inventory or a coin change (a purchase, a launch, a part installed, a crate put in
// a tank or taken out) is written with the static `save(Session&, ship)` as the COMPANION of that change's save
// (PostgresInventoryRepository::with_companion, CharacterPersistence::store_with_money's `also`): one transaction, so
// the row stands or falls with the goods and the coin. The instance `save` is one statement of its own, for a change
// that has no inventory side (a ship put on the water, docked or reset).
//
// vehicle_guid is the ship's FGuid as 32 hex digits:
// FStabledVehicleClientData.StabledVehicleGuid, and the ship's own
// CharacterGuid once it sails. Times are the synchronized clock's seconds
// (world/game_clock.h).
#include "storage/postgres/connection.h"
#include "world/boats/stabled_vehicles.h"

#include <functional>
#include <string>
#include <vector>

namespace aoc::storage::pg {

class StabledShipStore {
public:
    explicit StabledShipStore(Database& database) : database_(database) {}

    /// Every ship of the character, in the order they were bought.
    std::vector<aoc::world::boats::StabledVehicle> load(const std::string& character_id);

    /// The ship as it is now: its row made or replaced, in one statement of its own -- or, with `also`, in one transaction with
    /// what `also` writes (a sunk ship's crates laid on the ground, docs/boats.md 4.15): both commit, or neither does.
    void save(const aoc::world::boats::StabledVehicle& ship, const std::function<void(Session&)>& also = {});

    /// The same statement in the CALLER'S open transaction: the companion of an inventory save, so the row commits
    /// with the goods and the coin it goes with, or none of them is stored.
    static void save(Session& session, const aoc::world::boats::StabledVehicle& ship);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
