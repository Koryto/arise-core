#pragma once
// How fast a creature standing in a fight turns to face its target
// (docs/creature-ai.md, "Aggro gates: turning"; aggro calibration C4;
// `chase.turn_rate_deg_s`, `chase.tree_turn_rate`).
//
// Retail (SEEN in the CL439850 client): a creature's StateTree turns it with
// AoC Rotate To (UAocSTT_RotateTo). Each tick (protocol-ref) it works out the
// yaw to its target and moves toward it by the difference clamped to
// +-RotationSpeed x DeltaTime, the short way round (protocol-ref:
// `mulss` of RotationSpeed, +0x138, by the DeltaTime the tick was handed,
// `minss`/`maxss`, the 180.0 at protocol-ref deciding the way). The task's
// constructor sets RotationSpeed 1.0 and RotationDuration -1 (protocol-ref,
// protocol-ref), so a Rotate To the tree leaves at its default turns at one
// degree a second: ST_Goblin's RandomBasicMelee. Most of the starter trees'
// melee states set 360 (the wolf's Bite, the raider's Strike, the rock
// elemental's and the clay fighter's basic attacks, the raven's peck, the
// skeleton's axe), ST_Goblin's HarassHoldPosition 270, the wolf's pounce 45.
// The Rotate To sits in an attack state beside its UseAbility, entered only
// when the option's AngleCheck holds: the creature turns while that swing
// plays, and outside the angle its tree chases instead, facing its movement.
//
// Not always for the whole swing (SEEN, the same tick): the task keeps its
// own clock, zeroed when its state is entered (protocol-ref) and advanced by
// DeltaTime every tick (protocol-ref), and a RotationDuration
// above zero (+0x134) ends the turn once that clock has passed it
// (protocol-ref) -- the turn step and the rotation it writes
// are skipped from then on, while the state and its ability run on. The
// minotaur's Earth Split follows its target for 0.5 s at 90 degrees a
// second and then holds its facing through the rest of its 1.7 s wind-up,
// which is what lets a player step out of its cone. A duration of 0 or
// less -- the constructor's -1 -- is no limit (`state_turn_rate`).
//
// Pure: `test_npc_turn` runs it.
#include <algorithm>
#include <cmath>
#include <optional>

namespace aoc::world {

/// The yaw a creature facing `from_deg` comes to in `dt_s` turning toward
/// `to_deg` at `rate_deg_s`: the short way round, by at most rate x dt -- or
/// all the way when that is nearer. A rate of 0 or less is no limit: it is at
/// `to_deg` at once. In [0, 360).
inline double turn_toward(double from_deg, double to_deg, double rate_deg_s, double dt_s) {
    const auto wrap = [](double deg) {
        double out = std::fmod(deg, 360.0);
        if (out < 0) out += 360.0;
        return out >= 360.0 ? 0.0 : out;
    };
    if (!(rate_deg_s > 0)) return wrap(to_deg);
    const double off = std::remainder(to_deg - from_deg, 360.0);   // -180..180, the short way
    const double most = rate_deg_s * std::max(0.0, dt_s);
    if (std::abs(off) <= most) return wrap(to_deg);
    return wrap(from_deg + (off < 0 ? -most : most));
}

/// The rate an option's state turns its creature at, `elapsed_s` after that
/// state was entered: `rate_deg_s`, its Rotate To's RotationSpeed, while the
/// state has run no longer than `for_s`, its RotationDuration, and 0 -- the
/// facing is held -- once it has run longer. No duration, or one of 0 or
/// less, never ends the turn.
inline double state_turn_rate(double rate_deg_s, std::optional<double> for_s, double elapsed_s) {
    return for_s && *for_s > 0 && elapsed_s > *for_s ? 0.0 : rate_deg_s;
}

/// A legacy rotation's swing (a class with no StateTree plan) begins only
/// within this many degrees of its facing once it no longer turns at once:
/// the AngleCheck nearly every melee option of the starter trees carries
/// (SERVER: the legacy rotation has no gate of its own).
inline constexpr double kLegacySwingAngleDeg = 45.0;

}  // namespace aoc::world
