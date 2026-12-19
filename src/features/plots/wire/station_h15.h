#pragma once
// Which h15 a plot station's InteractableComponent carries, from the class
// Blueprint's own CurrentInputStates (docs/Artisanship), confirmed against
// retail opens (docs/crafting.md "18 opens"; design generator/
// proc_ic_shapes.json). A class not in the override set does not override.
// Processing versus crafting is the plot actor's kind, not a name guess.
//
// The answer is a world::StationInputStates, the type the crafting catalog
// gives its town stations (design/crafting-stations.json "input_states"), and
// the bits are CraftingStationEmitter::write_input_states'. The catalog lists
// only the 20 town station classes; this table covers the other tiers and the
// Commodity/CratePacking/FTUE/Preview classes the catalog lacks, so it stays.
// On the classes both name, they agree.
#include "world/station_input_states.h"

#include <cstddef>
#include <string_view>

namespace aoc::net {

// Blueprint filename without .json. Sorted. A class whose export sets
// CurrentInputStates on the class itself (docs/Artisanship, 2026-10-27 scan
// of origin/develop). Not a tier rule: Tailoring_T1/T2/T5 override and
// Tailoring_T3/T4 do not.
inline constexpr std::string_view kStationTemplateOverrides[] = {
    "CraftingStation_ArcaneEngineering_T1", "CraftingStation_ArcaneEngineering_T2",
    "CraftingStation_ArcaneEngineering_T3", "CraftingStation_ArcaneEngineering_T4",
    "CraftingStation_ArcaneEngineering_T5", "CraftingStation_Armorsmithing_T1",
    "CraftingStation_Armorsmithing_T2",     "CraftingStation_Armorsmithing_T3",
    "CraftingStation_Armorsmithing_T4",     "CraftingStation_Armorsmithing_T5",
    "CraftingStation_Carpentry_T1",         "CraftingStation_Carpentry_T2",
    "CraftingStation_Carpentry_T3",         "CraftingStation_Carpentry_T4",
    "CraftingStation_Carpentry_T5",         "CraftingStation_Commodity_Citizen",
    "CraftingStation_Commodity_Guild",      "CraftingStation_Commodity_Harbor",
    "CraftingStation_Commodity_Market",     "CraftingStation_Commodity_Node",
    "CraftingStation_Commodity_Starter",    "CraftingStation_CratePacking_T0",
    "CraftingStation_CratePacking_T1",      "CraftingStation_Jeweler_T1",
    "CraftingStation_Jeweler_T2",           "CraftingStation_Jeweler_T3",
    "CraftingStation_Jeweler_T4",           "CraftingStation_Jeweler_T5",
    "CraftingStation_Leatherworking_T1",    "CraftingStation_Leatherworking_T2",
    "CraftingStation_Leatherworking_T3",    "CraftingStation_Leatherworking_T4",
    "CraftingStation_Leatherworking_T5",    "CraftingStation_Scribing_T5",
    "CraftingStation_Tailoring_T1",         "CraftingStation_Tailoring_T2",
    "CraftingStation_Tailoring_T5",         "CraftingStation_Weaponsmithing_T5",
    "ProcessingStation_Alchemy_FTUE",       "ProcessingStation_AnimalHusbandry_T1",
    "ProcessingStation_Cooking_T1",         "ProcessingStation_Farming_T1",
    "ProcessingStation_Farming_T5",         "ProcessingStation_Lumbermilling_FTUE",
    "ProcessingStation_Lumbermilling_T1",   "ProcessingStation_Lumbermilling_T1_Preview",
    "ProcessingStation_Lumbermilling_T2",
    "ProcessingStation_Lumbermilling_T3",   "ProcessingStation_Metalworking_T1",
    "ProcessingStation_Stonemasonry_FTUE",  "ProcessingStation_Tanning_T1",
    "ProcessingStation_Weaving_T1",
};

// Leaf of a package path, a /Game/.../Class.Class_C path, or a Default__Class_C
// name. "14540850852018961029" (a fixture with no path) comes back unchanged.
inline std::string_view station_class_name(std::string_view class_path) {
    const auto slash = class_path.rfind('/');
    auto leaf = slash == std::string_view::npos ? class_path : class_path.substr(slash + 1);
    const auto dot = leaf.find('.');
    if (dot != std::string_view::npos) leaf = leaf.substr(0, dot);
    constexpr std::string_view kDefault = "Default__";
    if (leaf.size() > kDefault.size() && leaf.substr(0, kDefault.size()) == kDefault)
        leaf.remove_prefix(kDefault.size());
    if (leaf.size() > 2 && leaf.substr(leaf.size() - 2) == "_C") leaf.remove_suffix(2);
    return leaf;
}

inline bool station_overrides_template(std::string_view class_path) {
    const auto name = station_class_name(class_path);
    std::size_t lo = 0;
    std::size_t hi = sizeof(kStationTemplateOverrides) / sizeof(kStationTemplateOverrides[0]);
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        const int cmp = name.compare(kStationTemplateOverrides[mid]);
        if (cmp == 0) return true;
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return false;
}

// `processing` is the plot actor kind (ProcessingStation), not a guess from
// the class name. A class the override set does not name does not override:
// crafting then carries the 92-bit h15, processing the 80-bit one. That is
// the constructor-zero failure if the wire sends nothing, and it is what
// retail sends for every no-override class captured.
inline world::StationInputStates h15_for_station(std::string_view class_path, bool processing) {
    const bool over = station_overrides_template(class_path);
    using world::StationInputStates;
    if (processing) return over ? StationInputStates::TemplateOverride : StationInputStates::FourPublic;
    return over ? StationInputStates::None : StationInputStates::CraftingPublic;
}

}  // namespace aoc::net
