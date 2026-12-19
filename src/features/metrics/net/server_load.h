// What the combat loop costs on a dev server, for the dev tools' status file (`server_status.json`, its "load" block,
// once a second; devtools/dev_tools.h `IDevToolsHost::server_load`): where each pass's time goes, part by part
// (`TickProfile`), and how many creatures stand in each tier the attack pass treats differently (`CreatureTally`).
//
// `GameServer` keeps one `ServerLoad` and marks its combat loop's parts with `lap`. Every lap is added to
// `g_metrics.tick_part_ns` (arise_tick_part_seconds_total), on every server: one clock read per part and pass; the
// work between two passes is counted there too, with `between`. The window of passes (`TickProfile`) is kept only
// where the dev tools run, switched on with `enable`. It only measures: nothing here changes what the server does.
// Tests: test_tick_profile.
#pragma once

#include "features/metrics/data/tick_profile.h"

#include <array>
#include <chrono>
#include <string>
#include <cstddef>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::metrics {

/// The creatures by tier, as the attack pass (`GameServer::tick_npc_attacks`) treats them: `combat` holds a grudge
/// (looked at every tick), `returning` walks home or to its leash point, `walking` walks for anything else, `idle` is
/// one the notice scan asks every eighth tick whether it notices anybody (`GameServer::npc_scan_candidates`,
/// `activity.near_players_only`), and the rest of the living are asleep: nobody is within their senses, so the scan
/// passes them by. `population` is the actors the population stood up (`arise_npc_actors`).
struct CreatureTiers {
    size_t total = 0, alive = 0, dead = 0, idle = 0, combat = 0, returning = 0, walking = 0, population = 0;
    size_t asleep() const { return alive - idle - combat - returning - walking; }
};

/// Counts creatures into their tiers, one `add` each; `scanned` is whether the notice scan asks it.
class CreatureTally {
public:
    enum class Walk { None, Walking, Returning };
    void add(bool alive, bool fighting, Walk walk, bool scanned);
    const CreatureTiers& tiers() const { return tiers_; }

private:
    CreatureTiers tiers_;
};

class ServerLoad {
public:
    using Clock = TickProfile::Clock;

    void enable(bool on) { profile_.enable(on); }
    bool enabled() const { return profile_.enabled(); }

    /// A combat pass starts at `now`.
    void begin(Clock::time_point now) {
        last_ = start_ = now;
        pass_ns_.fill(0);
        profile_.begin(now);
    }
    /// A pass longer than this is a spike: `end` logs it with the parts it went to, on every server (not only where
    /// the dev tools run), at most once every `kSpikeLogEvery`, the ones in between counted into the next line.
    static constexpr std::chrono::milliseconds kSpikeMs{150};
    static constexpr std::chrono::seconds kSpikeLogEvery{10};
    /// A pass longer than the tick costs one (util/tick_schedule.h). `end` adds such a pass's parts to
    /// `g_metrics.tick_slow_part_ns` (arise_tick_slow_part_seconds_total), on every server: live has no window of
    /// passes, and the totals by part cannot say what the one pass in twenty that runs long is made of. The bound is
    /// the tick histogram's 0.016, so `arise_tick_seconds_count - arise_tick_seconds_bucket{le="0.016"}` counts them.
    static constexpr std::chrono::milliseconds kSlowPass{16};
    /// What the last spike line said ("" before any): for the tests.
    const std::string& last_spike() const { return last_spike_; }
    /// The pass's own clock, for a test that drives it: `end` reads `now` from here when given.
    void end(Clock::time_point now);
    /// The time since the last lap went to `part`.
    void lap(TickPart part);
    /// The pass is over.
    void end();
    /// The time since `since` went to `part`, outside any pass (the rest between two, `TickPart::Inbound` and
    /// `Upkeep`): counted in arise_tick_part_seconds_total only, not in a pass or its spike line. Returns now, for the
    /// next part's `since`.
    static Clock::time_point between(TickPart part, Clock::time_point since);
    const TickProfile& profile() const { return profile_; }

    /// The status file's "load" block: the passes in the window and the tick they run on (`ticks`, `tick_ms`), the
    /// whole pass's spread (`tick`: p50 / p95 / max / mean in ms) and each part's (`parts`), the creatures by tier
    /// (`creatures`), and a `warning` when the p95 pass works more than half the tick (null otherwise).
    nlohmann::json json(Clock::duration tick, const CreatureTiers& creatures) const;

private:
    TickProfile profile_;
    Clock::time_point last_{};   // the pass's start or its last lap
    Clock::time_point start_{};  // the pass's start
    std::array<int64_t, kTickParts> pass_ns_{};   // this pass, part by part
    Clock::time_point spike_logged_{};
    size_t spikes_unlogged_ = 0;
    std::string last_spike_;
};

}  // namespace aoc::metrics
