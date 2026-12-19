#pragma once
// Post-AoCAnimEnd conditional montage branches on creature swings (#1872).
//
// Some creature montages carry a conditional branch section strictly after their normal
// AoCAnimEnd -- e.g. FlameElemental_FlameRush, FlameElemental_Spiritfire_FlameRush, and
// UntendedFlame_UnstableFlameRush:
//   - Default (0.0 s), Charge (1.0328 s, hit window 0.9446..1.4523 s), ChargeEnd (1.40 s,
//     AoCAnimEnd 2.4573 s), then a separate Erupt section at 2.4667 s (counter removal at
//     2.5309 s, Eruption_Hit 2.5x 600 cm sphere at 4.086 s).
//   - At 2.4156 s, the montage's Effect notify (key 3) stacks FlameElemental_FlameRush_Counter
//     (0x5429e6bc97590011) on the caster; the tick-evaluated conditional branch
//     `(GetEffectCount(GetSource(), 0x5429e6bc97590011) - 1.0) * 0.15 > RandDouble()`
//     decides whether the server jumps the montage into Erupt (2.4667 s).
//
// Without modelling this branch, the server unconditionally ran the 4.086 s Eruption_Hit on
// every cast without ever jumping the client montage into Erupt: the client stopped animating
// at AoCAnimEnd (2.4573 s), stood motionless for ~1.63 s, and then players died to an invisible
// AOE; charge_travel was also stretched to 4.086 s instead of the 0.9446..1.4523 s Charge window.
#include "abilities/ability_hit_catalog.h"
#include "abilities/cast_section_catalog.h"
#include "abilities/npc_attack_catalog.h"
#include "abilities/timing_catalog.h"
#include "stats/stat_expression.h"
#include "world/status_effects.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

struct NpcTailBranch {
    /// Start of the post-AoCAnimEnd branch section in montage seconds (e.g. Erupt = 2.4667).
    double section_at = 0.0;
    /// When the pre-branch self-effect notify fires in montage seconds (e.g. 2.4156); 0 if none.
    double effect_at = 0.0;
    /// Self effect record id applied at `effect_at` (e.g. FlameElemental_FlameRush_Counter); 0 if none.
    uint64_t effect_id = 0;
    /// Conditional branch expression (`BranchTrigger`) from design/ability-branches.json.
    std::string trigger;
};

/// Identifies a creature swing's post-AoCAnimEnd tick-evaluated conditional montage branch when
/// the swing has both base landings before the branch section and tail landings inside it.
/// Returns nullopt for ordinary swings, swings without branch data, and hit-event branches whose
/// only hit sits after AoCAnimEnd (such as AshenHaunt_Rebuke).
inline std::optional<NpcTailBranch> find_npc_tail_branch(const NpcSwing& swing, const TimingCatalog& timing,
                                                         const CastSectionCatalog& sections,
                                                         const AbilityHitCatalog& hits) {
    if (swing.ability.empty() || swing.landings.empty() || !(swing.frees_at > 0.0)) return std::nullopt;
    const auto* branches = sections.branches().find(swing.ability);
    if (!branches || branches->conditional.empty()) return std::nullopt;
    const ConditionalBranch* tick_branch = nullptr;
    for (const auto& cb : branches->conditional) {
        if (cb.evaluate_on_tick && !cb.predicted && !cb.trigger.empty()) {
            tick_branch = &cb;
            break;
        }
    }
    if (!tick_branch) return std::nullopt;
    const auto* record = timing.find(swing.ability);
    if (!record) return std::nullopt;
    const auto step = record->for_step(0);
    if (!(step.anim_end > 0.0)) return std::nullopt;
    double section_at = std::numeric_limits<double>::infinity();
    for (const float start : step.sections) {
        if (static_cast<double>(start) > static_cast<double>(step.anim_end) &&
            static_cast<double>(start) < section_at) {
            section_at = static_cast<double>(start);
        }
    }
    if (!std::isfinite(section_at)) return std::nullopt;
    bool has_base = false, has_tail = false;
    for (const auto& landing : swing.landings) {
        if (landing.at < section_at) has_base = true;
        else has_tail = true;
    }
    if (!has_base || !has_tail) return std::nullopt;

    NpcTailBranch out;
    out.section_at = section_at;
    out.trigger = tick_branch->trigger;
    if (const auto* keys = hits.find(swing.ability_id); keys && !record->steps.empty()) {
        double earliest_effect = std::numeric_limits<double>::infinity();
        for (const auto& notify : record->steps.front().effects) {
            if (notify.at < 0.0f || static_cast<double>(notify.at) >= section_at) continue;
            const auto found = keys->effects.find(notify.key);
            if (found != keys->effects.end() && found->second != 0 &&
                static_cast<double>(notify.at) < earliest_effect) {
                earliest_effect = static_cast<double>(notify.at);
                out.effect_at = earliest_effect;
                out.effect_id = found->second;
            }
        }
    }
    return out;
}

/// Evaluates `trigger` for a creature holding `own_effects` at `now`, accounting for +1 pending stack
/// of `pending_effect_id` (applied at `effect_at` immediately before the branch check) and uniform
/// `roll` in [0, 1). Returns false on any unreadable expression.
inline bool evaluate_npc_tail_branch(std::string_view trigger, const std::vector<world::StatusEffect>& own_effects,
                                     uint64_t pending_effect_id, std::chrono::steady_clock::time_point now,
                                     double roll) {
    if (trigger.empty()) return false;
    struct TailAsks final : stats::ExpressionContext {
        const std::vector<world::StatusEffect>& effects;
        uint64_t pending = 0;
        std::chrono::steady_clock::time_point now;
        double roll = 0.5;
        TailAsks(const std::vector<world::StatusEffect>& effects, uint64_t pending,
                 std::chrono::steady_clock::time_point now, double roll)
            : effects(effects), pending(pending), now(now), roll(roll) {}
        float call(std::string_view function, const std::vector<stats::Argument>& arguments) override {
            constexpr float kSource = 1.0f;
            if ((function == "GetSource" || function == "GetInstigator") && arguments.empty()) return kSource;
            if (function == "RandDouble" && arguments.empty()) return static_cast<float>(roll);
            if (function == "RandDoubleRange" && arguments.size() == 2 && !arguments[0].record &&
                !arguments[0].text && !arguments[1].record && !arguments[1].text) {
                const double low = arguments[0].number, high = arguments[1].number;
                return static_cast<float>(low + (high - low) * roll);
            }
            if (function == "GetEffectCount" && arguments.size() == 2 && !arguments[0].record &&
                !arguments[0].text && arguments[0].number == kSource && arguments[1].record) {
                const uint64_t id = arguments[1].record->guid;
                int stacks = world::effect_count(effects, id, now);
                if (pending != 0 && id == pending) ++stacks;
                return static_cast<float>(stacks);
            }
            throw stats::ExpressionError("unsupported tail branch call: " + std::string(function));
        }
    };
    try {
        TailAsks asks(own_effects, pending_effect_id, now, roll);
        return stats::evaluate(trigger, asks) != 0.0f;
    } catch (const std::runtime_error&) {
        return false;
    }
}

/// Retail ability ID of Tumok's multi-slam `CyclopsShaman_HammerfistQuake`
/// (`design/ability-definitions.json`: 0x633450615685).
inline constexpr uint64_t kHammerfistQuakeAbilityId = 0x633450615685ULL;

/// One mid-montage loop jump scheduled on the swing's wall clock.
struct NpcLoopJump {
    double jump_at_s = 0.0;
    double montage_pos_s = 0.0;
};

/// One point hit scheduled by a looping montage schedule.
struct NpcLoopPointHit {
    double at_s = 0.0;
    size_t landing_index = 0;
};

/// One hit window scheduled by a looping montage schedule.
struct NpcLoopWindow {
    double opens_s = 0.0;
    double closes_s = 0.0;
    double interval_s = 0.0;
    size_t landing_index = 0;
};

/// Multi-slam montage schedule for `CyclopsShaman_HammerfistQuake`:
/// `Default (0.0) -> LoopEnter (1.3667) -> MidSlam (2.87) -> branch@3.16`
/// (first branch at `1.3667 + (3.16 - 2.87) = 1.6567 s`), jumping back to
/// `SlamLoop (1.60 s)` `hammerfist_max` times (`period = 3.16 - 1.60 = 1.56 s`),
/// then completing the final `MidSlam` slam and trailing to `anim_end (4.6219 s)`.
struct HammerfistQuakeSchedule {
    std::vector<NpcLoopJump> jumps;
    std::vector<NpcLoopPointHit> point_hits;
    std::vector<NpcLoopWindow> windows;
    double ends_at_s = 0.0;
    uint64_t slam_damage_hit_id = 0;
};

/// Builds the jump, hit-window, and point-hit schedule for `CyclopsShaman_HammerfistQuake`
/// given per-fight `hammerfist_max` (>= 1). `hammerfist_max = N` schedules `N` jumps to
/// `SlamLoop` (`1.60 s`) at `1.6567 + k * 1.56` (`k = 0..N-1`) and `N + 1` slams total
/// (`N` `SlamLoop` slams plus 1 final `MidSlam` slam). Returns nullopt if `swing` is not
/// `CyclopsShaman_HammerfistQuake` or lacks a damage hit window.
inline std::optional<HammerfistQuakeSchedule> build_hammerfist_quake_schedule(const NpcSwing& swing,
                                                                              int hammerfist_max) {
    if (swing.ability_id != kHammerfistQuakeAbilityId && swing.ability != "CyclopsShaman_HammerfistQuake") {
        return std::nullopt;
    }
    constexpr uint64_t kKnockDownHitId = 0x5429e46b88530000ULL;
    constexpr uint64_t kKnockBackHitId = 0x5429e46b86130002ULL;
    constexpr double kFirstBranchS = 1.6567;
    constexpr double kLoopPeriodS = 1.56;
    constexpr double kSlamLoopPosS = 1.60;
    constexpr double kDamageOpenOffsetS = 0.01;
    constexpr double kDamageCloseOffsetS = 0.41;
    constexpr double kKnockDownOffsetS = 0.0365;
    constexpr double kKnockBackOffsetS = 0.131;
    constexpr double kFinishTailS = 4.6219 - 3.16;

    std::optional<size_t> slam_win, mid_win, kd_idx, kb_idx;
    for (size_t i = 0; i < swing.landings.size(); ++i) {
        const auto& l = swing.landings[i];
        if (l.window) {
            if (l.at < 2.5 && !slam_win) slam_win = i;
            else if (l.at >= 2.5 && !mid_win) mid_win = i;
        } else {
            if (!kd_idx && (l.hit_id == kKnockDownHitId || l.hit_key == 3)) kd_idx = i;
            if (!kb_idx && (l.hit_id == kKnockBackHitId || l.hit_key == 2)) kb_idx = i;
        }
    }
    if (!slam_win) {
        if (mid_win) slam_win = mid_win;
        else return std::nullopt;
    }
    if (!mid_win) mid_win = slam_win;

    const int n = std::max(1, hammerfist_max);
    HammerfistQuakeSchedule out;
    out.jumps.reserve(static_cast<size_t>(n));
    out.windows.reserve(static_cast<size_t>(n + 1));
    out.slam_damage_hit_id = swing.landings[*slam_win].hit_id;
    const double slam_interval = swing.landings[*slam_win].interval;
    const double mid_interval = swing.landings[*mid_win].interval;

    for (int k = 0; k < n; ++k) {
        const double jump_t = kFirstBranchS + static_cast<double>(k) * kLoopPeriodS;
        out.jumps.push_back({jump_t, kSlamLoopPosS});
        out.windows.push_back({jump_t + kDamageOpenOffsetS, jump_t + kDamageCloseOffsetS, slam_interval, *slam_win});
        if (kd_idx) out.point_hits.push_back({jump_t + kKnockDownOffsetS, *kd_idx});
        if (kb_idx) out.point_hits.push_back({jump_t + kKnockBackOffsetS, *kb_idx});
    }
    const double final_branch_t = kFirstBranchS + static_cast<double>(n) * kLoopPeriodS;
    out.windows.push_back({final_branch_t + kDamageOpenOffsetS, final_branch_t + kDamageCloseOffsetS, mid_interval, *mid_win});
    out.ends_at_s = final_branch_t + kFinishTailS;
    return out;
}

}  // namespace aoc::abilities
