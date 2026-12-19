#include "items/creature_gear_gate.h"

namespace aoc::items {

bool is_generic_gear_branch(std::string_view table_name) {
    if (!table_name.starts_with("BaseLoot_")) return false;
    return table_name.ends_with("_Gear") || table_name.ends_with("_Recipe");
}

bool drops_generic_gear(const std::vector<std::string>& tags, std::string_view class_name, bool boss) {
    if (boss) return true;
    if (const auto dot = class_name.rfind('.'); dot != std::string_view::npos) class_name = class_name.substr(dot + 1);
    if (class_name.find("RareSpawn") != std::string_view::npos || class_name.find("Boss") != std::string_view::npos)
        return true;
    for (const auto& tag : tags)
        for (const auto family : kGearDroppingFamilies)
            if (gameplay_tag_matches(tag, family)) return true;
    return false;
}

LootRoller::TableSkip generic_gear_skip(bool drops) {
    if (drops) return {};
    return [](const RewardTable& table) { return is_generic_gear_branch(table.name); };
}

}  // namespace aoc::items
