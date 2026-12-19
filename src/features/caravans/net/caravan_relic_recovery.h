#pragma once
// ============================================================================
//  features/caravans/net/caravan_relic_recovery.h
//
//  The recover-only road of ICaravanSink::deliver_relic_cargo (GameServer::deliver_caravan_relics): the read of the owner's stored vehicles that makes a wagon's copy of its crate store known and reopens the
//  owner's crate gate, and the Reliquaries refreshed after it. The ORDER is the rule, so it lives here with its steps handed in, where a test can drive it; the server only says what each step is.
//
//  The row is what a wagon's crates are laid from and it needs no Reliquary: a good vehicle read answers `healed` and never `unresolved`, with Reliquaries or without, and a Reliquary that cannot be
//  refreshed is told in the log and left as it was -- the database is the truth, and a later delivery is a transaction of its own. A failed vehicle read is the only unresolved answer (CaravanService
//  keeps asking every kSaveRetrySeconds); a wreck's crates wait for it (CaravanService::crates_down) and are never held by anything else.
// ============================================================================
#include "features/caravans/data/crate_store.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/net/caravan_service.h"

#include <functional>
#include <string>
#include <vector>

namespace aoc::net {

/// What the recovery does, one callable per step; the server binds them to its persistence and its Reliquaries, a test to its own.
struct CaravanRelicRecoverySteps {
    /// Reads the owner's vehicles from the database again and holds them as read (CharacterPersistence::reread_vehicles). False, or a throw, when they could not be read.
    std::function<bool()> read_vehicles;
    /// The wagon's crate store in what was read (CharacterPersistence::vehicle_crates); null when the owner has no such row.
    std::function<const CrateStore*()> vehicle_crates;
    /// Every vehicle of the owner in what was read, which the siblings of the wagon take before another cargo move.
    std::function<std::vector<StabledVehicle>()> vehicles;
    /// Reloads the Reliquaries and tells the nodes. Empty when the server has none.
    std::function<void()> refresh_reliquaries;
    /// Holds the owner's vehicles as not read after a read that failed (CharacterPersistence::mark_vehicle_crates_unread).
    std::function<void()> mark_vehicles_unread;
};

/// The recovery's answer for `character`: the vehicles are read FIRST and always; a good read answers `store`, `recovered_vehicles` and `healed`, and the Reliquaries are refreshed after it in a try of
/// their own (a throw there is one warning with the character and the error, nothing more). A failed read answers `unresolved` with `why`, marks the vehicles unread and leaves the Reliquaries alone.
CaravanRelicDelivery recover_relic_delivery(const std::string& character, const CaravanRelicRecoverySteps& steps);

}  // namespace aoc::net
