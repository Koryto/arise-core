#include "abilities/npc_swing_motion_policy.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <string>

namespace aoc::abilities {
namespace {

std::string to_lower_ascii(std::string_view text) {
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower;
}

}  // namespace

bool NpcSwingMotionPolicy::has_gap_closing_motion_name(std::string_view ability_name) noexcept {
    if (NpcAttackCatalog::charge_marked(ability_name)) return true;
    const std::string lower = to_lower_ascii(ability_name);
    for (const char* mark : {"ravage", "barrage", "divebomb",
                             "pounce", "mushroommissile", "slashingswirl",
                             "etherealshift", "spincharge"}) {
        if (lower.find(mark) != std::string::npos) return true;
    }
    if (lower.find("headbutt") != std::string::npos && lower.find("stationary") == std::string::npos) {
        return true;
    }
    return false;
}

bool NpcSwingMotionPolicy::is_gap_closing_travel(const world::NpcPlanOption* option,
                                                 const NpcSwing& swing,
                                                 double flight_seconds,
                                                 double volume_slack_cm) noexcept {
    if (swing.charges) return true;
    if (flight_seconds != 0.0 || !option || !swing.reach_from_record || !(swing.reach_cm > 0.0)) {
        return false;
    }
    const double threshold = swing.reach_cm + volume_slack_cm;
    if (option->beyond_cm && threshold < *option->beyond_cm) return true;
    if (has_gap_closing_motion_name(swing.ability) && (!option->within_cm || threshold < *option->within_cm)) {
        return true;
    }
    // Root-motion rush bashes (`BanditCaptain_Bash`, 900 cm gate vs 250 cm box,
    // `FX_BashAndSlash_Rush`, `bEnableRootMotion = true`) travel across the gap
    // while non-root-motion stationary bashes stay excluded.
    if (swing.root_motion_montage && option->within_cm && threshold < *option->within_cm &&
        to_lower_ascii(swing.ability).find("bash") != std::string::npos) {
        return true;
    }
    // Banded root-motion gap-closers (`ElderDragon_Fire_ClawStrike_RM_L/R`:
    // within_cm = 950, beyond_cm = 425, root_motion_montage = true) drive
    // gap-closing travel across their ranged band when the swing's volume reach
    // does not cover it.
    if (swing.root_motion_montage && option->within_cm && option->beyond_cm && threshold < *option->within_cm) {
        return true;
    }
    return false;
}

ChargeTravelSpan NpcSwingMotionPolicy::charge_travel_span(const NpcSwing& swing,
                                                          std::optional<double> tail_section_at) noexcept {
    constexpr double kLongHitWindowMinS = 0.5;
    constexpr double kPostCastWindupMarginS = 0.25;

    bool all_windows = false;
    bool saw_base = false;
    double max_until = 0.0;
    double earliest_window = std::numeric_limits<double>::infinity();
    double first_damage_point = std::numeric_limits<double>::infinity();
    double first_offensive_point = std::numeric_limits<double>::infinity();

    for (const auto& one : swing.landings) {
        if (tail_section_at && one.at >= *tail_section_at) continue;
        if (one.kind == NpcLandingKind::Self && !one.zone.empty()) continue;
        if (!saw_base) {
            saw_base = true;
            all_windows = true;
        }
        max_until = std::max(max_until, one.window ? one.until : one.at);
        if (one.window) {
            earliest_window = std::min(earliest_window, one.at);
        } else {
            all_windows = false;
            if (one.kind != NpcLandingKind::Self && one.at > 0.0) {
                first_offensive_point = std::min(first_offensive_point, one.at);
                if (one.deals_damage()) {
                    first_damage_point = std::min(first_damage_point, one.at);
                }
            }
        }
    }

    if (!saw_base || !(max_until > 0.0)) return {};

    // Pure hit-window charges (`Ram_Charge`, `Hoarder_SpinCharge`, `FlameElemental_FlameRush`):
    // start at the hit window when the window itself spans >= 0.5 s (active travel phase);
    // for short impact-burst windows (`Goblin_Headbutt` 0.40 s, `Mycellion_MushroomMissile` 0.40 s),
    // travel during the approach before the impact window closes.
    if (all_windows && std::isfinite(earliest_window)) {
        double start_at = 0.0;
        const double window_span = max_until - earliest_window;
        if (earliest_window > 0.0 && window_span >= kLongHitWindowMinS) {
            start_at = earliest_window;
        } else if (swing.releases_at <= 0.0 && swing.cast_duration > 0.0 &&
                   earliest_window > swing.cast_duration + kPostCastWindupMarginS &&
                   swing.cast_duration < max_until) {
            start_at = swing.cast_duration;
        }
        return max_until > start_at ? ChargeTravelSpan{start_at, max_until} : ChargeTravelSpan{};
    }

    // Point-hit (or mixed) gap-closers (`Bear_Ravage`, `BanditPirateCaptain_CutlassBarrage`,
    // `BanditCaptain_Bash`, `Raptor_ChargeBite`, `Spider_Giant_Pounce`): arrive by the first
    // damaging blow rather than stretching slowly across a 4-6 s multi-hit combo.
    double until = max_until;
    if (std::isfinite(first_damage_point)) {
        until = first_damage_point;
    } else if (std::isfinite(first_offensive_point)) {
        until = first_offensive_point;
    }
    double start_at = 0.0;
    if (swing.releases_at <= 0.0 && swing.cast_duration > 0.0 &&
        until > swing.cast_duration + kPostCastWindupMarginS) {
        start_at = swing.cast_duration;
    }
    return until > start_at ? ChargeTravelSpan{start_at, until} : ChargeTravelSpan{};
}

bool NpcSwingMotionPolicy::wants_target_primitive_on_jump(uint64_t target_actor,
                                                          const NpcSwing& swing) noexcept {
    if (target_actor == 0) return false;
    return !swing.lunges.empty() || swing.charges ||
           has_gap_closing_motion_name(swing.ability) ||
           swing.cast_duration > 0.0 || swing.releases_at > 0.0;
}

bool NpcSwingMotionPolicy::can_lunge_override_walker(bool is_back,
                                                     bool is_chase,
                                                     bool is_ambient,
                                                     bool is_home) noexcept {
    return is_back || is_chase || is_ambient || is_home;
}

}  // namespace aoc::abilities
