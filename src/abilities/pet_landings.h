#pragma once
// What an owner's ability puts on the Summoner's pet rather than on the
// Summoner (design/ability-hits.json, design/effect-records.json).
//
// Three shapes reach the pet, each read off the data:
//
//   own hit   a hit of the ability's own whose key's targeting is
//             `Default_TargetPet*` and whose mask takes no Self:
//             `Summoner_Amplify` (key 1, targeting key 1 `Default_TargetPet`,
//             ApplicableTargets 4) puts `Summoner_Amplify` on the pet.
//   link      a recursive link aimed `Default_TargetPet*` from one of the
//             ability's own hits: `Summoner_PhaseOut` (Self) recurses into
//             `Summoner_PhaseOut_Pet` (Ally), which puts `Summoner_PhaseOut`
//             on the pet as well.
//   tick      the same link from the tick hit of an effect one of its own
//             hits puts on the owner: `Summoner_Bond` (endless, TickTimer 9,
//             no IgnoreInitialTick) ticks `Summoner_Bond_Apply`, which
//             recurses into `Summoner_Bond_ApplyPet` -> `Summoner_Bond_Pet`
//             (10 s) on the pet. The 10 s outlasts the 9 s tick, so the pet
//             keeps it for as long as the owner keeps `Summoner_Bond`.
//
// Summoner full test 2026-10-11 (build a6ec8f9f96): Bond put
// `Summoner_Bond_Pet` on the Summoner ("Summoner_Bond_Pet on Summoner: 0 stat
// modifiers"), Phase Out never reached the pet, Amplify put its six stat
// modifiers on the Summoner as well as on the pet.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "abilities/ability_hit_catalog.h"
#include "abilities/effect_record_catalog.h"

namespace aoc::abilities {

/// One effect an owner's ability lands on the pet.
struct PetLanding {
    std::string hit;          // the hit that applies it on the pet
    uint64_t effect_id = 0;
    std::string effect;
    std::string requirement;  // the applied effect's own record requirement, asked of the owner
    // Set for the tick shape: the owner's effect whose tick keeps it on the
    // pet, and that tick's period in seconds.
    uint64_t kept_by = 0;
    double tick_seconds = 0;
};

inline bool aimed_at_pet(std::string_view targeting) {
    constexpr std::string_view kHead = "Default_TargetPet";
    // `Default_TargetPetOwner` is the owner, not the pet (world/pet_kit.h).
    return targeting.substr(0, kHead.size()) == kHead && targeting != "Default_TargetPetOwner";
}

namespace detail {
inline void add_effects(std::vector<PetLanding>& out, const EffectHit& hit, const EffectRecordCatalog& records,
                        uint64_t kept_by, double tick_seconds) {
    for (const auto& applied : hit.effects) {
        const auto* record = records.find_by_id(applied.effect_id);
        PetLanding one{hit.name, applied.effect_id, applied.effect, record ? record->requirement : std::string{},
                       kept_by, tick_seconds};
        bool seen = false;
        for (const auto& had : out) seen = seen || had.effect_id == one.effect_id;
        if (!seen) out.push_back(std::move(one));
    }
}

inline void add_links(std::vector<PetLanding>& out, const EffectHit& from, const EffectRecordCatalog& records,
                      uint64_t kept_by, double tick_seconds) {
    for (const auto& link : from.recursive)
        if (aimed_at_pet(link.targeting))
            if (const auto* next = records.hit_by_id(link.hit_id))
                add_effects(out, *next, records, kept_by, tick_seconds);
}
}  // namespace detail

/// Every effect `ability` puts on the pet, in the three shapes above.
inline std::vector<PetLanding> pet_landings(uint64_t ability, const AbilityHitCatalog& hits,
                                            const EffectRecordCatalog& records) {
    constexpr uint8_t kSelf = 1;
    std::vector<PetLanding> out;
    const auto* keys = hits.find(ability);
    if (!keys) return out;
    for (const auto& [key, id] : keys->hits) {
        const auto* own = records.hit_by_id(id);
        if (!own) continue;
        if (aimed_at_pet(hits.targeting_of(ability, key)) && own->targets && !(own->targets & kSelf))
            detail::add_effects(out, *own, records, 0, 0);
        detail::add_links(out, *own, records, 0, 0);
        for (const auto& applied : own->effects) {
            const auto* standing = records.find_by_id(applied.effect_id);
            if (!standing || !(standing->tick_timer > 0)) continue;
            for (const auto& tick : standing->tick)
                if (const auto* fired = records.hit(tick))
                    detail::add_links(out, *fired, records, standing->id, standing->tick_timer);
        }
    }
    return out;
}

/// Whether the ability's press list entry `effect_id` belongs on the pet
/// alone: a pet landing names it and none of the ability's own hits puts it
/// on anyone else. `Summoner_Bond_Pet` and `Summoner_Amplify` are; Phase
/// Out's `Summoner_PhaseOut` is not, its own Self hit puts it on the caster
/// too.
inline bool only_the_pet_gets(uint64_t ability, uint64_t effect_id, const AbilityHitCatalog& hits,
                              const EffectRecordCatalog& records) {
    const auto landings = pet_landings(ability, hits, records);
    bool on_pet = false;
    for (const auto& one : landings) on_pet = on_pet || one.effect_id == effect_id;
    if (!on_pet) return false;
    const auto* keys = hits.find(ability);
    if (!keys) return true;
    for (const auto& [key, id] : keys->hits) {
        const auto* own = records.hit_by_id(id);
        if (!own || (aimed_at_pet(hits.targeting_of(ability, key)) && own->targets && !(own->targets & 1)))
            continue;
        for (const auto& applied : own->effects)
            if (applied.effect_id == effect_id) return false;
    }
    return true;
}

}  // namespace aoc::abilities
