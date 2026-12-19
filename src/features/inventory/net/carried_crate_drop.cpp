#include "features/inventory/net/carried_crate_drop.h"
#include "world/death_crate_ledger.h"

#include <exception>
#include <limits>
#include <utility>
#include <vector>

namespace aoc::net {

CarriedCrateDropResult CarriedCrateDrop::begin(const CarriedCrateDropRequest& request,
                                              const aoc::items::InventorySnapshot& before, TimePoint now) {
    if (auto existing = pending_.find(request.owner_id); existing != pending_.end()) {
        if (request.guid_key != existing->second.request.guid_key) release(request);
        return retry(request.owner_id, now);
    }
    const auto carried = before.equipment.find(aoc::items::EquipSlot::CargoHold);
    if (!request.item.creation || !request.allocation.is_valid() || before.owner_id != request.owner_id ||
        before.class_name != request.class_name || carried == before.equipment.end() ||
        carried->second != request.item || before.revision == std::numeric_limits<uint64_t>::max()) {
        release(request);
        return {CarriedCrateDropResult::State::StillCarried, std::nullopt,
                "the carried crate does not match the inventory before the drop"};
    }
    PendingIterator transfer;
    try {
        auto expected = before;
        expected.equipment.erase(aoc::items::EquipSlot::CargoHold);
        ++expected.revision;
        // Both copies and the map entry exist before removal touches persistence.
        transfer = pending_.emplace(request.owner_id,
            Pending{request, before, std::move(expected), now}).first;
    } catch (...) {
        release(request);
        throw;
    }
    CarriedCrateRemoval removal;
    {
        // Even allocating the failure reason can throw. Pin writes on unwind,
        // as well as when the removal supplies a normal result.
        struct FinishRemoval {
            bool& removing;
            ~FinishRemoval() { removing = false; }
        } finish{transfer->second.removing};
        try {
            removal = sink_.remove_carried(transfer->second.request);
        } catch (const std::exception& failure) {
            removal.outcome_unknown = true;
            removal.why = failure.what();
        } catch (...) {
            removal.outcome_unknown = true;
            removal.why = "the removal returned no definite outcome";
        }
    }
    if (removal.after) return publish(transfer, std::move(*removal.after), now);
    if (!removal.outcome_unknown) return still_carried(transfer, std::move(removal.why), removal.stale);
    return retry(request.owner_id, now);
}

CarriedCrateDropResult CarriedCrateDrop::retry(const std::string& owner_id, TimePoint now) {
    const auto transfer = pending_.find(owner_id);
    if (transfer == pending_.end()) return {};
    CarriedCrateRead read;
    try {
        read = sink_.reread_carried(transfer->second.request);
    } catch (const std::exception& failure) {
        return unresolved(transfer, now, std::string("the drop outcome could not be read: ") + failure.what());
    } catch (...) {
        return unresolved(transfer, now, "the drop outcome could not be read");
    }
    if (!read.inventory)
        return unresolved(transfer, now, "the inventory is not yet known");
    // An unchanged original proves no commit without a memory-only owner's
    // missing durable registry. A contradictory registry remains unresolved.
    if (*read.inventory == transfer->second.before &&
        (!read.instance_registered || *read.instance_registered))
        return still_carried(transfer, "the removal did not commit; the crate is still on the back", true);
    if (!read.instance_registered)
        return unresolved(transfer, now, "the crate ownership is not yet known");
    // A missing item by itself is not evidence of this removal: another writer
    // may have transferred it. Both reads describe one authoritative snapshot.
    // After the removal the crate is registered nowhere (a memory-only owner's
    // removal wrote no row), or by its own ground row (a durable removal wrote
    // it in the same transaction, and the row's insert registers the crate:
    // migration 190). A registration anywhere else is another writer's.
    const bool committed_here = !*read.instance_registered || read.registered_by_ground_row;
    if (*read.inventory == transfer->second.expected && committed_here)
        return publish(transfer, std::move(*read.inventory), now);
    return unresolved(transfer, now, "the stored inventory or crate ownership differs from this drop");
}

bool CarriedCrateDrop::writes_blocked(const std::string& owner_id) const {
    const auto transfer = pending_.find(owner_id);
    return transfer != pending_.end() && !transfer->second.removing;
}

CarriedCrateDropResult CarriedCrateDrop::publish(PendingIterator transfer,
                                                aoc::items::InventorySnapshot after, TimePoint now) {
    // Everything that allocates is staged before insertion: moving a snapshot's
    // maps allocates on MSVC. From a confirmed insertion to the cleared pending
    // entry nothing may throw, or a later retry would insert the crate again.
    // One named result on every path, so it is returned in place.
    CarriedCrateDropResult result{CarriedCrateDropResult::State::Dropped, std::move(after), {}};
    bool published = false;
    try {
        published = sink_.publish_ground(transfer->second.request);
    } catch (const std::exception& failure) {
        result.why = std::string("the ground crate could not be published: ") + failure.what();
    } catch (...) {
        result.why = "the ground crate could not be published";
    }
    if (!published) {
        if (result.why.empty()) result.why = "the ground crate could not be published";
        return unresolved(transfer, now, std::move(result.why));
    }
    // Node extraction moves nothing; the node is destroyed after notification.
    const auto confirmed = pending_.extract(transfer);
    // Insertion owns the allocation now. A notification/log failure must never
    // cause another insertion of this original crate on a later death or tick.
    try {
        sink_.notify_published(confirmed.mapped().request, confirmed.mapped().before, *result.after);
    } catch (...) {
        // The sink arranges the ordinary equipment restore on its next heartbeat.
    }
    return result;
}

CarriedCrateDropResult CarriedCrateDrop::unresolved(PendingIterator transfer, TimePoint now, std::string why) {
    // The existing death retry cadence, also used for a transfer whose carrier
    // has revived or disconnected. This is a server retry policy, not item data.
    transfer->second.next_retry = now + aoc::world::kDeathCrateRetry;
    return {CarriedCrateDropResult::State::Unresolved, std::nullopt, std::move(why)};
}

CarriedCrateDropResult CarriedCrateDrop::still_carried(PendingIterator transfer, std::string why,
                                                      bool try_again) {
    release(transfer->second.request);
    pending_.erase(transfer);
    return {CarriedCrateDropResult::State::StillCarried, std::nullopt, std::move(why), try_again};
}

void CarriedCrateDrop::release(const CarriedCrateDropRequest& request) noexcept {
    try { sink_.release_allocation(request); } catch (...) { /* no stored ownership changes */ }
}

void CarriedCrateDrop::tick(TimePoint now) {
    std::vector<std::string> due;
    due.reserve(pending_.size());
    for (const auto& [owner, transfer] : pending_)
        if (now >= transfer.next_retry) due.push_back(owner);
    for (const auto& owner : due) retry(owner, now);
}

}  // namespace aoc::net
