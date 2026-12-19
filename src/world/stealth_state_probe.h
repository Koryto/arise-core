#pragma once
// ============================================================================
//  world/stealth_state_probe.h
//
//  Zero-allocation stealth inspection for a character's standing effects.
//
//  Why: `GameServer::replicate_stealth` runs on every 200 ms upkeep pass for
//  every connected player (~735/s at 147 players, ~3,000/s at 600 players).
//  Previously it called `Character::standing_effects(now)`, which deep-copied
//  every `StatusEffect` (`std::string` name/instigator, tags/moved vectors)
//  plus `shown_ability_effects(now)` just to test three `uint64_t` record ids
//  (`kStealthEffectIds`, `kMageArcaneEyeRevealEffectId`,
//  `kRangerCamouflageEffectId` in `world/stealth_perception.h`).
//
//  `StealthStateProbe::inspect(character)` scans both effect lists in place
//  with zero heap allocations and provides `is_stealthed`,
//  `is_revealed_from_stealth`, `is_stealthed_to_observers`, and
//  `in_camouflage` overloads matching `world/stealth_perception.h`.
// ============================================================================
#include "world/stealth_perception.h"

namespace aoc::world {

class Character;

struct StealthState {
    bool stealthed = false;
    bool revealed = false;
    bool camouflage = false;

    bool operator==(const StealthState&) const = default;
};

class StealthStateProbe {
public:
    // Inspects `character.status().effects` and `character.effects()` in place
    // with zero allocations, returning the exact same stealth/reveal/camo
    // classification as scanning `character.standing_effects(now)`.
    static StealthState inspect(const Character& character);
};

inline bool is_stealthed(const StealthState& state) { return state.stealthed; }
inline bool is_revealed_from_stealth(const StealthState& state) { return state.revealed; }
inline bool is_stealthed_to_observers(const StealthState& state) { return state.stealthed && !state.revealed; }
inline bool in_camouflage(const StealthState& state) { return state.camouflage; }

} // namespace aoc::world
