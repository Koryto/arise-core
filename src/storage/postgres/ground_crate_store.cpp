// Holds the bodies of ground_crate_store.h; the header's file comment explains the thing.
#include "storage/postgres/ground_crate_store.h"
#include "items/item_instance_json.h"

#include <array>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::storage::pg {

namespace {

/// The columns `load` and `find` read, in the order `read_crate` takes them.
constexpr const char* kCrateColumns =
    "instance_id, item::text, dropped_by_id, dropped_by_name, dropped_by_account, came_from, died, mule_died, mule_lost, spawn_x, spawn_y, spawn_z, yaw, rest_x, rest_y, rest_z,"
    " extract(epoch from expires_at - now()), (extract(epoch from dropped_at) * 1000000)::bigint";

/// A double as the text that reads back to the same double: 17 significant digits. std::to_string keeps six decimals, which a crate's coordinates in centimetres
/// do not need and which would make a restored crate lie a hair away from where it was.
std::string exact(double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", value);
    return text;
}

/// The crate at row `row` of `crates` (select kCrateColumns).
GroundCrateRow read_crate(const Result& crates, int row) {
    GroundCrateRow crate;
    const auto id = crates.text(row, 0);
    crate.item = aoc::items::item_from_json(nlohmann::json::parse(crates.text(row, 1)));
    if (crate.item.id != id)
        throw std::runtime_error("Ground crate " + id + " holds the item " + crate.item.id);
    crate.dropped_by_id = crates.text(row, 2);
    crate.dropped_by_name = crates.text(row, 3);
    crate.dropped_by_account = crates.text(row, 4);
    crate.came_from = crates.text(row, 5);
    crate.died = crates.boolean(row, 6);
    crate.mule_died = crates.boolean(row, 7);
    crate.mule_lost = crates.boolean(row, 8);
    crate.spawn = {crates.real(row, 9), crates.real(row, 10), crates.real(row, 11)};
    crate.yaw = crates.real(row, 12);
    crate.rest = {crates.real(row, 13), crates.real(row, 14), crates.real(row, 15)};
    crate.remaining_seconds = crates.real(row, 16);
    crate.dropped_at = crates.integer(row, 17);
    return crate;
}

}  // namespace

int64_t GroundCrateStore::insert(Session& session, const GroundCrateRow& crate, double expiry_seconds) {
    if (crate.item.id.empty()) throw std::invalid_argument("A ground crate needs an item id");
    // `dropped_at` is the column's default, now(): the start of the caller's transaction. Two drops of one instance id are two transactions with a pick-up between them, so they differ.
    const auto laid = session.exec("insert into item.ground_crates (instance_id, item, dropped_by_id, dropped_by_name, dropped_by_account, came_from, died, mule_died, mule_lost,"
                 " spawn_x, spawn_y, spawn_z, yaw, rest_x, rest_y, rest_z, expires_at)"
                 " values ($1, $2::jsonb, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, now() + make_interval(secs => $17)) returning (extract(epoch from dropped_at) * 1000000)::bigint",
                 {crate.item.id, aoc::items::item_json(crate.item).dump(), crate.dropped_by_id, crate.dropped_by_name, crate.dropped_by_account, crate.came_from,
                  crate.died ? "true" : "false", crate.mule_died ? "true" : "false", crate.mule_lost ? "true" : "false", exact(crate.spawn[0]), exact(crate.spawn[1]), exact(crate.spawn[2]), exact(crate.yaw),
                  exact(crate.rest[0]), exact(crate.rest[1]), exact(crate.rest[2]), exact(expiry_seconds)});
    return laid.integer(0, 0);
}

void GroundCrateStore::take(Session& session, const std::string& instance_id) {
    const auto done = session.exec("delete from item.ground_crates where instance_id = $1 returning 1", {instance_id});
    if (done.rows() != 1) throw GroundCrateGone("Ground crate " + instance_id + " is not there any more");
}

void GroundCrateStore::remove(const std::string& instance_id, int64_t dropped_at) {
    if (dropped_at == 0) throw std::invalid_argument("A ground crate's row is deleted by the drop it belongs to");
    auto session = database_.session();
    // The token is the microseconds since the epoch, an integer: a timestamptz printed as text reads back differently under another DateStyle or TimeZone ('IST' parses as Israel).
    session.exec("delete from item.ground_crates where instance_id = $1 and (extract(epoch from dropped_at) * 1000000)::bigint = $2", {instance_id, std::to_string(dropped_at)});
}

std::vector<GroundCrateRow> GroundCrateStore::load() {
    auto session = database_.session();
    session.exec("delete from item.ground_crates where expires_at <= now()");
    const auto crates = session.exec(std::string("select ") + kCrateColumns + " from item.ground_crates order by dropped_at, instance_id");
    std::vector<GroundCrateRow> out;
    out.reserve(static_cast<size_t>(crates.rows()));
    for (int row = 0; row < crates.rows(); ++row) {
        // One crate that cannot be read is left out and said, where every other crate still comes back: the restart that reads them is not the place to stop for it. A broken
        // connection is not that crate's fault and goes on up.
        try {
            out.push_back(read_crate(crates, row));
        } catch (const DatabaseError&) {
            throw;
        } catch (const std::exception& error) {
            spdlog::warn("[GroundCrate] Crate {} could not be read and is left out: {}", crates.text(row, 0), error.what());
        }
    }
    return out;
}

std::optional<GroundCrateRow> GroundCrateStore::find(const std::string& instance_id) {
    auto session = database_.session();
    const auto crates = session.exec(std::string("select ") + kCrateColumns + " from item.ground_crates where instance_id = $1", {instance_id});
    if (crates.rows() == 0) return std::nullopt;
    return read_crate(crates, 0);
}

}  // namespace aoc::storage::pg
