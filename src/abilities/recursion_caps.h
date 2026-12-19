#pragma once
// How far a hit that fires another hit may spread. A landed hit record can
// name further hits to fire from where it landed (`EffectHit::recursive`):
// Chain Lightning jumps to the next goblin, Prismatic Beam's Lightning
// element throws a Bounce that throws another Bounce. Each fired record
// carries its own caps -- how many one firing may strike, how often one
// target, how many in the whole use -- and this is the one place they are
// counted (design/effect-records.json, `caps`; `GameServer::walk_recursion`).
//
// The order is the rule this file exists for: a landing is counted *before*
// it runs. A gate's landing walks its own recursion from where it landed,
// and a gate that recurses into itself -- `Mage_EE_Lightning_Damage_Bounce`
// into its own 1000 cm sphere -- finds its own origin first, at distance
// zero. Counted after the nested walk returned, that origin still read 0 at
// every depth and took the Bounce three times over while the goblin 5 m away
// took none (review of MR !39).
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace aoc::abilities {

/// What one fired hit record has landed in the current use: per actor, and
/// in all. Cleared when a new use of the ability begins.
struct HitTally {
    std::map<uint64_t, int> per_actor;
    int total = 0;
    std::map<int, int> per_firing;  // direct montage firing; recursion keeps its own local count
};

/// A fired record's own caps, each already evaluated. `max_per_target`
/// defaults to one: a chain that could re-strike its own origin would never
/// end. `enforce_per_target` false waives only that default, never a number
/// the record itself names (the caller decides which; see `walk_recursion`).
struct RecursionCaps {
    std::optional<int> max_targets;   // this firing
    int max_per_target = 1;           // one actor, this use
    std::optional<int> max_global;    // this use, in all
    bool enforce_per_target = true;
};

/// Lands `candidates`, nearest first as given, for one firing of one record.
///
/// For each candidate, in this order: `allows(i)` (the record's own mask
/// and requirement, asked before any cap, so a `RandDouble()` requirement
/// is rolled exactly as often as it always was); the firing's
/// `max_targets` and the use's `max_global`, either of which ends the
/// firing; the per-actor cap, which skips only this candidate; then
/// `prepare(i)`, which answers the landing to make or nothing (no damage to
/// deal, no creature to deal it to) -- and nothing neither lands nor counts.
/// A landing is counted in `tally` and then run, so whatever it recurses
/// into already sees it. Returns how many landed in this firing.
int land_capped(const std::vector<uint64_t>& candidates, const RecursionCaps& caps, HitTally& tally,
                const std::function<bool(size_t)>& allows,
                const std::function<std::optional<std::function<void()>>(size_t)>& prepare);

}  // namespace aoc::abilities
