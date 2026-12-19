#include "storage/postgres/population_respawn_store.h"

#include <cstdio>
#include <stdexcept>

namespace aoc::storage::pg {

namespace {
// Millisecond precision as text: to_timestamp takes a double, and
// std::to_string's six decimals would be fine too, but this keeps the
// parameter free of the locale.
std::string epoch(double seconds) {
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.3f", seconds);
    return buffer;
}
}  // namespace

std::vector<PopulationRespawnRecord> PopulationRespawnStore::load() {
    auto session = database_.session();
    const auto result = session.exec(
        "select slot, extract(epoch from died_at)::float8, extract(epoch from respawn_at)::float8"
        " from world.population_respawns");
    std::vector<PopulationRespawnRecord> records;
    records.reserve(static_cast<size_t>(result.rows()));
    for (int i = 0; i < result.rows(); ++i)
        records.push_back({result.text(i, 0), result.real(i, 1), result.real(i, 2)});
    return records;
}

void PopulationRespawnStore::save(const PopulationRespawnRecord& record) {
    if (record.slot.empty() || record.slot.size() > 200)
        throw std::invalid_argument("population respawn slot must be 1-200 characters");
    if (record.respawn_at_epoch_s < record.died_at_epoch_s)
        throw std::invalid_argument("population respawn before its death");
    auto session = database_.session();
    session.exec("insert into world.population_respawns (slot, died_at, respawn_at)"
                 " values ($1, to_timestamp($2::float8), to_timestamp($3::float8))"
                 " on conflict (slot) do update set died_at = excluded.died_at,"
                 "  respawn_at = excluded.respawn_at, updated_at = now()",
                 {record.slot, epoch(record.died_at_epoch_s), epoch(record.respawn_at_epoch_s)});
}

void PopulationRespawnStore::forget(const std::string& slot) {
    auto session = database_.session();
    session.exec("delete from world.population_respawns where slot = $1", {slot});
}

}  // namespace aoc::storage::pg
