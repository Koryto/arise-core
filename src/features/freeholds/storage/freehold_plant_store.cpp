#include "features/freeholds/storage/freehold_plant_store.h"

#include "world/game_clock.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::storage::pg {

namespace {

// A double as the text of a parameter: 17 significant digits, which the database reads back as the very same double.
std::string number(double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", value);
    return text;
}

// The estate's id as the numeric column takes it: unsigned decimal digits, the way FreeholdStore writes it.
std::string estate_text(int64_t estate) { return std::to_string(static_cast<uint64_t>(estate)); }

// A plant's id: 32 lowercase hex digits, the spelling the store reads it back in (`replace(id::text, '-', '')`). A row whose id is spelled
// otherwise would be stored under the same uuid and come back as another string.
bool is_plant_id(const std::string& id) {
    if (id.size() != 32) return false;
    for (const char c : id) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

// Whether the row is a plant at all, before anything is asked of the database. The rarity is not asked: node.freehold_plants refuses a
// tier above 6 (23514), and one rule has one home.
void require_plant(const aoc::storage::FreeholdPlant& row, const std::string& planter) {
    if (!is_plant_id(row.id)) throw std::invalid_argument("A plant's id is 32 lowercase hex digits, not '" + row.id + "'");
    if (row.estate <= 0) throw std::invalid_argument("A freehold estate is a record id above zero");
    if (row.record == 0) throw std::invalid_argument("A plant is a Deployable record above zero");
    if (planter.empty()) throw std::invalid_argument("A plant needs a planter: the character whose Rooting Ball it grows from");
    for (const double value : {row.x, row.y, row.z, row.yaw, row.planted_at}) {
        if (!std::isfinite(value)) throw std::invalid_argument("The plant " + row.id + " has a position, a yaw or a time that is not a number");
    }
}

// The plants standing on the estate, as the rules take them. The rows are read after the owner row is locked, so no other
// insert_checked is between the reading and the insert.
std::vector<aoc::freeholds::PlantStanding> standing_on(Session& session, int64_t estate, const aoc::freeholds::FreeholdPlantCatalog& plants) {
    const auto rows = session.exec("select id::text, record, x, y, z from node.freehold_plants where estate = $1::numeric", {estate_text(estate)});
    std::vector<aoc::freeholds::PlantStanding> standing;
    standing.reserve(static_cast<std::size_t>(rows.rows()));
    for (int row = 0; row < rows.rows(); ++row) {
        const aoc::freeholds::FreeholdPlantable* kind = plants.find_by_record(rows.identifier(row, 1));
        if (!kind)
            throw std::runtime_error("The plant " + rows.text(row, 0) + " on the estate " + estate_text(estate) + " is of the record " +
                                     std::to_string(rows.identifier(row, 1)) + ", which the plant catalog does not know");
        aoc::freeholds::PlantStanding other;
        other.estate = estate;
        other.at = {rows.real(row, 2), rows.real(row, 3), rows.real(row, 4)};
        other.kind = kind->kind;
        standing.push_back(other);
    }
    return standing;
}

}  // namespace

std::vector<aoc::storage::FreeholdPlant> FreeholdPlantStore::load_all() {
    auto session = database_.session();
    const auto rows = session.exec("select replace(id::text, '-', ''), estate, record, x, y, z, yaw, rarity, extract(epoch from planted_at)"
                                   " from node.freehold_plants order by planted_at, id");
    std::vector<aoc::storage::FreeholdPlant> planted;
    planted.reserve(static_cast<std::size_t>(rows.rows()));
    for (int row = 0; row < rows.rows(); ++row) {
        aoc::storage::FreeholdPlant found;
        found.id = rows.text(row, 0);
        found.estate = static_cast<int64_t>(rows.identifier(row, 1));
        found.record = rows.identifier(row, 2);
        found.x = rows.real(row, 3);
        found.y = rows.real(row, 4);
        found.z = rows.real(row, 5);
        found.yaw = rows.real(row, 6);
        found.rarity = static_cast<uint8_t>(rows.integer(row, 7));
        found.planted_at = aoc::world::GameClock::from_unix(rows.real(row, 8));  // a real timestamp since migration 232
        planted.push_back(std::move(found));
    }
    return planted;
}

bool FreeholdPlantStore::remove(const std::string& id) {
    auto session = database_.session();
    return remove_in(session, id);
}

bool FreeholdPlantStore::exists(const std::string& id) {
    auto session = database_.session();
    return session.exec("select exists (select 1 from node.freehold_plants where id = $1::uuid)", {id}).boolean(0, 0);
}

std::vector<std::string> FreeholdPlantStore::existing(const std::vector<std::string>& ids) {
    std::vector<std::string> found;
    if (ids.empty()) return found;
    // A Postgres array literal of the ids (the way StabledVehicleStore::remove_in_the_world passes its guids): each is 32 lowercase hex digits, checked, so there is
    // nothing to quote and no id can become two.
    std::string list = "{";
    for (const auto& id : ids) {
        if (!is_plant_id(id)) throw std::invalid_argument("A plant's id is 32 lowercase hex digits, not '" + id + "'");
        if (list.size() > 1) list += ',';
        list += id;
    }
    list += '}';
    auto session = database_.session();
    // replace(id::text, '-', '') is the spelling load_all reads the ids in, the one the caller asked with.
    const auto rows = session.exec("select replace(id::text, '-', '') from node.freehold_plants where id = any($1::uuid[])", {list});
    found.reserve(static_cast<std::size_t>(rows.rows()));
    for (int row = 0; row < rows.rows(); ++row) found.push_back(rows.text(row, 0));
    return found;
}

std::size_t FreeholdPlantStore::age(int64_t estate, double seconds) {
    // Refused before any statement: make_interval would take a negative number and move the plants forward, and a number that is not a number
    // fails in the database; the plants in memory are aged by the same figure, so a row must not move by another.
    if (estate <= 0) throw std::invalid_argument("A freehold estate is a record id above zero");
    if (!std::isfinite(seconds) || seconds <= 0) throw std::invalid_argument("A plant is aged by a finite number of seconds above zero");
    auto session = database_.session();
    // planted_at is a timestamptz: backdated by the interval, and PlantGrowth reads the age off it (extract(epoch ...) in load_all).
    // Migration 173: node.freehold_plants_age.
    return static_cast<std::size_t>(
        session.exec("select node.freehold_plants_age($1::numeric, $2::float8)", {estate_text(estate), number(seconds)}).integer(0, 0));
}

bool FreeholdPlantStore::remove_in(Session& session, const std::string& id) {
    return session.exec("select node.freehold_plant_delete($1::uuid)", {id}).boolean(0, 0);
}

void FreeholdPlantStore::insert_checked(Session& session, const aoc::storage::FreeholdPlant& row, const std::string& planter) const {
    require_plant(row, planter);
    const aoc::freeholds::FreeholdPlantable* planting = plants_.find_by_record(row.record);
    if (!planting)
        throw std::invalid_argument("The record " + std::to_string(row.record) + " is no plant of the plant catalog: the plant " + row.id +
                                    " is not planted");
    const std::string estate = estate_text(row.estate);

    // The lock: the estate's owner row, FOR UPDATE, before anything is read. Every other insert_checked on the estate waits here until this
    // transaction ends, so the rows read below are the rows at the moment of the insert. No row is an estate nobody owns.
    // Migration 173: node.freehold_owner_lock takes the row lock as the table's owner (FOR UPDATE needs a write right the server role need not hold).
    const auto owner = session.exec("select node.freehold_owner_lock($1::numeric)", {estate});
    const auto owns = [&](const aoc::freeholds::FreeholdEstate& holder) {
        return holder.id == row.estate && !owner.null(0, 0) && owner.text(0, 0) == planter;
    };

    // The same verdict the component gave, asked again of the rows. The planter is put at the plant, where the placement cylinder holds
    // (the cylinder is the planter's position, which the component judged and no other writer can change).
    aoc::freeholds::PlantRequest request;
    request.planter = {row.x, row.y, row.z};
    request.at = {row.x, row.y, row.z};
    request.kind = planting->kind;
    const auto standing = standing_on(session, row.estate, plants_);
    const auto verdict = aoc::freeholds::FreeholdPlantRules::judge(estates_, request, owns, standing);

    // The estate the rules found for the spot is the estate the row names, or the row was built from another reading of the spot.
    if (verdict.estate && verdict.estate->id != row.estate)
        throw std::invalid_argument("The plant " + row.id + " stands in " + verdict.estate->name + ", not in the estate " + estate +
                                    " its row names");
    if (!verdict.accepted())
        throw FreeholdPlantRefused(verdict.refusal, "The plant " + row.id + " of " + planter + " on the estate " + estate + " is refused: " +
                                                        aoc::freeholds::describe(verdict.refusal));

    session.exec("select node.freehold_plant_insert($1::uuid, $2::numeric, $3::numeric, $4::float8, $5::float8, $6::float8, $7::float8, $8::smallint,"
                 " $9::float8)",
                 {row.id, estate, std::to_string(row.record), number(row.x), number(row.y), number(row.z), number(row.yaw),
                  std::to_string(static_cast<unsigned>(row.rarity)), number(aoc::world::GameClock::to_unix(row.planted_at))});
}

}  // namespace aoc::storage::pg
