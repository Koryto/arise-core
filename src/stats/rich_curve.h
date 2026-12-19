#pragma once
// UE's FRichCurve evaluation, for the curves the design data and the
// Population export carry: a list of keys in ascending time, each with its
// own interpolation mode and its arrive/leave tangents.
//
// Between two keys the LEFT key's mode decides:
//
//   constant  the left key's value until the next key;
//   linear    a straight line between the two values;
//   cubic     UE's Bezier span, P0 = v0, P1 = v0 + leave0 * dt / 3,
//             P2 = v1 - arrive1 * dt / 3, P3 = v1, evaluated at
//             a = (x - t0) / dt by de Casteljau (FMath::BezierInterp, the
//             unweighted-tangent branch of FRichCurve::EvalForTwoKeys); when
//             either endpoint carries a tangent weight (RCTWM_WeightedArrive,
//             RCTWM_WeightedLeave, RCTWM_WeightedBoth), evaluates the 2D cubic
//             Bezier (FRichCurve::WeightedEvalForTwoKeys) by solving X(u) = x
//             with double-precision bisection and evaluating Y(u).
//
// Outside the keys the end values: every curve read here leaves its pre- and
// post-infinity extrapolation at UE's default, RCCE_Constant.
//
// With both tangents zero the Bezier is exactly v0 + (v1 - v0)(3a^2 - 2a^3),
// the smoothstep stats/stat_design_data.h's StatCurve used for every cubic
// key before the export carried tangents, and that span is computed with the
// very same expression here so a zero-tangent curve keeps its value to the
// bit. Only a key with a non-zero tangent takes the Bezier path.
//
// StatCurve::evaluate is this function (docs/stat-system.md, "Curve
// tangents"): four stat curves are bent by their tangents, the rank-0 damage
// boost and the low-level MaxHealth offset among them.
//
// The first curve this was written for (docs/creature-ai.md, "Notice"):
// NPCAggroCurve_NPCAbsoluteLevelAdjustment, keys (1, 0.1) cubic leave
// 0.3242167 and (3, 1.0) cubic, gives 0.1 at level 1, 0.63105 at level 2 and
// 1.0 from level 3 up -- so NPCPawn's 2000 cm AggroRadius is 200 cm at level
// 1, 1262.1 cm at level 2 and 2000 cm from level 3 (retail client_routine
// multiplies AggroRadius by this curve at the creature's level, SEEN).
#include <cmath>
#include <cstdint>
#include <span>

namespace aoc::stats {

// ERichCurveInterpMode's own values (RCIM_Linear, RCIM_Constant, RCIM_Cubic).
inline constexpr uint8_t kRichLinear = 0;
inline constexpr uint8_t kRichConstant = 1;
inline constexpr uint8_t kRichCubic = 2;

// ERichCurveTangentWeightMode's own values (RCTWM_WeightedNone..Both).
inline constexpr uint8_t kRichWeightNone = 0;
inline constexpr uint8_t kRichWeightArrive = 1;
inline constexpr uint8_t kRichWeightLeave = 2;
inline constexpr uint8_t kRichWeightBoth = 3;

struct RichKey {
    float time = 0, value = 0;
    uint8_t interp = kRichLinear;
    float arrive = 0, leave = 0;   // ArriveTangent, LeaveTangent
    uint8_t weight_mode = kRichWeightNone;
    float arrive_weight = 0, leave_weight = 0;
};

/// The curve's value at `x`; zero for a curve with no keys.
inline float rich_curve_eval(std::span<const RichKey> keys, float x) {
    if (keys.empty()) return 0.0f;
    if (x <= keys.front().time) return keys.front().value;
    if (x >= keys.back().time) return keys.back().value;
    // The span whose left key is the last one at or before `x`, as
    // FRichCurve::Eval's lower bound picks it: on a key's own time the span
    // that key starts, which only a constant span can tell apart.
    for (size_t i = 1; i < keys.size(); ++i) {
        if (x >= keys[i].time) continue;
        const auto& a = keys[i - 1];
        const auto& b = keys[i];
        const float dt = b.time - a.time;
        if (a.interp == kRichConstant || dt <= 0.0f) return a.value;
        const float t = (x - a.time) / dt;
        if (a.interp != kRichCubic) return a.value + (b.value - a.value) * t;
        const bool weighted = a.weight_mode == kRichWeightLeave || a.weight_mode == kRichWeightBoth ||
                              b.weight_mode == kRichWeightArrive || b.weight_mode == kRichWeightBoth;
        if (weighted) {
            constexpr double kOneThird = 1.0 / 3.0;
            const double t0 = a.time, t1 = b.time;
            const double v0 = a.value, v1 = b.value;
            const double dtd = t1 - t0;
            double x1 = t0 + dtd * kOneThird;
            double y1 = v0 + static_cast<double>(a.leave) * dtd * kOneThird;
            if (a.weight_mode == kRichWeightLeave || a.weight_mode == kRichWeightBoth) {
                const double slope = a.leave;
                const double inv = 1.0 / std::sqrt(1.0 + slope * slope);
                x1 = t0 + inv * static_cast<double>(a.leave_weight);
                y1 = v0 + slope * inv * static_cast<double>(a.leave_weight);
            }
            double x2 = t1 - dtd * kOneThird;
            double y2 = v1 - static_cast<double>(b.arrive) * dtd * kOneThird;
            if (b.weight_mode == kRichWeightArrive || b.weight_mode == kRichWeightBoth) {
                const double slope = b.arrive;
                const double inv = 1.0 / std::sqrt(1.0 + slope * slope);
                x2 = t1 - inv * static_cast<double>(b.arrive_weight);
                y2 = v1 - slope * inv * static_cast<double>(b.arrive_weight);
            }
            if (x1 < t0) x1 = t0;
            if (x1 > t1) x1 = t1;
            if (x2 < t0) x2 = t0;
            if (x2 > t1) x2 = t1;
            const auto bezier = [](double p0, double p1, double p2, double p3, double u) {
                const double om = 1.0 - u;
                return om * om * om * p0 + 3.0 * om * om * u * p1 + 3.0 * om * u * u * p2 + u * u * u * p3;
            };
            double lo = 0.0, hi = 1.0;
            for (int iter = 0; iter < 54; ++iter) {
                const double mid = 0.5 * (lo + hi);
                if (bezier(t0, x1, x2, t1, mid) < static_cast<double>(x)) lo = mid;
                else hi = mid;
            }
            return static_cast<float>(bezier(v0, y1, y2, v1, 0.5 * (lo + hi)));
        }
        if (a.leave == 0.0f && b.arrive == 0.0f)
            return a.value + (b.value - a.value) * t * t * (3.0f - 2.0f * t);
        const float p0 = a.value;
        const float p1 = a.value + a.leave * dt / 3.0f;
        const float p2 = b.value - b.arrive * dt / 3.0f;
        const float p3 = b.value;
        const auto lerp = [t](float from, float to) { return from + (to - from) * t; };
        const float p01 = lerp(p0, p1), p12 = lerp(p1, p2), p23 = lerp(p2, p3);
        const float p012 = lerp(p01, p12), p123 = lerp(p12, p23);
        return lerp(p012, p123);
    }
    return keys.back().value;
}

} // namespace aoc::stats
