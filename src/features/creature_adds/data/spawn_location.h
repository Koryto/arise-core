#pragma once
// Where a SpawnNPC record stands its creature (docs/creature-ai.md, "Adds: effects that stand creatures"): the record's
// location expression evaluated over the instigator and the target, and the spawn point the record's location type makes of it.
// Every rule here is INFERRED from the 94 records of design/spawn-npcs.json; no protocol observations shows one.
#include "features/creature_adds/data/spawn_npc_catalog.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::creature_adds {

struct Vec3 {
    double x = 0, y = 0, z = 0;
};

/// An actor as an expression reads it: where it stands and the way it faces (UE yaw, degrees).
struct Frame {
    Vec3 at;
    double yaw_deg = 0;
};

struct LocationContext {
    Frame instigator;   // GetInstigatorThatSpawnedNpc()
    Frame target;       // GetTarget(): the actor the effect landed on
    /// The injected random source: a uniform double in [0, 1). RandIntRange and the record's radius draw from it.
    std::function<double()> unit;
};

struct LocationResult {
    std::optional<Vec3> value;
    std::string error;   // set when `value` is not
};

/// A tiny evaluator over scalars and 3-vectors. Grammar: numbers ("200.", "1.0"), unary minus, + - * / (vector + vector,
/// vector - vector, vector * or / scalar, scalar * vector, scalars), parentheses, and the calls GetLocation(a),
/// GetCharacterLocation(a), GetActorForward(a), GetActorRight(a), Vector(x, y, z), RandIntRange(lo, hi) (inclusive),
/// GetInstigatorThatSpawnedNpc(), GetTarget(). Forward is (cos yaw, sin yaw, 0) and Right (-sin yaw, cos yaw, 0). The whole
/// expression must be a vector. An unknown call or a type error is an `error`, never a guess.
LocationResult evaluate_location(std::string_view expression, const LocationContext& context);

struct SpawnPoint {
    Vec3 at;
    double yaw_deg = 0;
};

struct SpawnPointResult {
    std::optional<SpawnPoint> point;
    std::string error;
};

/// The point and yaw a record stands its creature at:
///  - RelativeOffset: the base plus `location` in world axes; the base is the expression's value, else the instigator's place.
///  - LocalOffset: with an expression, its value alone (the record's `location` repeats what the expression says in the
///    instigator's frame: 25 of the 27 records); without one, the instigator's place plus `location` rotated into its frame
///    (x along Forward, y along Right, z up).
///  - Absolute: the expression's value alone, else `location` as a world point.
/// Then, when `radius_cm` > 0, a uniformly random point within it on the XY plane. The yaw is the instigator's when the record
/// faces its instigator, else the record's own.
SpawnPointResult spawn_point(const SpawnRecord& record, const LocationContext& context);

}  // namespace aoc::creature_adds
