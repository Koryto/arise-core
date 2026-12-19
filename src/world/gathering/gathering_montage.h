#pragma once
// When the client's harvest bar is full: the gathering-montage loop plan OnRep_FoliageData makes (protocol-ref ->
// protocol-ref) and the time its last loop's hit lands (docs/gathering-wire.md "Harvest bar"). For a tool montage
// with an AoCAnimNotifyHarvestingHit the bar steps per loop and reaches 100 % only at the last loop's hit. The planner
// is meant to land that hit on Duration; the axe montage's "Impact" section is authored at 0.0 instead of its hit, so
// the client plans one loop too many and the last hit lands 0.3-0.9 s past Duration -- the tree fell at 80 % of the
// bar, mid-swing (live probe 2026-10-13: 5 loops at rate 0.9166 for D 7.3615, restarts every 1.79 s).
//
// A port of protocol-ref in single precision, as the client computes it (SSE movss/divss; cvtss2si rounds half to
// even): ~/.local/share/aoc-re-exports/2026-10-13-harvest-bar/loop_plan.py, with the asm listings beside it.
#include <cmath>

namespace aoc::world {

struct GatheringMontage {
    float play_length = 0;   // GetPlayLength (UAnimSequenceBase::SequenceLength, +0xB0)
    float impact_start = 0;  // start of the composite section "Impact"
    float hit_at = 0;        // the AoCAnimNotifyHarvestingHit notify
    float loop_end = 0;      // the AoCAnimNotifyGatheringTool (bShowGatheringTool 0) that restarts the loop
};

// CM_M_ABLT_ChoppingLoop_Montage_OneHit, every Lumberjack_Tool_Axe_*'s: SequenceLength 1.6667 (read live 2026-10-13),
// Impact section at 0.0, HarvestingHit 0.8323, loop-end notify 1.6333 (design generator composite_sections).
inline constexpr GatheringMontage kAxeMontage{1.66667f, 0.0f, 0.8323f, 1.6333f};

struct GatheringMontagePlan {
    int loops = 0;          // TotalLoops (+0x23CC)
    float rate = 1.0f;      // the play rate every loop runs at
    double last_hit_s = 0;  // the last loop's hit, seconds after the montage starts; 0 without a plan
};

inline GatheringMontagePlan plan_gathering_montage(float duration, const GatheringMontage& m) {
    const auto cvt = [](float v) { return static_cast<int>(std::nearbyint(v)); };  // cvtss2si, ties to even
    GatheringMontagePlan plan;
    const float length = m.play_length;
    if (!(length > 0.0f)) return plan;                       // protocol-ref
    const float x8 = length - m.impact_start;                // protocol-ref (no "Notify" section on any tool)
    const float cycle = length;                              // protocol-ref
    if (!(cycle > 0.0f && duration > 0.0f && x8 >= 0.0f)) return plan;  // protocol-ref..50
    const float x = (x8 + duration) / cycle;                 // protocol-ref, protocol-ref
    const float two_x = x + x;
    const int ceil_n = -(cvt(-0.5f - two_x) >> 1);           // protocol-ref..94
    const int floor_n = cvt(two_x - 0.5f) >> 1;              // protocol-ref..96
    const float floor_rate = floor_n > 0 ? (static_cast<float>(floor_n) - x) / static_cast<float>(floor_n) + 1.0f : 0.0f;
    const float ceil_rate_m1 = (static_cast<float>(ceil_n) - x) / static_cast<float>(ceil_n);  // protocol-ref..CA
    if (1.0f - floor_rate >= ceil_rate_m1) {                 // protocol-ref: the rate nearer 1, ties to the ceiling
        plan.loops = ceil_n;
        plan.rate = ceil_rate_m1 + 1.0f;
    } else {
        plan.loops = floor_n;
        plan.rate = floor_rate;
    }
    if (plan.loops <= 0 || !(plan.rate > 0.0f)) return {};
    // Each loop replays from 0 at the same rate on the loop-end notify (protocol-ref -> protocol-ref), no clock check.
    plan.last_hit_s = ((plan.loops - 1) * static_cast<double>(m.loop_end) + m.hit_at) / plan.rate;
    return plan;
}

// How long past Duration a harvest with the axe montage is paid, so the client's bar is full and its last swing has
// landed when the tree falls. Each restart lands on the animation tick that crosses the loop-end notify, a frame
// lost per loop (probe 2026-10-13: the four restarts 12-27 ms past the plan at a 20 ms poll, no growth per loop);
// plus the start's way to the client, where the plan starts.
inline double axe_pay_delay_s(float duration) {
    constexpr double kFramePerLoop = 0.010;  // an upper bound for one frame at 100+ fps
    constexpr double kStartTransit = 0.050;  // the FoliageData's send to the client's OnRep (the plan starts there)
    const auto plan = plan_gathering_montage(duration, kAxeMontage);
    if (!plan.loops) return 0.0;
    const double late = plan.last_hit_s - duration;
    return late > 0.0 ? late + kFramePerLoop * plan.loops + kStartTransit : 0.0;
}

}  // namespace aoc::world
