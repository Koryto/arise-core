// ============================================================================
//  features/caravans/net/wagon_cargo_drop.cpp -- see wagon_cargo_drop.h.
// ============================================================================
#include "features/caravans/net/wagon_cargo_drop.h"

#include <exception>
#include <utility>

namespace aoc::net {

bool WagonCargoDrop::has(const std::vector<Down>& down, const std::string& crate) {
    for (const auto& laid : down)
        if (laid.crate == crate) return true;
    return false;
}

bool WagonCargoDrop::forget(const std::string& vehicle_guid) { return down_.erase(vehicle_guid) > 0; }

WagonCargoDrop::Result WagonCargoDrop::drop(const WagonCargo& wagon) {
    Result out;
    if (wagon.character.empty()) {
        out.why = "the wagon's owner has no character id";
        return out;
    }
    std::vector<Down>& down = down_[wagon.vehicle_guid];
    // An earlier try laid crates and its transaction never settled: those crates are the ground's now, and a try goes on from there.
    const bool undecided = !down.empty();
    out.kept = down.size();

    // 1. Every crate aboard that no earlier try laid goes onto the ground FIRST. Anything that fails here -- a crate that cannot be laid, or a throw -- stops before the transaction, which would delete that crate's row.
    std::vector<Down> laid;
    std::string failure;
    try {
        for (size_t slot = 0; slot < wagon.aboard.slots.size() && failure.empty(); ++slot) {
            const auto& crate = wagon.aboard.slots[slot];
            if (!crate || has(down, crate->id)) continue;
            std::string why;
            const auto serial = sink_.lay(wagon, slot, why);
            if (!serial)
                failure = "the crate " + crate->id + " in slot " + std::to_string(slot + 1) + " could not be laid on the ground: " + why;
            else
                laid.push_back(Down{crate->id, *serial});
        }
    } catch (const std::exception& ex) {
        failure = std::string("laying the crates on the ground failed: ") + ex.what();
    } catch (...) {
        failure = "laying the crates on the ground failed";
    }
    if (!failure.empty()) {
        // Nothing is committed. The crates THIS call laid come off again, so none is on the ground and in its row at once; an earlier try's are not touched, as their commit is still unknown.
        for (const auto& crate : laid) sink_.lift(crate.serial, "the wagon's crates could not all be laid down; each stays in its row");
        out.lifted = laid.size();
        out.why = std::move(failure);
        out.end = undecided ? End::Retry : End::Refused;
        if (!undecided) down_.erase(wagon.vehicle_guid);
        return out;
    }
    down.insert(down.end(), laid.begin(), laid.end());
    out.laid = laid.size();

    // 2. The one transaction. An exception out of it is an unknown outcome too (it never throws for a failure of the transaction): the crates stay down and it is asked again.
    CommitOutcome outcome;
    out.transaction_ran = true;
    try {
        outcome = sink_.destroy(wagon);
    } catch (const std::exception& ex) {
        outcome = CommitOutcome{};
        outcome.unresolved = true;
        outcome.why = std::string("the transaction threw: ") + ex.what();
    } catch (...) {
        outcome = CommitOutcome{};
        outcome.unresolved = true;
        outcome.why = "the transaction threw";
    }
    out.outcome = outcome;
    out.why = outcome.why;

    if (outcome.done || (outcome.healed && outcome.why == kVehicleGone)) {
        // The row is Destroyed with no crate in any row, or it is gone with its crates: what lies on the ground is the only copy.
        out.end = End::Done;
        out.why.clear();
        down_.erase(wagon.vehicle_guid);
    } else if (outcome.healed || outcome.unresolved) {
        // Unknown: the row is still Active (a retry is allowed) or may be Destroyed already (a retry answers done). The crates stay down and the list of them stays.
        out.end = End::Retry;
    } else if (outcome.refused) {
        // The store's definite no: every crate is still in its row, so none may lie on the ground. No try will change it.
        for (const auto& crate : down) sink_.lift(crate.serial, "the wagon's destruction was refused; each crate stays in its row");
        out.lifted += down.size();
        out.end = End::Refused;
        down_.erase(wagon.vehicle_guid);
    } else if (undecided) {
        // The server rolled THIS transaction back, but an earlier try of this vehicle ended in doubt: its commit may have landed, and then the ground holds the only copy of the crates that try laid. Nothing is lifted; a Destroyed
        // row answers `done` to the next try, and a row that is still Active gets the whole destruction again.
        out.end = End::Retry;
    } else {
        // The server rolled the transaction back (a deadlock, a full disk): nothing was stored and every crate is still in its row, so none may lie on the ground -- but the answer is not final. The list ends here, and the next
        // try lays the crates anew: each is in one place at any moment, the row's.
        for (const auto& crate : down) sink_.lift(crate.serial, "the wagon's destruction was rolled back; each crate stays in its row until the next try");
        out.lifted += down.size();
        out.end = End::RolledBack;
        down_.erase(wagon.vehicle_guid);
    }
    return out;
}

}  // namespace aoc::net
