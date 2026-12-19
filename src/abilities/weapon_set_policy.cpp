// The rules of weapon_set_policy.h.
#include "abilities/weapon_set_policy.h"

namespace aoc::abilities {

WeaponSetPolicy::Answer WeaponSetPolicy::answer(bool drawn_ranged, bool requested,
                                                std::chrono::milliseconds since_answer) {
    if (requested != drawn_ranged) return Answer::Switch;
    return since_answer >= kSettle ? Answer::Resync : Answer::Wait;
}

std::optional<bool> WeaponSetPolicy::set_of_attack(const WeaponAttackCatalog* weapons, uint64_t ability_id,
                                                   uint64_t primary_weapon, uint64_t ranged_weapon) {
    if (!weapons || !ability_id) return std::nullopt;
    const auto* melee = weapons->find(primary_weapon);
    const auto* ranged = weapons->find(ranged_weapon);
    const bool of_melee = melee && melee->ability_id == ability_id;
    const bool of_ranged = ranged && ranged->ability_id == ability_id;
    if (of_melee == of_ranged) return std::nullopt;
    return of_ranged;
}

std::optional<bool> WeaponSetPolicy::set_to_adopt(const WeaponAttackCatalog* weapons, uint64_t ability_id,
                                                  uint64_t primary_weapon, uint64_t ranged_weapon,
                                                  bool drawn_ranged, std::chrono::milliseconds since_answer) {
    const auto set = set_of_attack(weapons, ability_id, primary_weapon, ranged_weapon);
    if (!set || *set == drawn_ranged || since_answer < kSettle) return std::nullopt;
    return set;
}

bool WeaponSetPolicy::login_draws_ranged(std::string_view class_name, uint64_t primary_weapon,
                                         uint64_t ranged_weapon) {
    // Not the Bard (weapon_set_policy.h): a retail Bard logs in with its melee set drawn.
    const bool prefers_ranged = class_name == "Ranger" || class_name == "Mage" || class_name == "Summoner";
    return prefers_ranged ? (ranged_weapon != 0 || primary_weapon == 0) : (primary_weapon == 0 && ranged_weapon != 0);
}

bool WeaponSetPolicy::after_equipment(bool drawn_ranged, uint64_t primary_weapon, uint64_t ranged_weapon) {
    if (drawn_ranged && !ranged_weapon && primary_weapon) return false;
    if (!drawn_ranged && !primary_weapon && ranged_weapon) return true;
    return drawn_ranged;
}

}  // namespace aoc::abilities
