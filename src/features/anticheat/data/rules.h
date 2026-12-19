#pragma once
// The anticheat rules that are arithmetic and nothing else: a budget of calls, a distance, an aim, a timing, a
// truth table. Pure -- no clock, no state beyond the bucket -- so each is tested at its boundary
// (src/tests/test_anticheat_rules.cpp). What they are tuned to is anticheat_tuning.h; where each is applied is
// docs/anticheat.md.
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace aoc::anticheat {

using Position = std::array<double, 3>;

/// A budget of `burst` calls that refills at `rate` per second; the shape of handshake_service.h's Bucket/take, with the
/// rate and burst given by the caller so that one config drives every bucket. The first call finds the bucket full.
struct TokenBucket {
    bool take(double now_s, double rate, double burst) {
        if (!started_) {
            started_ = true;
            tokens_ = burst;
            last_ = now_s;
        }
        const double elapsed = now_s - last_;
        if (elapsed > 0) {
            tokens_ = std::min(burst, tokens_ + elapsed * rate);
            last_ = now_s;
        }
        if (tokens_ < 1) return false;
        tokens_ -= 1;
        return true;
    }

private:
    bool started_ = false;
    double tokens_ = 0;
    double last_ = 0;
};

/// Is the pawn within `cm` (3D) of `target`? A pawn whose position is not known is within reach of nothing.
inline bool within_reach(const std::optional<Position>& from, const Position& target, double cm) {
    if (!from) return false;
    const double dx = (*from)[0] - target[0], dy = (*from)[1] - target[1], dz = (*from)[2] - target[2];
    return dx * dx + dy * dy + dz * dz <= cm * cm;
}

/// Is the aim point within `limit_cm` of the caster, horizontally, and no farther above or below than `vertical_slack_cm`
/// beyond it? A caster whose position is not known aims at nothing in reach.
inline bool aim_in_reach(const std::optional<Position>& from, const Position& aim, double limit_cm, double vertical_slack_cm) {
    if (!from) return false;
    const double horizontal = std::hypot(aim[0] - (*from)[0], aim[1] - (*from)[1]);
    const double vertical = std::max(0.0, std::abs(aim[2] - (*from)[2]) - vertical_slack_cm);
    return std::hypot(horizontal, vertical) <= limit_cm;
}

/// The height between two bodies' floors, cm: each z less its own standing height (a creature's z is its capsule's centre, a player's is 98 above
/// their floor), as retail's `UCombatHelper::IsWithinReach` measures it (protocol notes). On flat ground it is 0 whatever the
/// two bodies' sizes, which the difference of the z values is not: a 600 cm half-height totem tree stands 504 cm higher than the player at its foot.
inline double floor_gap_cm(double player_z, double player_standing_cm, double target_z, double target_standing_cm) {
    return std::abs((player_z - player_standing_cm) - (target_z - target_standing_cm));
}

/// A melee ability's height rule: the floors may differ by the volume's own vertical reach and the slack (the floors are estimates).
inline bool melee_height_ok(double gap_cm, double volume_vertical_reach_cm, double slack_cm) {
    return gap_cm <= volume_vertical_reach_cm + slack_cm;
}

/// A ranged ability's range counts the height beyond the slack too: the distance the range is compared with.
inline double ranged_distance_cm(double flat_distance_cm, double gap_cm, double slack_cm) {
    return std::hypot(flat_distance_cm, std::max(0.0, gap_cm - slack_cm));
}

/// May a Respawn (143) revive the player in place? Only when the death's offer of Emberspring locations went out empty
/// (docs/moving-a-player.md:1035-1041: "revived in place once the window's own 143 finds nothing announced") or after the
/// `revive_s` timer (30 s, "(after 30 seconds down)", same document). Otherwise it is a client asking for a revive
/// that the death's own rules have not granted.
inline bool revive_in_place_allowed(bool offered_nothing, double s_down, double revive_s) {
    return offered_nothing || s_down >= revive_s;
}

}  // namespace aoc::anticheat
