#include "features/inventory/net/carried_crate_transfer.h"
#include "net/connection/crate_drop_views.h"
#include "world/death_crate_drop.h"
#include "world/death_crate_ledger.h"
#include "world/dropped_crates.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

namespace {

/// Where a crate lies for a carrier who is no longer there to put it down, the one rule for a death and for
/// a logout (world::crate_floor_landing, #646): the landscape's ground and the other floors come from the sink.
aoc::world::CrateFloorLanding floor_landing(ICarriedCrateTransferSink& sink, const CharacterPosition& pawn,
                                            double facing_deg) {
    return aoc::world::crate_floor_landing(
        pawn, facing_deg, [&](double x, double y) { return sink.ground(x, y); },
        [&](double x, double y) { return sink.structure_floors(x, y); });
}

std::string floor_via(const aoc::world::CrateFloorLanding& found) {
    return found.floor_z ? fmt::format("on the floor 70 cm ahead, {:+.0f} cm from their feet", *found.floor_z - found.feet_z)
                         : std::string("no floor known there: at their own height");
}

/// The instance `id` is in the inventory, worn or carried anywhere.
bool carries(const aoc::items::InventorySnapshot& inventory, const std::string& id) {
    bool found = false;
    for (const auto& [slot, item] : inventory.equipment) found = found || item.id == id;
    inventory.for_each_carried([&](const aoc::items::ItemInstance& item) { found = found || item.id == id; });
    return found;
}

}  // namespace

CarriedCrateRemoval CarriedCrateTransfer::remove(const CarriedCrateDropRequest& request) {
    try {
        // A durable removal holds the commit gate its read-back tries (reread_instance), as the
        // death write does: a COMMIT whose answer is lost is never read back as uncommitted.
        const bool commit_gate = !sink_.memory_held(request.owner_id);
        auto after = sink_.remove_crate(request, commit_gate);
        return {std::move(after), false, {}};
    } catch (const std::exception& failure) {
        // CharacterPersistence's classifier: a lost reply or dying backend can
        // report a failure after the removal committed.
        return {std::nullopt, !sink_.nothing_committed(failure), failure.what(), sink_.stale_revision(failure)};
    } catch (...) {
        return {std::nullopt, true, "the removal returned no definite outcome"};
    }
}

CarriedCrateRead CarriedCrateTransfer::reread(const CarriedCrateDropRequest& request) {
    if (sink_.memory_held(request.owner_id)) {
        auto [inventory, registered] = sink_.reread_held(request);
        // Exact unchanged ownership needs no durable read. For removal also
        // ensure a companion operation did not move the instance into storage.
        if (inventory && inventory->equipment.contains(aoc::items::EquipSlot::CargoHold) &&
            inventory->equipment.at(aoc::items::EquipSlot::CargoHold) == request.item)
            return {std::move(inventory), registered};
        const auto durable = sink_.reread_durable(request);
        return {std::move(inventory), registered || durable.second};
    }
    auto [inventory, registered] = sink_.reread_durable(request);
    CarriedCrateRead read{std::move(inventory), registered};
    // A durable removal registers the crate by its ground row, in the commit that took it off the back (migration
    // 190): registered is then no sign of another writer. Only a crate that left the bags can be in that row.
    if (registered && read.inventory && !carries(*read.inventory, request.item.id))
        read.registered_by_ground_row = sink_.registered_as_ground_row(request);
    return read;
}

std::optional<aoc::items::InventorySnapshot> CarriedCrateTransfer::lay_down(
    const std::string& id, const std::string& who, const std::string& class_name,
    const aoc::items::InventorySnapshot& before, const aoc::world::CrateLanding& landing, const std::string& via,
    std::string& why, bool died, bool* try_again) {
    const auto now = std::chrono::steady_clock::now();
    if (drop_.pending(id)) {
        auto result = drop_.retry(id, now);
        if (try_again) *try_again = result.try_again;
        why = std::move(result.why);
        return std::move(result.after);
    }
    const auto& crate = before.equipment.at(aoc::items::EquipSlot::CargoHold);
    if (!crate.creation) { why = "the crate has no creation state"; return std::nullopt; }
    const auto allocation = sink_.allocate_crate_block(crate);
    if (!allocation.block.is_valid()) { why = "no NetGUID block for the crate"; return std::nullopt; }
    auto result = drop_.begin({id, who, class_name, crate, landing, allocation.block, allocation.key, via, died}, before, now);
    if (try_again) *try_again = result.try_again;
    why = std::move(result.why);
    return std::move(result.after);
}

void CarriedCrateTransfer::depart(DepartingCarrier carrier) {
    const std::string id = carrier.id;
    // Reconcile before forgetting the connection; unresolved candidates remain
    // server-owned and the independent tick keeps them through disconnection.
    bool waited = false;
    if (drop_.pending(id)) {
        try { drop_.retry(id, std::chrono::steady_clock::now()); }
        catch (...) { /* preserve the transfer without blocking connection teardown */ }
        waited = drop_.pending(id);
    }
    // The latest departure of a character is the one that counts.
    std::erase_if(departing_, [&](const DepartingCarrier& noted) { return noted.id == id; });
    carrier.waited = waited;
    departing_.push_back(std::move(carrier));
}

void CarriedCrateTransfer::drop_departed(TimePoint now) {
    std::vector<DepartingCarrier> still_waiting;
    for (auto& gone : std::exchange(departing_, {})) {
        if (drop_.pending(gone.id)) {
            gone.waited = true;
            still_waiting.push_back(std::move(gone));
            continue;
        }
        if (gone.waited && sink_.in_world(gone.id)) continue;  // relogged while it waited
        if (now < gone.retry_at) {
            still_waiting.push_back(std::move(gone));
            continue;
        }
        std::optional<aoc::items::InventorySnapshot> inventory;
        try {
            inventory = sink_.inventory(gone.id);
        } catch (const std::exception& ex) {
            spdlog::warn("[Trade] {} left the world; the inventory could not be read: {}", gone.name, ex.what());
            continue;
        }
        if (!inventory || !inventory->equipment.contains(aoc::items::EquipSlot::CargoHold)) continue;
        std::string why;
        bool try_again = false;
        try {
            // Where they stood, on the floor there by the death's rule: one that left from a jump or a door
            // frame does not leave the crate hanging in the air.
            const auto found = floor_landing(sink_, gone.position, gone.facing_deg);
            if (lay_down(gone.id, gone.name, gone.class_name, *inventory, found.landing,
                         "logged out with it on the back, " + floor_via(found), why, false, &try_again))
                continue;
        } catch (const std::exception& ex) {
            // Nothing was transferred (the component releases a failed begin):
            // keep this departure, and the others this loop has taken.
            why = ex.what();
            try_again = true;
        }
        // This attempt's own outcome is unknown, or nothing committed for a
        // reason a later try can clear: the departure waits, so the crate is
        // still laid down where they stood, tried again at the death retry cadence.
        if (drop_.pending(gone.id) || try_again) {
            gone.waited = true;
            if (try_again) gone.retry_at = now + aoc::world::kDeathCrateRetry;
            still_waiting.push_back(std::move(gone));
            continue;
        }
        spdlog::warn("[Trade] {} left the world with a crate on the back that stays there: {}", gone.name, why);
    }
    for (auto& waiting : still_waiting) departing_.push_back(std::move(waiting));
}

void CarriedCrateTransfer::settle_death(const DyingCarrier& dying, CrateDropViews& views, bool reviving) {
    try {
        settle_death_unguarded(dying, views, reviving);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] The crate drop at {}'s death failed ({}); its transfer remains unresolved", dying.key,
                     ex.what());
    } catch (...) {
        spdlog::warn("[Trade] The crate drop at {}'s death failed; its transfer remains unresolved", dying.key);
    }
}

void CarriedCrateTransfer::settle_death_unguarded(const DyingCarrier& dying, CrateDropViews& views, bool reviving) {
    namespace world = aoc::world;
    const auto now = std::chrono::steady_clock::now();
    auto& ledger = views.death;
    const std::string& id = dying.id;
    // Pending removal precedes Alive/NoCrate: neither revival nor a stale cache
    // is allowed to settle an uncertain transfer without its ground crate.
    if (drop_.pending(id)) {
        const auto result = drop_.retry(id, now);
        if (result.state == aoc::net::CarriedCrateDropResult::State::Dropped) {
            if (dying.dead) ledger.settled(dying.died_at);
            views.drop_due.reset();
            return;
        }
        if (result.state == aoc::net::CarriedCrateDropResult::State::Unresolved) return;
    }
    if (ledger.step(dying.dead, dying.died_at, now, reviving) != world::DeathCrateStep::Look) return;
    const std::string& who = dying.name;
    // A definite refusal stays carried; an unknown outcome stays pending.
    // The first failure of a death is a warning, and retries never hold up revival.
    const auto keep_trying = [&](const std::string& what, const std::string& why) {
        const auto failures = ledger.failed(dying.died_at, now);
        spdlog::log(failures == 1 ? spdlog::level::warn : spdlog::level::debug,
                    "[Trade] {} has died and the transfer of {} is unresolved: {} ({}; try {})", who, what, why,
                    reviving ? "they are revived in place; an uncertain transfer remains pending"
                             : "tried again in a second while they are dead",
                    failures);
    };
    // A General_DropCrate in flight dies with its user, as every use does.
    views.drop_due.reset();
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = sink_.inventory(id);
    } catch (const std::exception& ex) {
        keep_trying("any crate", std::string("the inventory could not be read: ") + ex.what());
        return;
    }
    const bool on_back = inventory && inventory->equipment.contains(aoc::items::EquipSlot::CargoHold);
    // Where they died: the last move the server was sent, as the death's own
    // ClientSetLastDeathLocation names it; where they were last saved when
    // they never moved.
    const auto& where = dying.where;
    const auto fate = world::decide_death_crate(sink_.death_drops_crate(), on_back, where.has_value());
    switch (fate) {
    case world::DeathCrateFate::NoCrate:
        ledger.settled(dying.died_at);
        return;
    case world::DeathCrateFate::Off:
        ledger.settled(dying.died_at);
        spdlog::info("[Trade] {} dies with {} on their back: {}", who,
                     sink_.crate_label(inventory->equipment.at(aoc::items::EquipSlot::CargoHold)),
                     world::death_crate_reason(fate));
        return;
    case world::DeathCrateFate::NowhereKnown:
        keep_trying(sink_.crate_label(inventory->equipment.at(aoc::items::EquipSlot::CargoHold)),
                    std::string(world::death_crate_reason(fate)));
        return;
    case world::DeathCrateFate::Drop:
        break;
    }
    const auto crate = inventory->equipment.at(aoc::items::EquipSlot::CargoHold);
    // The floor where a drop of theirs would have put it, near their feet.
    const auto found = floor_landing(sink_, *where, dying.facing_deg);
    std::string why;
    const auto after = lay_down(id, who, dying.class_name, *inventory, found.landing, floor_via(found), why, true);
    if (!after) {
        keep_trying(sink_.crate_label(crate), why);
        return;
    }
    ledger.settled(dying.died_at);
}

}  // namespace aoc::net
