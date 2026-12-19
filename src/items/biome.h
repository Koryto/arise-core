#pragma once
// EBiomeType (client type layout):
// the number `GetNodeBiome()` answers and an `EBiomeType::X` literal reads as.
// Shared by a creature's loot (items/creature_loot.h, the biome of where it
// stood) and a gathering roll (world/gathering/gathering.cpp, the biome of
// the node), so the two never disagree on what a name means.
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace aoc::items {

inline constexpr std::array<std::string_view, 22> kBiomeNames{
    "Default", "AlpineForest", "AncientForest", "ArcticTundra", "Asian", "Badlands", "Desert", "Fjords",
    "Glacier", "Grasslands", "Iceland", "Jungle", "MagicalForest", "RedwoodForest", "Riverlands", "Swamp",
    "Taiga", "TabletopMountains", "Tropics", "Volcano", "UnderRealm", "Highlands"};

/// "Riverlands" or "EBiomeType::Riverlands" -> 14; nothing for a name the
/// enum does not declare.
inline std::optional<uint8_t> biome_value(std::string_view name) {
    if (const auto colons = name.rfind("::"); colons != std::string_view::npos) name = name.substr(colons + 2);
    for (size_t i = 0; i < kBiomeNames.size(); ++i)
        if (kBiomeNames[i] == name) return static_cast<uint8_t>(i);
    return std::nullopt;
}

/// The name of an EBiomeType value, for a log line; "?" past the enum's end.
inline std::string_view biome_name(uint8_t value) {
    return value < kBiomeNames.size() ? kBiomeNames[value] : std::string_view("?");
}

}
