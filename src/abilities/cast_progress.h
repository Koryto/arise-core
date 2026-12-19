#pragma once
// How far the cast a character is in the middle of has got, and what a
// progress disruption does to it (docs/abilities.md, "Divine Infusion
// finishes the cast that is running").
//
// `Cleric_DivineInfusion` (bug #6) is usable only while a cast runs --
// its activation requirement is `GetAbilityProgressRatio("DefaultGroup") >
// 0.0` -- and costs 20 Divine Power for every second the cast has left:
// `20 * GetProgressDuration("DefaultGroup") * (1-GetAbilityProgressRatio(
// "DefaultGroup"))` (design/ability-definitions.json). Its one hit then
// completes that cast (`Generic_CompleteCast`, DisruptionSeconds -999,
// abilities/effect_record_catalog.h `ProgressModifier`).
//
// Retail, "Divine_infusion+Judgement_50%_divine_power.pcap": Judgment is
// confirmed at 3.219 s, Divine Infusion's hit lands at 5.198 s, and Divine
// Power drops from 54.06 to 21.82 -- 32.24, which is 20 times the 1.616 s
// Judgment's 3.5946 s cast bar still had: its AoCProgressEnd 2.9976 at the
// use's own play rate, the 0.833918 its item carries (not the slower rate
// the montage plays at around its lock window; `GameServer::running_cast`).
// The ratio is how much of the bar the wall clock has used. With no cast
// running the ratio is 0, so the requirement refuses the use, as the
// client's own check does ("Judgement+Divine_infusion_0%._divine_power.pcap":
// no trigger reaches the server at all).
//
// Plain arithmetic, so it can be pinned without a server: the server feeds it
// the running use's own clock (`GameServer::running_cast`).
#include <algorithm>
#include <cmath>
#include <optional>

namespace aoc::abilities {

/// A running cast, as `GetProgressDuration` and `GetAbilityProgressRatio`
/// of the "DefaultGroup" answer it.
struct CastProgress {
    double duration = 0;   // wall seconds from the cast's start to its bar filling
    double ratio = 0;      // how much of that has gone, 0..1
    /// Wall seconds the bar has left.
    double remaining() const { return std::max(0.0, duration * (1.0 - ratio)); }
};

/// The cast `elapsed` wall seconds into a bar `duration` long, or nothing
/// when no cast is running: the use is over (`live` false), its montage has
/// already left the cast loop (`branched`), it has no cast bar at all, it has
/// not begun (a use queued behind another starts late), or its clock is invalid.
/// A full bar remains ratio 1 while its instance is active: CL439850 probe
/// protocol-ref -> protocol-ref -> protocol-ref selects the active group and
/// clamps its ratio, without an elapsed>=duration expiry. See docs/cleric-fixes.md.
inline std::optional<CastProgress> running_cast(bool live, bool branched, double duration, double elapsed) {
    if (!live || branched || !(duration > 0) || elapsed < 0
        || !std::isfinite(duration) || !std::isfinite(elapsed)) return std::nullopt;
    return CastProgress{duration, std::clamp(elapsed / duration, 0.0, 1.0)};
}

/// Whether a progress disruption of `seconds` (`DisruptionSeconds`, summed
/// over the hit's modifiers) leaves nothing of a cast with `remaining` wall
/// seconds of its bar left: the cast completes now. How far the server then
/// moves its own schedule of the cast is not read off the bar: that schedule
/// runs at the montage's rate, and a completion moves it by what is left of
/// it (`GameServer::running_cast`, `RunningCast::left`).
inline bool completes_cast(double remaining, double seconds) {
    return std::max(0.0, remaining) + seconds <= 0;
}

}  // namespace aoc::abilities
