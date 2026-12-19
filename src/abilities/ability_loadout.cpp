// Holds the bodies moved out of ability_loadout.h.
// The header's own file comment explains the thing.
#include "abilities/ability_loadout.h"

#include <algorithm>

namespace aoc::abilities {

bool AbilityLoadout::is_weapon_attack(const WeaponAttackCatalog* weapons, uint64_t ability_id,
                                      uint64_t primary_weapon, uint64_t ranged_weapon) {
    if (!weapons) return false;
    const auto* melee = weapons->find(primary_weapon);
    const auto* ranged = weapons->find(ranged_weapon);
    return (melee && melee->ability_id == ability_id) || (ranged && ranged->ability_id == ability_id);
}

bool AbilityLoadout::weapon_requirement_met(const std::string& wanted, bool own_attack, bool ranged_drawn,
                                            uint64_t primary_weapon, uint64_t ranged_weapon) {
    if (wanted != "melee" && wanted != "ranged") return true;
    if (own_attack)
        return !((wanted == "melee" && ranged_drawn) || (wanted == "ranged" && !ranged_drawn));
    return !((wanted == "melee" && !primary_weapon) || (wanted == "ranged" && !ranged_weapon));
}

AbilityLoadout::AbilityLoadout(const AbilityCatalog& catalog, const WeaponAttackCatalog* weapons,
                               const SkillTreeCatalog* trees, Rules rules, KnownAttacks known_attacks)
    : catalog_(catalog), weapons_(weapons), trees_(trees), rules_(rules), known_attacks_(known_attacks) {}

std::vector<uint64_t> AbilityLoadout::abilities(const Character& character) const {
    std::vector<uint64_t> out = shared_abilities();
    append(out, class_abilities(character));
    // The drawn set's attack only, under either rule (`Rules` in the header); both worn sets' only under `Playtest`
    // with `KnownAttacks::BothSets`, the rule before R4-2 (AOC_DRAWN_SET_ATTACK_OFF=1).
    if (rules_ == Rules::Playtest && known_attacks_ == KnownAttacks::BothSets)
        append(out, worn_weapon_attacks(character));
    else if (const auto* weapon = drawn_weapon(character))
        append(out, {weapon->ability_id});
    append(out, character.granted);
    return out;
}

std::vector<uint64_t> AbilityLoadout::records_to_load(const Character& character) const {
    std::vector<uint64_t> out = shared_abilities();
    append(out, class_abilities(character));
    append(out, worn_weapon_attacks(character));
    append(out, character.granted);
    return out;
}

std::vector<uint64_t> AbilityLoadout::shared_abilities() const {
    std::vector<uint64_t> out = catalog_.of_class(kSharedClass);
    // The emotes too: retail's KnownAbilities hold exactly the Emote actives the grant table names, 32 of 50
    // ("aoc_tank_everything_20260203_211909.pcap", a bit-shifted search of every Emote id; docs/emotes.md).
    append(out, catalog_.of_class(kEmoteClass));
    if (!catalog_.grants_read()) return out;
    out.erase(std::remove_if(out.begin(), out.end(),
                             [this](uint64_t id) { return !catalog_.granted(id); }),
             out.end());
    return out;
}

std::vector<uint64_t> AbilityLoadout::class_abilities(const Character& character) const {
    if (character.class_name.empty()) return {};
    if (rules_ == Rules::Playtest) return whole_class_abilities(character);
    if (!trees_ || !trees_->complete(character.class_name))
        return whole_class_abilities(character);
    return tree_abilities(character);
}

std::vector<uint64_t> AbilityLoadout::tree_abilities(const Character& character) const {
    std::vector<uint64_t> out;
    if (!trees_) return out;
    append(out, trees_->automatic_abilities(character.class_name,
                                            static_cast<int>(character.level)));
    for (const auto rank : character.purchased_skills)
        if (const auto ability = trees_->ability_of_rank(rank)) append(out, {ability});
    return out;
}

std::vector<uint64_t> AbilityLoadout::whole_class_abilities(const Character& character) const {
    std::vector<uint64_t> out = catalog_.of_class(character.class_name);
    append(out, tree_abilities(character));
    return out;
}

std::vector<uint64_t> AbilityLoadout::worn_weapon_attacks(const Character& character) const {
    std::vector<uint64_t> out;
    if (!weapons_) return out;
    for (const auto item : character.equipped_weapons)
        if (const auto* attack = weapons_->find(item)) append(out, {attack->ability_id});
    return out;
}

const WeaponAttack* AbilityLoadout::drawn_weapon(const Character& character) const {
    if (!weapons_) return nullptr;
    const uint64_t drawn = character.ranged_drawn ? character.ranged_weapon : character.primary_weapon;
    const uint64_t other = character.ranged_drawn ? character.primary_weapon : character.ranged_weapon;
    const auto* weapon = weapons_->find(drawn);
    if (!weapon || !weapon->skill_line_id) weapon = weapons_->find(other);
    if (!weapon || !weapon->skill_line_id) return nullptr;
    return weapon;
}

}
