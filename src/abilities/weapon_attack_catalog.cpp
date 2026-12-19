// Holds the bodies moved out of weapon_attack_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/weapon_attack_catalog.h"

#include <utility>

namespace aoc::abilities {

WeaponAttackCatalog WeaponAttackCatalog::load(const std::filesystem::path& path) {
    WeaponAttackCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    for (const auto& entry : document.value("weapons", nlohmann::json::array())) {
        const auto item = entry.value("item_id", std::string{});
        const auto ability = entry.value("attack_ability_id", std::string{});
        if (item.empty() || ability.empty()) continue;
        WeaponAttack attack;
        attack.item_id = std::stoull(item, nullptr, 0);
        attack.ability_id = std::stoull(ability, nullptr, 0);
        attack.name = entry.value("name", std::string{});
        attack.ability_name = entry.value("attack_ability_name", std::string{});
        const auto line = entry.value("skill_line_id", std::string{});
        const auto line_type = entry.value("skill_line_type_id", std::string{});
        if (!line.empty()) attack.skill_line_id = std::stoull(line, nullptr, 0);
        if (!line_type.empty()) attack.skill_line_type = std::stoull(line_type, nullptr, 0);
        attack.skill_line_name = entry.value("skill_line_name", std::string{});
        if (const auto tags = entry.find("gameplay_tags"); tags != entry.end())
            attack.gameplay_tags = tags->get<std::vector<std::string>>();
        catalog.attacks_.push_back(std::move(attack));
    }
    std::sort(catalog.attacks_.begin(), catalog.attacks_.end(),
              [](const auto& left, const auto& right) { return left.item_id < right.item_id; });
    return catalog;
}

const WeaponAttack* WeaponAttackCatalog::find(uint64_t item_id) const {
    const auto it = std::lower_bound(attacks_.begin(), attacks_.end(), item_id,
                                     [](const WeaponAttack& attack, uint64_t id) { return attack.item_id < id; });
    return it != attacks_.end() && it->item_id == item_id ? &*it : nullptr;
}

}  // namespace aoc::abilities
