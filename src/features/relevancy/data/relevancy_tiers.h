#pragma once
// How far each connection is shown other players and creatures, stepped down while the combat loop runs over its
// budget and back up once it has room again: retail's ServerLoadBalancingSubsystem and ServerPerformanceSettings
// (docs/world-partition-and-relevancy.md). Pure: GameServer feeds it each pass's time and applies the radii.
#include <cstdint>

namespace aoc::relevancy {

/// Retail's tiers, lightest first. Unrestrained sets no radius of its own (this server's world.json radius stands).
enum class Tier : uint8_t { Unrestrained, Balanced, Performance, UltraPerformance };

/// What a tier shows: another player within `player_cm`, a creature within `character_cm`; 0 sets none.
struct Radii {
    double player_cm = 0;
    double character_cm = 0;
};

/// PlayerNetRelevancyRadius per tier (retail's DefaultServerPerformance.ini), applied equally to players and NPCs
/// so creatures do not pop in or vanish closer than players.
inline Radii radii_of(Tier tier) {
    switch (tier) {
        case Tier::Unrestrained: return {0, 0};
        case Tier::Balanced: return {11000, 11000};
        case Tier::Performance: return {8000, 8000};
        case Tier::UltraPerformance: return {6000, 6000};
    }
    return {0, 0};
}

inline const char* name_of(Tier tier) {
    switch (tier) {
        case Tier::Unrestrained: return "Unrestrained";
        case Tier::Balanced: return "Balanced";
        case Tier::Performance: return "Performance";
        case Tier::UltraPerformance: return "UltraPerformance";
    }
    return "?";
}

/// When to step. Retail steps down under 10 fps and up over 18 on its 30 Hz server; this one holds 60 Hz only while a
/// pass takes at most about 8 ms (the loop rests half a tick after each, util/tick_schedule.h), so it steps down when
/// a window's passes average over that and up when they average under half of it. Each step waits for the one before
/// to settle: a radius change opens or closes a crowd's worth of actors at once.
struct Rules {
    double down_ms = 8.0;
    double up_ms = 4.0;
    double window_s = 2.0;
    double down_wait_s = 10.0;
    double up_wait_s = 30.0;
    Tier lightest = Tier::Balanced;   // never stepped up past this
};

class TierSwitch {
public:
    explicit TierSwitch(Rules rules = {}) : rules_(rules), tier_(rules.lightest) {}

    Tier tier() const { return tier_; }
    Radii radii() const { return radii_of(tier_); }
    /// The mean pass of the window that decided the last step, for the log.
    double last_mean_ms() const { return last_mean_ms_; }

    /// One pass of `pass_ms`, ended at `now_s` (any steady clock in seconds). True when the tier changed with it.
    bool pass(double pass_ms, double now_s) {
        if (window_count_ == 0) window_start_s_ = now_s;
        window_sum_ms_ += pass_ms;
        ++window_count_;
        if (now_s - window_start_s_ < rules_.window_s) return false;
        const double mean = window_sum_ms_ / window_count_;
        window_sum_ms_ = 0;
        window_count_ = 0;
        const bool settled_down = now_s - changed_s_ >= rules_.down_wait_s;
        const bool settled_up = now_s - changed_s_ >= rules_.up_wait_s;
        if (mean > rules_.down_ms && tier_ != Tier::UltraPerformance && settled_down) {
            tier_ = static_cast<Tier>(static_cast<uint8_t>(tier_) + 1);
        } else if (mean < rules_.up_ms && tier_ != rules_.lightest && settled_up) {
            tier_ = static_cast<Tier>(static_cast<uint8_t>(tier_) - 1);
        } else {
            return false;
        }
        changed_s_ = now_s;
        last_mean_ms_ = mean;
        return true;
    }

private:
    Rules rules_;
    Tier tier_;
    double window_start_s_ = 0, window_sum_ms_ = 0;
    uint32_t window_count_ = 0;
    double changed_s_ = -1e18;   // no step yet: the first may come at once
    double last_mean_ms_ = 0;
};

}  // namespace aoc::relevancy
