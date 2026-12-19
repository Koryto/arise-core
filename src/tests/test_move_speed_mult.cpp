// Tests for the MoveSpeedMult stat helpers and combined run speed scale.
#include "world/move_speed_mult.h"
#include "world/status_effects.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <vector>

using aoc::world::StatusEffect;
using aoc::world::combined_run_speed_scale;
using aoc::world::move_speed_mult_delta;
using aoc::world::move_speed_mult_scale;
using aoc::world::move_speed_mult_without_end;

namespace {

bool close(float a, float b) {
    return std::fabs(a - b) < 1e-6f;
}

}  // namespace

int main() {
    // Basic arithmetic: 1.0 + 0.5 gives 1.5, exact halves and whole numbers.
    assert(move_speed_mult_scale(1.0f, 0.5f) == 1.5f);
    assert(move_speed_mult_scale(1.0f, -0.5f) == 0.5f);
    assert(move_speed_mult_scale(1.0f, 0.0f) == 1.0f);
    assert(move_speed_mult_scale(0.0f, 0.0f) == 0.0f);
    assert(move_speed_mult_scale(2.0f, 1.0f) == 3.0f);

    // Comment citation (src/world/move_speed_mult.h:80-81): Tank_AncestralBolas_Snare's
    // -0.3 on a rank-zero creature's base of 1.05 gives 0.75 (three quarters speed).
    assert(close(move_speed_mult_scale(1.05f, -0.3f), 0.75f));

    // Comment citation (src/world/move_speed_mult.h:20-21): rank-two elite's base is 1.25.
    assert(move_speed_mult_scale(1.25f, 0.0f) == 1.25f);

    // A NaN or infinite base falls back to 1.0.
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    const float inf_val = std::numeric_limits<float>::infinity();
    assert(move_speed_mult_scale(nan_val, 0.5f) == 1.5f);
    assert(move_speed_mult_scale(inf_val, 0.5f) == 1.5f);
    assert(move_speed_mult_scale(-inf_val, 0.5f) == 1.5f);
    assert(move_speed_mult_scale(nan_val, 0.0f) == 1.0f);
    assert(move_speed_mult_scale(inf_val, 0.0f) == 1.0f);
    assert(move_speed_mult_scale(-inf_val, 0.0f) == 1.0f);

    // A NaN or infinite delta is ignored, leaving the base unchanged.
    assert(move_speed_mult_scale(1.0f, nan_val) == 1.0f);
    assert(move_speed_mult_scale(1.0f, inf_val) == 1.0f);
    assert(move_speed_mult_scale(1.0f, -inf_val) == 1.0f);
    assert(move_speed_mult_scale(2.5f, nan_val) == 2.5f);
    assert(move_speed_mult_scale(2.5f, inf_val) == 2.5f);
    assert(move_speed_mult_scale(2.5f, -inf_val) == 2.5f);

    // Both base and delta non-finite: base defaults to 1.0 and delta is ignored.
    assert(move_speed_mult_scale(nan_val, nan_val) == 1.0f);
    assert(move_speed_mult_scale(inf_val, inf_val) == 1.0f);

    // An absent low or high (std::nullopt) clamps nothing.
    assert(move_speed_mult_scale(1.0f, 0.5f, std::nullopt, std::nullopt) == 1.5f);
    assert(move_speed_mult_scale(0.2f, 0.0f, std::nullopt, std::nullopt) == 0.2f);
    assert(move_speed_mult_scale(5.0f, 0.0f, std::nullopt, std::nullopt) == 5.0f);

    // low bound raises a result below it and leaves one at or above it.
    assert(move_speed_mult_scale(1.0f, -0.5f, 0.8f, std::nullopt) == 0.8f);
    assert(move_speed_mult_scale(1.0f, 0.5f, 0.8f, std::nullopt) == 1.5f);
    assert(move_speed_mult_scale(0.8f, 0.0f, 0.8f, std::nullopt) == 0.8f);

    // high bound lowers a result above it and leaves one at or below it.
    assert(move_speed_mult_scale(1.0f, 0.5f, std::nullopt, 1.2f) == 1.2f);
    assert(move_speed_mult_scale(1.0f, -0.5f, std::nullopt, 1.2f) == 0.5f);
    assert(move_speed_mult_scale(1.2f, 0.0f, std::nullopt, 1.2f) == 1.2f);

    // Both bounds together clamp within [low, high].
    assert(move_speed_mult_scale(1.0f, -0.8f, 0.5f, 1.5f) == 0.5f);
    assert(move_speed_mult_scale(1.0f, 0.8f, 0.5f, 1.5f) == 1.5f);
    assert(move_speed_mult_scale(1.0f, 0.0f, 0.5f, 1.5f) == 1.0f);

    // With low greater than high, the code applies low first (max) then high second (min), giving high.
    assert(move_speed_mult_scale(0.5f, 0.0f, 2.0f, 1.0f) == 1.0f);
    assert(move_speed_mult_scale(1.5f, 0.0f, 2.0f, 1.0f) == 1.0f);
    assert(move_speed_mult_scale(3.0f, 0.0f, 2.0f, 1.0f) == 1.0f);

    const auto zero_time = std::chrono::steady_clock::time_point{};
    const auto now = zero_time + std::chrono::seconds(1000);

    // An empty list yields a delta of 0.
    const std::vector<StatusEffect> no_effects;
    assert(move_speed_mult_delta(no_effects, now) == 0.0f);

    // An effect whose expires is the zero time point is skipped.
    StatusEffect endless_effect;
    endless_effect.expires = zero_time;
    endless_effect.moved = {{"MoveSpeedMult", 0.5f}};
    assert(move_speed_mult_delta({endless_effect}, now) == 0.0f);

    // An effect with expires <= now is skipped; expires == now is skipped, expires == now + 1s is counted.
    StatusEffect expired_now;
    expired_now.expires = now;
    expired_now.moved = {{"MoveSpeedMult", 0.5f}};
    assert(move_speed_mult_delta({expired_now}, now) == 0.0f);

    StatusEffect expired_past;
    expired_past.expires = now - std::chrono::seconds(1);
    expired_past.moved = {{"MoveSpeedMult", 0.5f}};
    assert(move_speed_mult_delta({expired_past}, now) == 0.0f);

    StatusEffect live_one_sec;
    live_one_sec.expires = now + std::chrono::seconds(1);
    live_one_sec.moved = {{"MoveSpeedMult", 0.5f}};
    assert(move_speed_mult_delta({live_one_sec}, now) == 0.5f);

    // A live effect adds every MoveSpeedMult entry of moved and ignores entries for other stats.
    StatusEffect multi_stat_effect;
    multi_stat_effect.expires = now + std::chrono::seconds(5);
    multi_stat_effect.moved = {
        {"MoveSpeedMult", 0.25f},
        {"PhysicalMitigation", 0.5f},
        {"MoveSpeedMult", 0.25f},
        {"MoveSpeed", 100.0f},
        {"AttackSpeed", -0.1f}
    };
    assert(move_speed_mult_delta({multi_stat_effect}, now) == 0.5f);

    // Several live effects sum their MoveSpeedMult entries, ignoring dead and endless ones.
    StatusEffect live_slow;
    live_slow.expires = now + std::chrono::seconds(3);
    live_slow.moved = {{"MoveSpeedMult", -0.25f}};

    StatusEffect other_only;
    other_only.expires = now + std::chrono::seconds(4);
    other_only.moved = {{"Health", 50.0f}};

    assert(move_speed_mult_delta({live_one_sec, live_slow}, now) == 0.25f);
    assert(move_speed_mult_delta({live_one_sec, live_slow, other_only, endless_effect, expired_now}, now) == 0.25f);

    // move_speed_mult_without_end is true only when expires is zero AND moved has a MoveSpeedMult entry.
    // Comment citation (src/world/move_speed_mult.h:55-57): Mage_MagmaField_Slow (-0.6, no duration)
    // and Vehicle_Naval_Anchor's Anchored (-5.0, the same shape).
    StatusEffect magma_field_slow;
    magma_field_slow.expires = zero_time;
    magma_field_slow.moved = {{"MoveSpeedMult", -0.6f}};
    assert(move_speed_mult_without_end(magma_field_slow));

    StatusEffect naval_anchor;
    naval_anchor.expires = zero_time;
    naval_anchor.moved = {{"Weight", 100.0f}, {"MoveSpeedMult", -5.0f}};
    assert(move_speed_mult_without_end(naval_anchor));

    // move_speed_mult_without_end is false when expires is set (future, now, or past), even with MoveSpeedMult.
    StatusEffect timed_slow = magma_field_slow;
    timed_slow.expires = now + std::chrono::seconds(2);
    assert(!move_speed_mult_without_end(timed_slow));

    timed_slow.expires = now;
    assert(!move_speed_mult_without_end(timed_slow));

    timed_slow.expires = now - std::chrono::seconds(2);
    assert(!move_speed_mult_without_end(timed_slow));

    // move_speed_mult_without_end is false when there is no MoveSpeedMult entry (empty or other stats).
    StatusEffect endless_no_mods;
    endless_no_mods.expires = zero_time;
    assert(!move_speed_mult_without_end(endless_no_mods));

    StatusEffect endless_other_stats;
    endless_other_stats.expires = zero_time;
    endless_other_stats.moved = {{"MoveSpeed", 0.5f}, {"PhysicalMitigation", -0.1f}};
    assert(!move_speed_mult_without_end(endless_other_stats));

    // Product scaling: 2 * 0.5 = 1, 0 * anything = 0.
    assert(combined_run_speed_scale(2.0f, 0.5f) == 1.0f);
    assert(combined_run_speed_scale(0.0f, 1.5f) == 0.0f);
    assert(combined_run_speed_scale(1.5f, 0.0f) == 0.0f);
    assert(combined_run_speed_scale(0.0f, 0.0f) == 0.0f);

    // Symmetry: combined_run_speed_scale(a, b) == combined_run_speed_scale(b, a).
    assert(combined_run_speed_scale(2.0f, 0.5f) == combined_run_speed_scale(0.5f, 2.0f));
    assert(combined_run_speed_scale(0.0f, 1.5f) == combined_run_speed_scale(1.5f, 0.0f));
    assert(combined_run_speed_scale(0.75f, 1.05f) == combined_run_speed_scale(1.05f, 0.75f));
    assert(close(combined_run_speed_scale(0.75f, 1.05f), 0.7875f));

    std::cout << "move_speed_mult: all checks passed\n";
    return 0;
}
