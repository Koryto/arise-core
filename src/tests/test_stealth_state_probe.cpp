// Unit tests for StealthStateProbe (world/stealth_state_probe.h):
// verifies zero-allocation in-place stealth/reveal/camouflage detection matches
// Character::standing_effects(now) across status effects and ability effects.
#include "world/character.h"
#include "world/stealth_perception.h"
#include "world/stealth_state_probe.h"

#include <cstdio>
#undef NDEBUG
#include <cassert>

using aoc::world::ActiveEffect;
using aoc::world::Character;
using aoc::world::CharacterIdentity;
using aoc::world::EffectClock;
using aoc::world::StatusEffect;
using aoc::world::StealthState;
using aoc::world::StealthStateProbe;

namespace {

Character make_character() {
    CharacterIdentity id;
    id.id = "char-stealth-test";
    id.world_id = "verra";
    id.name = "Shadow";
    id.class_name = "Rogue";
    id.level = 10;
    return Character(id, 100.0f, 100.0f, 100.0f);
}

void assert_matches_standing(const Character& character) {
    const auto now = EffectClock::now();
    const auto standing = character.standing_effects(now);
    const auto probed = StealthStateProbe::inspect(character);
    assert(aoc::world::is_stealthed(probed) == aoc::world::is_stealthed(standing));
    assert(aoc::world::is_revealed_from_stealth(probed) == aoc::world::is_revealed_from_stealth(standing));
    assert(aoc::world::is_stealthed_to_observers(probed) == aoc::world::is_stealthed_to_observers(standing));
    assert(aoc::world::in_camouflage(probed) == aoc::world::in_camouflage(standing));
}

} // namespace

int main() {
    const auto now = EffectClock::now();

    // 1. Clean character: not stealthed, not revealed, not camouflaged.
    {
        auto ch = make_character();
        assert(StealthStateProbe::inspect(ch) == (StealthState{false, false, false}));
        assert_matches_standing(ch);
    }

    // 2. Rogue_Stealth in status effects.
    {
        auto ch = make_character();
        StatusEffect stealth;
        stealth.name = "Rogue_Stealth";
        stealth.record = aoc::world::kStealthEffectIds[0];
        stealth.applied = now;
        ch.hold_status(stealth);
        const auto state = StealthStateProbe::inspect(ch);
        assert(aoc::world::is_stealthed(state));
        assert(aoc::world::is_stealthed_to_observers(state));
        assert(!aoc::world::in_camouflage(state));
        assert_matches_standing(ch);

        // Revealed by Mage_ArcaneEye_Reveal: owner still stealthed, observers see through it.
        StatusEffect reveal;
        reveal.name = "Mage_ArcaneEye_Reveal";
        reveal.record = aoc::world::kMageArcaneEyeRevealEffectId;
        reveal.applied = now;
        ch.hold_status(reveal);
        const auto revealed = StealthStateProbe::inspect(ch);
        assert(aoc::world::is_stealthed(revealed));
        assert(aoc::world::is_revealed_from_stealth(revealed));
        assert(!aoc::world::is_stealthed_to_observers(revealed));
        assert_matches_standing(ch);
    }

    // 3. Ranger_Camouflage on the ability-effect list (ActiveEffect).
    {
        auto ch = make_character();
        ActiveEffect camo;
        camo.ability_id = 1;
        camo.effect_id = aoc::world::kRangerCamouflageEffectId;
        camo.name = "Ranger_Camouflage";
        camo.seconds_left = 10.0;
        ch.apply_effect(camo);
        const auto state = StealthStateProbe::inspect(ch);
        assert(aoc::world::is_stealthed(state));
        assert(aoc::world::is_stealthed_to_observers(state));
        assert(aoc::world::in_camouflage(state));
        assert_matches_standing(ch);
    }

    // 4. Summoner_PhaseOut on status effects.
    {
        auto ch = make_character();
        StatusEffect phase;
        phase.name = "Summoner_PhaseOut";
        phase.record = aoc::world::kSummonerPhaseOutEffectId;
        phase.applied = now;
        ch.hold_status(phase);
        const auto state = StealthStateProbe::inspect(ch);
        assert(aoc::world::is_stealthed(state));
        assert(aoc::world::is_stealthed_to_observers(state));
        assert(!aoc::world::in_camouflage(state));
        assert_matches_standing(ch);
    }

    std::printf("  [ok] StealthStateProbe matches Character::standing_effects across all stealth/reveal/camo states\n");
    return 0;
}
