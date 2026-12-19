#include "features/item_givers/storage/item_giver_store.h"

#include <cstdio>

namespace aoc::storage::pg {

namespace {

std::string number(double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", value);
    return text;
}

}  // namespace

std::vector<aoc::item_givers::GiverPlacement> ItemGiverStore::list() {
    auto session = database_.session();
    const auto rows = session.exec("select id, label, x, y, z, yaw, placed_by from world.item_givers order by id");
    std::vector<aoc::item_givers::GiverPlacement> out;
    for (int row = 0; row < rows.rows(); ++row)
        out.push_back({rows.integer(row, 0), rows.text(row, 1), rows.real(row, 2), rows.real(row, 3), rows.real(row, 4),
                       rows.real(row, 5), rows.text(row, 6)});
    return out;
}

int64_t ItemGiverStore::insert(const aoc::item_givers::GiverPlacement& placement) {
    auto session = database_.session();
    return session
        .exec("select world.item_giver_insert($1::text, $2::float8, $3::float8, $4::float8, $5::float8, $6::text)",  // migration 179
              {placement.label, number(placement.x_cm), number(placement.y_cm), number(placement.z_cm), number(placement.yaw_deg),
               placement.placed_by})
        .integer(0, 0);
}

bool ItemGiverStore::remove(int64_t id) {
    auto session = database_.session();
    return session.exec("select world.item_giver_delete($1::bigint)", {std::to_string(id)}).boolean(0, 0);  // migration 179
}

std::set<std::string> ItemGiverStore::claimed(const std::string& character_id) {
    auto session = database_.session();
    const auto rows = session.exec("select label from player.item_giver_claims where character_id = $1", {character_id});
    std::set<std::string> out;
    for (int row = 0; row < rows.rows(); ++row) out.insert(rows.text(row, 0));
    return out;
}

void ItemGiverStore::claim_in(Session& session, const std::string& character_id, const std::string& label) {
    // The primary key (character_id, label) makes this the one decision: of two claims at once, one inserts and the other finds the row.
    // Migration 179: player.item_giver_claim answers false when the row was there.
    if (!session.exec("select player.item_giver_claim($1::text, $2::text)", {character_id, label}).boolean(0, 0))
        throw aoc::item_givers::AlreadyClaimed();
}

}  // namespace aoc::storage::pg
