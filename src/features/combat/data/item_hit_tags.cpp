#include "features/combat/data/item_hit_tags.h"

#include "abilities/weapon_attack_catalog.h"
#include "abilities/ability_catalog.h"
#include "world/character.h"

#include <algorithm>

namespace aoc::combat {

std::optional<std::vector<std::string>> current_item_gameplay_tags(
    const world::CharacterSnapshot& caster, const abilities::WeaponAttackCatalog& weapons) {
    if (!caster.held_items_declared || !caster.ranged_weapon_declared) return std::nullopt;
    // 146A62577..146A625A3 chooses Primary15/Ranged17 from the current
    // PlayerCombatInfo flag; 1465329E2 reads GameplayTags+0x2D0. SDK's
    // EEquipSlot and FItemRecord identify both; docs/tank-fixes.md.
    const uint8_t slot = caster.using_ranged_weapon ? 17 : 15;
    const auto item = std::find_if(caster.held_items.begin(), caster.held_items.end(),
        [slot](const auto& held) { return held.equip_slot == slot; });
    if (item == caster.held_items.end()) return std::vector<std::string>{};
    // Always consult the real equipped weapon rather than any cosmetic weapon skin override (#1987).
    const uint64_t weapon_id = item->combat_record_guid ? item->combat_record_guid : item->record_guid;
    if (!weapon_id) return std::vector<std::string>{};
    const auto* weapon = weapons.find(weapon_id);
    return weapon ? weapon->gameplay_tags : std::nullopt;
}

bool reviewed_item_hit(const abilities::AbilityDefinition* ability) {
    return ability && ((ability->class_name == "WeaponCombo" && ability->name.starts_with("WeaponCombo_"))
                       || (ability->class_name == "Old-WeaponCombo" && ability->name.starts_with("Old-WeaponCombo_")));
}

}  // namespace aoc::combat
