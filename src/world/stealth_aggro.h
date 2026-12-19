#pragma once
// Whether a creature perceives one player through their stealth or
// camouflage: the one predicate `GameServer::tick_npc_attacks` hands
// `NpcAggro::choose` as `perceives` (src/net/game_server/npc_attacks.inl),
// moved here so a test can drive the same code against a real
// `CharacterSnapshot` -- the effect engine's own Rogue_Stealth or
// Ranger_Camouflage standing on it, put on and broken by the design data's
// reactions (src/tests/test_stealth_break.cpp) -- instead of a hand-written
// set of hidden keys (src/tests/test_npc_aggro.cpp).
//
// The rule itself, its evidence and its formulas are world/stealth_perception.h's;
// this header only reads a snapshot into it. That is a separate header
// because stealth_perception.h stays free of world/character.h (see
// `standing_effects` there).
#include "world/character.h"
#include "world/stealth_perception.h"

#include <algorithm>

namespace aoc::world {

/// The stealther's StealthLevel: the replicated sheet stat when the sheet
/// carries one (effects such as `Ranger_Camouflage_StealthLevel` modify it),
/// the character's level otherwise -- CombatStats' own initializer reads
/// `GetCharacterLevel` (design/stat-initializers.json).
inline double stealth_level(const std::vector<StatValue>& sheet_stats, uint32_t level) {
    const auto it = std::find_if(sheet_stats.begin(), sheet_stats.end(),
                                 [](const auto& value) { return value.stat_id == kStealthLevelStat; });
    return it != sheet_stats.end() ? static_cast<double>(it->value) : static_cast<double>(level);
}
inline double stealth_level(const CharacterSnapshot& stealther) {
    return stealth_level(stealther.sheet_stats, stealther.identity.level);
}

/// Whether an observer whose StealthPerceptionLevel is `perception_level`
/// (`npc_stealth_perception_level`), standing and facing as `at` says
/// (the stealther's own position filled in by the caller), may notice or
/// keep `stealther` as a target. A player not standing in a `grants_stealth`
/// effect (Rogue_Stealth, Ranger_Camouflage, Summoner_PhaseOut), on either
/// effect list (`standing_effects`), always is; one in any of them is only
/// while `perceived` -- Revealed, never merely Detected -- and camouflage
/// passes `StealthDetection` on its own (`InCamo`) but never `StealthReveal`.
inline bool perceives_stealther(const std::vector<StatusEffect>& effects, double stealther_level,
                                const StealthGeometry& at, double perception_level) {
    if (!is_stealthed(effects)) return true;
    return perceived(at, perception_level - stealther_level, in_camouflage(effects));
}
inline bool perceives_stealther(const CharacterSnapshot& stealther, const StealthGeometry& at,
                                double perception_level) {
    return perceives_stealther(standing_effects(stealther), stealth_level(stealther), at, perception_level);
}
/// Zero-allocation overload reading a live `Character` under `WorldState::read`:
/// avoids building `Character::standing_effects()` on every stealth perception check.
inline bool perceives_stealther(const Character& stealther, const StealthGeometry& at,
                                double perception_level) {
    if (!stealther.any_effect_record([](uint64_t id) { return grants_stealth(id); })) return true;
    const bool in_camo = stealther.any_effect_record([](uint64_t id) { return id == kRangerCamouflageEffectId; });
    return perceived(at, perception_level - stealth_level(stealther.sheet_stats(), stealther.identity().level),
                     in_camo);
}

}  // namespace aoc::world
