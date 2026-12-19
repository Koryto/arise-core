#pragma once
// How far a held ability was charged when it was let go, and what that does
// to the hit it queued -- what `GameServer::charge_held_damage` runs on a
// release, lifted out so `test_held_charge` can run it at the bottom, the
// middle and the top of a hold without a session.
//
// The charge is the use's `GetAbilityProgressRatio`, 0..1, over the span a
// held montage charges across (`AbilityTiming::charge_span`, the second to
// the third composite section). Every held ability's release records it on
// its hits, because every record that reads it reads the same number:
//
//   Mage_Lightning_Dmg        Lerp(1.0, 3.0, GetAbilityProgressRatio()) ...
//   Cleric_Deliverance_Heal   ... * GetAbilityProgressRatio()
//     (both Base terms, design/ability-damage.json)
//   Mage_LightningStrike_Hit  Shocked stacks 5 (+ ratio * 10 with the skill)
//   Cleric_ResplendentBeam_Hit  max_global ratio * 4 + 1
//     (design/effect-records.json)
//
// Only a key the damage catalog prices over a
// range (`DamageCatalog::charged`, `Mage_Lightning_Dmg` alone) has its queued
// damage rescaled here; the rest read the ratio when their effects land.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace aoc::abilities {

/// The charge a release at montage time `cancelled` reached over `span`
/// (hold start, loop start): 0 at or before the hold, 1 at or past the loop.
/// A span with no width, or a time that is not a number (the client sends
/// it as raw float bits), is a full charge -- what the hit was queued at.
inline double held_charge_ratio(std::pair<double, double> span, double cancelled) {
    const auto [hold, full] = span;
    if (!(full > hold) || !std::isfinite(cancelled)) return 1.0;
    return std::clamp((cancelled - hold) / (full - hold), 0.0, 1.0);
}

/// Sanitizes and bounds a client-reported `ServerNotifyHeldAbilityCancelled`
/// (`protocol-ref`, docs/open-question-hold-ability-release.md) montage time
/// against elapsed wall seconds since the use started, so `NaN`/`Inf` or a
/// forged `CancelledTime` 1 ms after trigger cannot claim an instant full
/// charge.
inline double clamp_client_hold_release(double cancelled, double elapsed_wall_s,
                                        double montage_rate, double slack_wall_s = 0.25) {
    if (!std::isfinite(cancelled) || cancelled <= 0.0) return 0.0;
    const double rate = std::isfinite(montage_rate) && montage_rate > 0.0 ? std::max(1.0, montage_rate) : 1.0;
    const double max_montage = std::max(0.0, elapsed_wall_s + std::max(0.0, slack_wall_s)) * rate;
    return std::min(cancelled, max_montage);
}

/// Minimum release montage time for a held ability that cannot cancel before its hold begins
/// (`bMayCancelHoldAtAnyTime = false`, e.g. Cleric_Deliverance MayCast 1.0109 s, #1421).
/// A fast tap sends omitted/zero CancelledTime, which would otherwise evaluate GetAbilityProgressRatio() = 0.
inline double effective_hold_release(double cancelled, bool may_cancel_hold,
                                     std::optional<std::pair<double, double>> hold_span) {
    if (!may_cancel_hold && hold_span && std::isfinite(cancelled) && cancelled < hold_span->first)
        return hold_span->first;
    return cancelled;
}

/// What one held hit becomes when it is let go.
struct HeldRelease {
    double charge = 1.0;   // recorded on the hit, for its effects
    int32_t damage = 0;    // the queued damage, rescaled when `scaled`
    bool scaled = false;   // the key is priced over a range
};

/// A hit queued at `queued` damage, released at `cancelled` over `span`.
/// `range` is the key's (min, max) where the damage catalog prices it over
/// the charge; such a key was queued at the top of it, so it keeps the
/// design's `Lerp(min, max, ratio)` over that maximum -- whole at a full
/// charge (also what arrives when no release is sent at all), `min / max`
/// of it at the bottom, never nothing. Any other key keeps its damage and
/// still gets the charge.
inline HeldRelease release_held(std::pair<double, double> span,
                                std::optional<std::pair<double, double>> range, double cancelled,
                                int32_t queued) {
    HeldRelease out;
    out.charge = held_charge_ratio(span, cancelled);
    out.damage = queued;
    if (!range || !(range->second > 0.0)) return out;
    const auto [low, high] = *range;
    const auto scale = (low + (high - low) * out.charge) / high;
    out.damage = std::max(1, static_cast<int32_t>(std::lround(queued * scale)));
    out.scaled = true;
    return out;
}

}  // namespace aoc::abilities
