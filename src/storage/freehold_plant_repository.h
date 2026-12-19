#pragma once
// The plants a freehold's owner has planted with Rooting Balls, kept across a logout, a relog and a restart: the boundary the planting
// component (features/freeholds/net/freehold_planting.h) reads and deletes through, and features/freeholds/storage/freehold_plant_store.h
// implements (docs/code-conventions.md: persistence goes through an interface in src/storage). A row is node.freehold_plants (migration 101).
//
// A row keeps what the plant IS and WHEN it was planted, and nothing that changes: its growth state is a function of the time since planting
// (features/freeholds/data/plant_growth.h), and the rarity it was planted with is a column, so nothing the owner does -- a logout, a relog, a
// restart -- loses either. Retail lost the rarity of a plant whose owner logged out while it grew (docs/freeholds.md, "Planting", "Rarity").
//
// The write that puts a plant in the ground is not here: it is the companion of the inventory save that takes the Rooting Ball out of the
// backpack (PostgresInventoryRepository::with_companion), so it needs the open transaction's Session, which an interface that hides Postgres
// cannot hand over. It is FreeholdPlantStore::insert_checked, and it is the only insert.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::storage {

/// One plant in the ground.
struct FreeholdPlant {
    /// The server makes it before the insert, so that a transaction whose outcome is unknown can be answered by reading the row by its
    /// id: 32 lowercase hex digits, the spelling every id of the server's has. The store stores it as a uuid and reads it back in the
    /// same 32 digits.
    std::string id;
    int64_t estate = 0;           // the estate it stands on: FreeholdOwnership::estate, the FFreeholdEstateRecord's id; the plant goes with its owner
    uint64_t record = 0;          // the Deployable record it was planted from: FreeholdPlantable::record_id of the plant catalog, what the 735 names
    double x = 0, y = 0, z = 0;   // where it stands, centimetres in the world
    double yaw = 0;               // degrees, the turn the 136 spawns it at (DeployableCodec::yaw_quat takes degrees)
    /// The Rooting Ball's rarity tier, 0 Common to 6 Artifact (EItemRarity): the one scale of ItemDefinitionCatalog::rarity, of a gathering
    /// node's `gatherable_rarity` and of the floors of config/gathering-tuning.json. The database refuses a tier above 6.
    uint8_t rarity = 0;
    /// When it was planted, in seconds of the synchronized clock (aoc::world::GameClock::seconds), the clock PlantGrowth is asked in. The
    /// database keeps it as a timestamptz, so it comes back to the microsecond.
    double planted_at = 0;

    bool operator==(const FreeholdPlant&) const = default;
};

class IFreeholdPlantRepository {
public:
    virtual ~IFreeholdPlantRepository() = default;

    /// Every plant in the ground, the oldest planted first. Throws when the store cannot answer.
    virtual std::vector<FreeholdPlant> load_all() = 0;

    /// The plant's row deleted: true when there was one, false when it was already gone, so a delete that was not seen to land can be
    /// repeated. Throws when the store fails.
    virtual bool remove(const std::string& id) = 0;

    /// Whether the plant's row exists. Throws when the store cannot answer: a doubt is never a false.
    virtual bool exists(const std::string& id) = 0;

    /// `exists` for many plants at once, in ONE round trip: the ids among `ids` that have a row, in no particular order. An id with no row is left out, and nothing
    /// else is added; an empty `ids` asks nothing and answers nothing. Throws when the store cannot answer, as `exists` does: a doubt is never a missing row.
    virtual std::vector<std::string> existing(const std::vector<std::string>& ids) = 0;

    /// Every plant standing on `estate` made `seconds` older: each row's planted_at moves back by that long (a game master's
    /// `!freehold grow <seconds>`, docs/freeholds.md Decision 9), so a restart shows the stage the plant has come to and does not undo
    /// it. Says how many rows moved; 0 for an estate that holds no plant. `seconds` is a finite number above zero. Throws when the
    /// store fails or `seconds` is no such number.
    virtual std::size_t age(int64_t estate, double seconds) = 0;
};

}  // namespace aoc::storage
