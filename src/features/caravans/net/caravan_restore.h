#pragma once
// ============================================================================
//  features/caravans/net/caravan_restore.h
//
//  The restart's restore of the vehicles that stand in the world (docs/caravans.md M7.4 slice 4 "as built"; the reviewer review CR4a of the caravans, finding 5): the wagons that were Active and the deployables that
//  were placed come back where they were (docs/caravans-master.md C.8). Reading those rows is the database's, and a read that failed at start used to be logged and forgotten -- the server went on without a
//  single caravan until the next restart, and a placed deployable never reached its birth. The restore now stays PENDING until a read has answered once: the first try is `begin()`'s (at start, before any
//  client can connect), the next ones the combat loop's `tick`, every `kRetrySeconds` of the steady clock, each failure logged at error level; once the read has answered it never runs again.
//
//  Like every component of this kind, what the server alone can do is the sink's (ICaravanRestoreSink, which GameServer implements with a thin relay): the read of the rows and the two components that stand
//  the vehicles up, whose own `restore` entries are idempotent per vehicle, so that a restore that comes late stands what is missing and nothing twice. Every call holds the server's client lock.
// ============================================================================
#include "features/caravans/data/stabled_vehicle.h"

#include <chrono>
#include <cstddef>
#include <vector>

namespace aoc::net {

class ICaravanRestoreSink {
public:
    virtual ~ICaravanRestoreSink() = default;
    /// Every vehicle that stands in the world, read from the database (CharacterPersistence::world_vehicles). Throws when the read fails.
    virtual std::vector<WorldVehicle> world_vehicles() = 0;
    /// The Active wagons of `world` stand again (CaravanService::restore): how many stood.
    virtual size_t stand_wagons(const std::vector<WorldVehicle>& world) = 0;
    /// The placed deployables of `world` stand again, to be born when they are due (CaravanDeploy::restore): how many stood.
    virtual size_t stand_piles(const std::vector<WorldVehicle>& world) = 0;
};

class CaravanRestore {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    /// How often a read that failed is tried again, in seconds of the steady clock.
    static constexpr double kRetrySeconds = 5.0;

    explicit CaravanRestore(ICaravanRestoreSink& sink) : sink_(sink) {}

    /// The first try, at start: reads the world's vehicles and stands them. True when it did; false leaves the restore pending, for `tick` to try again.
    bool begin(TimePoint now = std::chrono::steady_clock::now());

    /// Every call of the combat loop: when the restore is pending and its next try is due, tries again. Nothing once the read has answered, and nothing before `begin`.
    void tick(TimePoint now = std::chrono::steady_clock::now());

    /// Whether a restore was begun and no read has answered yet. (The tests' view: no production code calls it.)
    bool pending() const { return pending_; }
    /// How many reads were tried. (The tests' view: no production code calls it.)
    size_t attempts() const { return attempts_; }

private:
    bool attempt(TimePoint now);

    ICaravanRestoreSink& sink_;
    bool pending_ = false;
    size_t attempts_ = 0;
    TimePoint retry_at_{};
};

}  // namespace aoc::net
