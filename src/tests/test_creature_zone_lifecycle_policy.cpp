#include "features/combat/data/creature_zone_lifecycle_policy.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

using aoc::abilities::LingeringZone;
using aoc::combat::CreatureZoneLifecyclePolicy;

int main() {
    // 1. Stem extraction from persist and standard effect names.
    assert(CreatureZoneLifecyclePolicy::aura_stem_of_effect("Bandit_Musician_ForebodingMelody_Persist_Effect") ==
           "Bandit_Musician_ForebodingMelody");
    assert(CreatureZoneLifecyclePolicy::aura_stem_of_effect("Bandit_Musician_GleefulMelody_Persist_Effect") ==
           "Bandit_Musician_GleefulMelody");
    assert(CreatureZoneLifecyclePolicy::aura_stem_of_effect("CrystalGolem_AntiMagicShield_Effect") ==
           "CrystalGolem_AntiMagicShield");
    assert(CreatureZoneLifecyclePolicy::aura_stem_of_effect("PlainStatusName").empty());
    assert(CreatureZoneLifecyclePolicy::aura_stem_of_effect("_Effect").empty());
    assert(CreatureZoneLifecyclePolicy::aura_stem_of_effect("_Persist_Effect").empty());

    // 2. Mutually exclusive Bandit Musician melodies replace one another via removed persist effects.
    LingeringZone foreboding;
    foreboding.id = 0x5429e6ccd8d80020ULL;
    foreboding.name = "Bandit_Musician_ForebodingMelody_Lingering";
    foreboding.attach = "AttachedOwner";

    LingeringZone gleeful;
    gleeful.id = 0x5429e6ccdf0300e6ULL;
    gleeful.name = "Bandit_Musician_GleefulMelody_Lingering";
    gleeful.attach = "AttachedOwner";

    assert(CreatureZoneLifecyclePolicy::should_replace_on_place(
        foreboding, gleeful, {"Bandit_Musician_ForebodingMelody_Persist_Effect"}));
    assert(CreatureZoneLifecyclePolicy::should_replace_on_place(
        gleeful, foreboding, {"Bandit_Musician_GleefulMelody_Persist_Effect"}));
    assert(!CreatureZoneLifecyclePolicy::should_replace_on_place(foreboding, gleeful, {}));

    // 3. Re-casting the exact same attached aura replaces the prior instance instead of stacking.
    assert(CreatureZoneLifecyclePolicy::should_replace_on_place(foreboding, foreboding, {}));

    // 4. Non-attached ground pools (e.g. fire/ooze puddles) are never replaced.
    LingeringZone ground_pool;
    ground_pool.id = 0x5429e6ccd8d89999ULL;
    ground_pool.name = "GoblinShaman_OozingBomb_LingeringEffect";
    ground_pool.attach = "";

    assert(!CreatureZoneLifecyclePolicy::should_replace_on_place(ground_pool, ground_pool, {}));
    assert(!CreatureZoneLifecyclePolicy::should_replace_on_place(
        foreboding, ground_pool, {"Bandit_Musician_ForebodingMelody_Persist_Effect"}));
    assert(!CreatureZoneLifecyclePolicy::should_replace_on_place(
        ground_pool, gleeful, {"GoblinShaman_OozingBomb_Persist_Effect"}));

    // 5. Partial prefix without underscore separator must not false-match another zone.
    LingeringZone similar_prefix;
    similar_prefix.id = 0x5429e6ccd8d80099ULL;
    similar_prefix.name = "Bandit_Musician_ForebodingMelodyExtended_Lingering";
    similar_prefix.attach = "AttachedOwner";
    assert(!CreatureZoneLifecyclePolicy::should_replace_on_place(
        similar_prefix, gleeful, {"Bandit_Musician_ForebodingMelody_Persist_Effect"}));

    std::printf("test_creature_zone_lifecycle_policy: ok\n");
    return 0;
}
