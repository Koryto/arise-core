#pragma once
// Retail's protection after standing up at a respawn. Not an area.
//
// Respawn.json names the effect a spawn grants (113 of 122 name
// Emberspring_PVPOptInProtection, 1 names General_PVPOptInProtection, 8 name
// none) and whether standing up clears a combatant flag
// (bUnflagCombatants, 121 of 122). The effect itself, design/effect-records.json
// `Emberspring_PVPOptInProtection` (0x5429e734c4690000), lasts 60 s and may
// land only while `!IsCombatant(GetOwner()) && !IsCorrupted(GetOwner())`. It
// sets bGrantsPVPOptInProtection, which is what vetoes PvP harm on the holder (an act of the holder's own ends it).
// Nothing in the records holds a radius around an Emberspring; the 30 m zone
// on the other server's patch line is not retail.
//
// config/world/respawn-spawn.json is that extract. Duration, the requirement
// and the grant flag live on the effect record, not here.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// design/effect-records.json `Emberspring_PVPOptInProtection`.
inline constexpr uint64_t kEmberspringPvpOptInProtection = 0x5429e734c4690000ULL;

struct RespawnProtectionEffect {
    uint64_t id = 0;
    std::string name;
};

/// One Respawn.json record, as far as protection is concerned.
struct RespawnSpawn {
    uint64_t record = 0;
    bool unflag_combatants = false;
    std::vector<RespawnProtectionEffect> effects;

    /// The Emberspring buff this spawn grants, or none. General protection is
    /// a visual marker the combat system owns; this path does not apply it.
    const RespawnProtectionEffect* emberspring() const {
        for (const auto& effect : effects)
            if (effect.id == kEmberspringPvpOptInProtection) return &effect;
        return nullptr;
    }
};

struct RespawnProtectionCatalog {
    std::vector<RespawnSpawn> spawns;

    const RespawnSpawn* find(uint64_t record) const {
        for (const auto& spawn : spawns)
            if (spawn.record == record) return &spawn;
        return nullptr;
    }
};

/// The owner's PvP tier, as `should_unflag` asks it. The effect's own requirement is the effect engine's to ask
/// (`EffectEngine::put_on_caster`), so a combatant or a corrupted owner is refused there, not here.
struct RespawnProtectionFacts {
    bool combatant = false;
    bool corrupted = false;
};

/// bUnflagCombatants, and only a combatant who is not corrupted. Corruption
/// is not a flag this record clears, and neither is a hold: a combatant a lawless
/// zone or a world-event run holds stays one (`PvpFlags::respawn_unflag`, this
/// server's rule), and the buff's requirement then refuses it in the effect engine.
inline bool should_unflag(const RespawnSpawn& spawn, RespawnProtectionFacts facts) {
    return spawn.unflag_combatants && facts.combatant && !facts.corrupted;
}

}  // namespace aoc::world
