#pragma once
// The plants a freehold's owner has planted with Rooting Balls (migration 101, node.freehold_plants), behind storage/freehold_plant_repository.h.
// One row per plant standing on an estate, with what it is (the Deployable record), where it stands, the rarity it was planted with and
// when it was planted. A plant's growth is computed from that time (PlantGrowth), so the row never changes after the insert and a restart
// loses nothing; it is deleted when the plant is harvested, and the estate's owner row takes its plants with it (the foreign key's cascade, which
// the planting tick finds out with `existing`).
// Written through migration 173's functions only (tools/db/roles.sql v_protected): no item or money lives in it.
//
// `insert_checked` is the one write that plants. It is the COMPANION of the inventory save that takes the Rooting Ball out of the backpack
// (PostgresInventoryRepository::with_companion, whose companion is handed the open transaction's Session), so that the ball is gone if and
// only if the plant stands: the lock, the re-check and the row run on the Session it is given, and a throw rolls the inventory save back
// with it. The planting component has judged the spot already, from the plants it holds in memory (FreeholdPlantRules::judge); that answer
// was true when it was given, and another process serving the same world may have planted since. So here the verdict is asked again, of
// the rows, under a lock that makes the asking and the insert one step for everyone who plants on the estate: the estate's owner row is
// locked FOR UPDATE, which every other insert_checked on the estate waits on, and which a removal of the owner waits on too.
//
// What it re-asks is what another writer can change: that the planter owns the estate, that the estate holds fewer than
// FreeholdPlantRules::kMaxPlants plants, and that no plant stands too close. The same `judge` also answers the estate, the house and the
// well, which no writer can change, and so cannot disagree with the component's own answer; and the placement cylinder, which is the
// planter's position and not the store's to know -- the plant is judged as if the planter stood at it, where the cylinder always holds.
// The placement cylinder stays the component's.
//
// No state of its own: the catalogs are read-only, so any thread may call it, each with its own Session.
#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_plant_catalog.h"
#include "features/freeholds/data/freehold_plant_rules.h"
#include "storage/freehold_plant_repository.h"
#include "storage/postgres/connection.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::storage::pg {

/// A planting the locked re-check refused, and why. Thrown from inside the caller's transaction, which then rolls back whole: nothing is
/// stored, the Rooting Ball stays in the backpack, and a caller need not read the database again. Not the "outcome unknown" of a
/// connection that died around the COMMIT -- but CharacterPersistence::nothing_committed does not know it (it has no SQLSTATE), so the
/// caller catches this type before it asks that classifier.
class FreeholdPlantRefused final : public DatabaseError {
public:
    FreeholdPlantRefused(aoc::freeholds::PlantRefusal refusal, const std::string& what) : DatabaseError(what), refusal_(refusal) {}

    /// The first refusal of FreeholdPlantRules::judge, never PlantRefusal::None. NotOwner here also means the estate has no owner row.
    aoc::freeholds::PlantRefusal refusal() const { return refusal_; }

private:
    aoc::freeholds::PlantRefusal refusal_;
};

class FreeholdPlantStore final : public aoc::storage::IFreeholdPlantRepository {
public:
    /// `estates` and `plants` are the catalogs the re-check judges with (DesignLibrary::freehold_estates and ::freehold_plantables); they
    /// must outlive the store.
    FreeholdPlantStore(Database& database, const aoc::freeholds::FreeholdEstateCatalog& estates,
                       const aoc::freeholds::FreeholdPlantCatalog& plants)
        : database_(database), estates_(estates), plants_(plants) {}

    std::vector<aoc::storage::FreeholdPlant> load_all() override;
    bool remove(const std::string& id) override;
    bool exists(const std::string& id) override;
    /// One statement, `id = any($1::uuid[])` over an array literal of the ids: the planting tick asks it at each owner check, for every plant it holds, which of them
    /// still have a row (the owner row's cascade takes the rows of an estate that is given back to the same character before the tick sees another owner). An empty
    /// `ids` runs no statement. An id that is not 32 lowercase hex digits is std::invalid_argument before any statement: the ids are one literal, and a comma in one
    /// would make it two.
    std::vector<std::string> existing(const std::vector<std::string>& ids) override;
    /// One statement, `planted_at - make_interval(secs => seconds)` on every row of the estate, returning the ids it moved. A `seconds` that
    /// is not finite and above zero, or an `estate` of 0 or below, is std::invalid_argument before any statement: the plants in memory are aged
    /// by the same figure (FreeholdPlanting::age), and a row that moved by another would disagree with them.
    std::size_t age(int64_t estate, double seconds) override;

    /// Deletes the plant's row on the caller's open transaction: true when there was one. The harvest of a full-grown plant takes its row out
    /// as the COMPANION of the inventory save that grants the loot (PostgresInventoryRepository::with_companion), so that a crash between
    /// the two cannot leave a plant that pays twice: the loot is in the backpack if and only if the plant is gone. `remove` is the same
    /// delete in a transaction of its own, which the planting tick repeats afterwards and which then finds nothing to delete.
    static bool remove_in(Session& session, const std::string& id);

    /// Plants `row` on the caller's open transaction, for `planter` (a player.characters id), after the locked re-check above. Throws, and
    /// stores nothing:
    ///   - FreeholdPlantRefused when the re-check refuses: the planter does not own the estate (or nobody does), the estate holds
    ///     kMaxPlants plants, or a plant stands too close; the spot lies in no estate, or in several that nest without one inside the others
    ///     (NoEstate, SeveralEstates), or in the house or the well (OnHouse, OnWell);
    ///   - std::invalid_argument for a row that is no plant, before any statement: an id that is not 32 lowercase hex digits, an estate
    ///     or record of 0 or below, a position, yaw or time that is not a finite number, an empty planter, a record the plant catalog
    ///     does not know; and, after the lock, for a row whose point lies in another estate than `row.estate`;
    ///   - std::runtime_error when a plant already standing on the estate names a record the catalog does not know (it cannot be given a
    ///     reach, and a guess would let two plants overlap or refuse a good spot);
    ///   - DatabaseError for the database's own refusals and failures: SQLSTATE 23514 for a rarity above 6, 23505 for an id that is
    ///     already taken; one without a SQLSTATE is a connection that died.
    void insert_checked(Session& session, const aoc::storage::FreeholdPlant& row, const std::string& planter) const;

private:
    Database& database_;
    const aoc::freeholds::FreeholdEstateCatalog& estates_;
    const aoc::freeholds::FreeholdPlantCatalog& plants_;
};

}  // namespace aoc::storage::pg
