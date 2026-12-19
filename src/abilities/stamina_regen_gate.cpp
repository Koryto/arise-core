#include "abilities/stamina_regen_gate.h"

#include <algorithm>
#include <string>

#include "abilities/effect_record_catalog.h"

namespace aoc::abilities {

bool stops_stamina_regen(uint64_t effect_record) {
    return effect_record == 0x5429e65edb1c0002ULL ||  // General_Stamina_DisableRegen
           effect_record == kDodgeEvasionEffect ||   // General_Dodge_Evasion
           effect_record == 0x5429e67d764e0422ULL ||  // General_Guard_GuardBreak_Stun
           effect_record == 0x5429e65ec6e90000ULL;    // General_Guard
}

bool tagged_stamina_regen_hold(const EffectRecordCatalog& records, uint64_t effect_record) {
    const auto* effect = records.find_by_id(effect_record);
    return effect && std::find(effect->tags.begin(), effect->tags.end(), "Effect.DisableStamRegen")
                         != effect->tags.end();
}

}  // namespace aoc::abilities
