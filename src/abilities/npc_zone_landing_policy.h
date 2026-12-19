#pragma once
// Zone-spawning landing resolver for NPC melee/cast notifies.
//
// In `design/lingering-zones.json`, 138 of 163 zone-spawning hits (such as
// `CoalGolem_CoalBreath_SpawnLingering_Hit`, `FlameElemental_FlameRush_SpawnLingering_Hit`,
// `Bandit_Rogue_SmokeBomb_Spawn`, `Dunir_Fighter_HammerQuake_LingeringSpawn_Hit`,
// and `MagmaGolem_SpawnMagmaField_Hit`) carry no `stat_mods` or `effects` of
// their own — their sole action is spawning a lingering zone.
//
// `NpcZoneLandingPolicy` inspects `LingeringZoneCatalog::spawned_through` so
// `NpcAttackCatalog::resolve` admits those bare zone-spawning notifies instead
// of dropping them into `unresolved_landings`.

#include "abilities/effect_record_catalog.h"
#include "abilities/lingering_zone_catalog.h"

namespace aoc::abilities {

/// Resolves whether an NPC hit record spawns a placeable lingering zone.
class NpcZoneLandingPolicy final {
public:
    /// Returns the first `placeable()` lingering zone spawned directly or
    /// recursively by `hit`, or `nullptr` if `zones` is null or none exists.
    static const LingeringZone* placeable_zone_for_hit(const EffectHit& hit,
                                                       const EffectRecordCatalog& records,
                                                       const LingeringZoneCatalog* zones);
};

}  // namespace aoc::abilities
