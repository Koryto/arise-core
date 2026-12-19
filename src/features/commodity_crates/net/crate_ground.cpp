// The bodies of crate_ground.h; the header's file comment has the order of the writes.
#include "features/commodity_crates/net/crate_ground.h"

#include "features/caravans/net/crate_rules.h"

#include <spdlog/spdlog.h>

#include <utility>

namespace aoc::net {

namespace {

/// "crate <instance id>", for the log: the instance id is what the row is known by.
std::string label(const std::string& crate_id) { return "crate " + crate_id; }

}  // namespace

CrateGround::Clock::time_point CrateGround::deadline(Clock::time_point now, double remaining_seconds) {
    // As LootPile::expires_at makes a pile's deadline from the seconds its row has left (loot_pile.h).
    return now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(remaining_seconds));
}

double CrateGround::row_seconds(const aoc::world::DroppedCrate& crate, const aoc::world::CrateDropSettings& settings) {
    // The one clock of the crate, from the moment it touches the ground (the user's rule of 2026-11-01): the rule is build_dropped_crate's (the memory deadline), so the row's expiry is the
    // crate's own -- the 12 hours of the settings, and the mule's revive cooldown on top for a killed mule's crate. The database's clock is the one that counts the seconds.
    return aoc::world::dropped_crate_lifetime_seconds(settings, crate.mule_died);
}

aoc::storage::pg::GroundCrateRow CrateGround::to_row(const aoc::world::DroppedCrate& crate) {
    aoc::storage::pg::GroundCrateRow row;
    row.item = crate.item;
    row.dropped_by_id = crate.dropped_by_id;
    row.dropped_by_name = crate.dropped_by_name;
    row.dropped_by_account = crate.dropped_by_account;
    row.came_from = crate.came_from;
    row.died = crate.died;
    row.mule_died = crate.mule_died;
    row.mule_lost = crate.mule_lost;
    row.spawn = crate.landing.spawn;
    row.yaw = crate.landing.yaw_deg;
    row.rest = crate.landing.rest;
    return row;
}

GroundRow CrateGround::from_row(aoc::storage::pg::GroundCrateRow row) {
    GroundRow out;
    auto& crate = out.crate;
    crate.item = std::move(row.item);
    crate.dropped_by_id = std::move(row.dropped_by_id);
    crate.dropped_by_name = std::move(row.dropped_by_name);
    crate.dropped_by_account = std::move(row.dropped_by_account);
    crate.came_from = std::move(row.came_from);
    crate.died = row.died;
    crate.mule_died = row.mule_died;
    crate.mule_lost = row.mule_lost;
    crate.landing.spawn = row.spawn;
    crate.landing.yaw_deg = row.yaw;
    crate.landing.rest = row.rest;
    crate.stored = true;  // it was read from its row
    crate.row_dropped_at = row.dropped_at;  // the drop its row is: the expiry deletes by it
    out.remaining_seconds = row.remaining_seconds;
    return out;
}

bool CrateGround::read_back(const std::string& char_id, const std::string& crate_id, std::optional<GroundRow>& row) {
    try {
        sink_.resync_inventory(char_id);
        row = sink_.find_row(crate_id);
        return true;
    } catch (const std::exception& error) {
        spdlog::warn("[Trade] Picking a crate up: {} could not be read back ({}); its outcome is not known", label(crate_id), error.what());
    } catch (...) {
        spdlog::warn("[Trade] Picking a crate up: {} could not be read back; its outcome is not known", label(crate_id));
    }
    return false;
}

PickupWrite CrateGround::pickup_write(bool crate_stored, const std::string& picker_id) {
    if (!crate_stored) return PickupWrite::NoRow;
    return sink_.bags_are_memory_only(picker_id) ? PickupWrite::RowFirst : PickupWrite::WithTake;
}

PickupVerdict CrateGround::after_failed_pickup(const std::exception& error, const std::string& crate_id, const std::string& picker_id) {
    // The take over a missing row first: it is a rollback too (CharacterPersistence::nothing_committed counts a std::logic_error as one), but it says more -- the memory is stale.
    if (sink_.row_gone(error)) {
        spdlog::info("[Trade] {} has no row any more ({}): another pick-up got there first, or it was removed; the crate leaves the ground", label(crate_id), error.what());
        return PickupVerdict::Gone;
    }
    if (sink_.nothing_committed(error)) return PickupVerdict::Refused;
    std::optional<GroundRow> row;
    if (!read_back(picker_id, crate_id, row)) return PickupVerdict::Unknown;
    if (row) return PickupVerdict::Refused;  // the row is there: the transaction did not land
    spdlog::warn("[Trade] Picking {} up threw ({}) but it did commit: the crate is on the back", label(crate_id), error.what());
    return PickupVerdict::Landed;
}

bool CrateGround::delete_row(const std::string& crate_id, int64_t dropped_at, std::string_view why, std::string_view then) {
    try {
        sink_.remove_row(crate_id, dropped_at);
        return true;
    } catch (const std::exception& error) {
        spdlog::warn("[Trade] The row of {} could not be deleted ({}; {}): {}", label(crate_id), why, error.what(), then);
    } catch (...) {
        spdlog::warn("[Trade] The row of {} could not be deleted ({}): {}", label(crate_id), why, then);
    }
    return false;
}

bool CrateGround::remove_row(const std::string& crate_id, int64_t dropped_at, std::string_view why) {
    return delete_row(crate_id, dropped_at, why, "it stays, and the next start deletes it once its time is past");
}

CrateGround::RowOfDrop CrateGround::row_of_drop(const std::string& crate_id, int64_t dropped_at, std::string_view what) {
    try {
        const auto row = sink_.find_row(crate_id);
        // A row of a later drop of the same id is not this crate's (a crate laid, picked up and laid again).
        return row && row->crate.row_dropped_at == dropped_at ? RowOfDrop::There : RowOfDrop::NotThere;
    } catch (const std::exception& error) {
        spdlog::warn("[Trade] {}: the row of {} could not be read ({}); whether it is there is not known", what, label(crate_id), error.what());
    } catch (...) {
        spdlog::warn("[Trade] {}: the row of {} could not be read; whether it is there is not known", what, label(crate_id));
    }
    return RowOfDrop::Unreadable;
}

CrateGround::RowSettled CrateGround::settle_row(const std::string& crate_id, int64_t dropped_at, std::string_view what) {
    // The store refuses a drop of 0 (std::invalid_argument) and no stored crate has one. A 0 is a caller's mistake, and "no row is of drop 0" must not read as a stale crate and take a crate
    // off the ground: it is left as it is.
    if (dropped_at == 0) {
        spdlog::warn("[Trade] {}: {} is stored but names no drop of its row; it is left as it is", what, label(crate_id));
        return RowSettled::Kept;
    }
    // READ first: a stored crate with no row of its drop is stale, and `GroundCrateStore::remove` deletes 0 rows silently, so only the read can tell. (A row of a drop never comes back: no row
    // now is no row later, so the read and the delete cannot race into a wrong "stale".)
    switch (row_of_drop(crate_id, dropped_at, what)) {
    case RowOfDrop::Unreadable:
        return RowSettled::Kept;
    case RowOfDrop::NotThere:
        spdlog::info("[Trade] {}: {} has no row of its drop any more (it was picked up or removed meanwhile); the crate in memory is stale", what, label(crate_id));
        return RowSettled::Stale;
    case RowOfDrop::There:
        break;
    }
    if (delete_row(crate_id, dropped_at, what, "its outcome is read back")) return RowSettled::Deleted;
    // The delete threw. It may have committed with its answer lost, as a pick-up that threw may have (after_failed_pickup): the row says.
    switch (row_of_drop(crate_id, dropped_at, what)) {
    case RowOfDrop::NotThere:
        spdlog::warn("[Trade] {}: the delete of the row of {} threw but it did commit: the row is gone", what, label(crate_id));
        return RowSettled::Deleted;
    case RowOfDrop::There:
        spdlog::warn("[Trade] {}: the row of {} is still there: the crate is left as it is, with its row", what, label(crate_id));
        return RowSettled::Kept;
    case RowOfDrop::Unreadable:
        // Neither is known. The crate stays whole in memory with `stored` true; if the delete did land, its row is gone and the crate is stale, and the next ask settles it as Stale.
        spdlog::warn("[Trade] {}: whether the row of {} was deleted is not known; the crate is left as it is", what, label(crate_id));
        return RowSettled::Kept;
    }
    return RowSettled::Kept;
}

RowFirstVerdict CrateGround::take_row_first(const std::string& crate_id, int64_t dropped_at) {
    // The picker's bags are memory only: no companion can carry the take, so the row goes in a statement of its own and goes FIRST. It is settled (settle_row): a row of the drop that is deleted,
    // or whose delete threw but landed, lets the pick-up go on -- the caller's crate is then `stored` false if its place fails; a row still there after a failed delete, or a read that cannot be
    // made, refuses the pick-up with the crate on the ground as it was; no row of the drop at all is a stale crate, which leaves the ground instead of being handed to a bot.
    switch (settle_row(crate_id, dropped_at, "taken by a picker whose bags are memory only")) {
    case RowSettled::Deleted:
        return RowFirstVerdict::Taken;
    case RowSettled::Stale:
        return RowFirstVerdict::Gone;
    case RowSettled::Kept:
        break;
    }
    return RowFirstVerdict::Refused;
}

CrackVerdict CrateGround::before_crack(bool crate_stored, const std::string& crate_id, int64_t dropped_at) {
    if (!crate_stored) return CrackVerdict::Cracks;  // no row to leave behind: a mule's or a wagon's crate, a world relic, a bot's drop, a crate cracked or taken before (stored is false then)
    switch (settle_row(crate_id, dropped_at, "breaking it open")) {
    case RowSettled::Deleted:
        return CrackVerdict::Cracks;
    case RowSettled::Stale:
        return CrackVerdict::Gone;
    case RowSettled::Kept:
        break;
    }
    return CrackVerdict::Refused;
}

RestoreResult CrateGround::restore(Clock::time_point now) {
    RestoreResult result;
    std::vector<GroundRow> rows;
    try {
        rows = sink_.load_rows();
    } catch (const std::exception& error) {
        spdlog::error("[Trade] The crates on the ground could not be restored from the database: {}; the server starts without them and their rows stay for the next start", error.what());
        result.read = false;
        return result;
    } catch (...) {
        spdlog::error("[Trade] The crates on the ground could not be restored from the database; the server starts without them and their rows stay for the next start");
        result.read = false;
        return result;
    }
    for (auto& row : rows) {
        const std::string id = row.crate.item.id;
        std::string why;
        if (const auto refusal = crate_rules::crate_can_be_told(row.crate.item)) {
            why = refusal->why;
        } else {
            row.crate.expires_at = deadline(now, row.remaining_seconds);
            try {
                if (!sink_.stand(std::move(row.crate))) why = "no NetGUID block for the crate";
            } catch (const std::exception& error) {
                why = error.what();
            } catch (...) {
                why = "an unknown error";
            }
        }
        if (why.empty()) {
            ++result.restored;
        } else {
            // Left out, not deleted: the row and the instance's registry entry stay, the clock runs, and the next `load` deletes the row once it is past.
            ++result.left_out;
            spdlog::warn("[Trade] {} is not put back on the ground ({}); its row stays until its time is past", label(id), why);
        }
    }
    if (!rows.empty())
        spdlog::info("[Trade] {} crate(s) restored on the ground from the database{}", result.restored,
                     result.left_out ? ", " + std::to_string(result.left_out) + " left out" : std::string());
    return result;
}

}  // namespace aoc::net
