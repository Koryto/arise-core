#pragma once
// A connection's confirmed uses and projectile launches, for activation
// requirements: `Ranger_Dash` asks when its caster last fired and which
// ability they used last and are using now (docs/open-defects.md,
// "`Ranger_Dash`'s activation requirement"). Owned by ClientState and read
// under the client's lock.
#include "abilities/timing_catalog.h"

#include <chrono>
#include <cstdint>
#include <vector>

namespace aoc::abilities {

class AbilityHistory {
public:
    using Clock = std::chrono::steady_clock;

    /// A confirmed use: it becomes the last ability and the one in use from
    /// `start` until `free_at` (or while `held`), and its montage's fire
    /// notifies are remembered as launches at their own moments.
    void confirm(uint64_t ability, Clock::time_point start, Clock::time_point free_at,
                 const AbilityTiming* timing, int animation, double rate, double resume, bool held);
    /// Counts every launch whose moment has come.
    void advance(Clock::time_point now);
    /// A use that ended: nothing more of it launches, and it is no longer in use.
    void end(uint64_t ability, Clock::time_point now);
    /// The caster died: no use is running and nothing still to come launches.
    void cancel();
    /// A use whose cast a progress modifier moved (Divine Infusion completes
    /// the running cast, abilities/cast_progress.h): the rest of it moves
    /// `by` on the wall clock -- the time it stays in use, and its launches
    /// still to come, none of them into the past of `now`.
    void shift(uint64_t ability, Clock::duration by, Clock::time_point now);
    void reset() { *this = AbilityHistory{}; }

    /// The ability in use at `now`, 0 when none.
    uint64_t using_ability(Clock::time_point now) const;
    /// The last confirmed ability, 0 when none yet.
    uint64_t last_ability() const { return last_; }
    /// Seconds from the caster's last launch to `now`: infinity when they
    /// have not fired, which no "fired within a second" test passes.
    double seconds_since_projectile_fire(Clock::time_point now) const;

private:
    struct Launch { uint64_t ability; Clock::time_point at; };
    std::vector<Launch> launches_;
    uint64_t last_ = 0, current_ = 0;
    Clock::time_point start_{}, end_{};
    bool held_ = false;
    bool fired_ = false;
    Clock::time_point last_fire_{};
};

}  // namespace aoc::abilities
