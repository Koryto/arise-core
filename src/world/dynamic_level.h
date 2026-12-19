#pragma once

#include "world/npc.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace aoc::world {

// One RiverlandsPoP FloatCurve, as nearest-integer key Values at Time 0..6.
// Time is the owning node's level. The packages store the integers with a
// ulp of noise (1.9999999 for 2); the design file already rounded them.
struct DynamicLevelCurve {
    std::array<int, 7> offset{};

    // Node levels outside 0..6 have no key. The packages name no extrapolation
    // mode, so the end key is used rather than extending the slope.
    int offset_at(int node_level) const {
        if (node_level < 0) node_level = 0;
        if (node_level > 6) node_level = 6;
        return offset[static_cast<size_t>(node_level)];
    }
};

// design/dynamic-level-curves.json: the nine curves and which population
// guid uses which. A guid that is not listed has no curve to evaluate.
class DynamicLevelTable {
public:
    static DynamicLevelTable load(const std::filesystem::path& path);

    const DynamicLevelCurve* curve_for(uint64_t population_guid) const;
    const DynamicLevelCurve* find(const std::string& name) const;
    size_t curve_count() const { return curves_.size(); }
    size_t row_count() const { return by_guid_.size(); }

private:
    std::unordered_map<std::string, DynamicLevelCurve> curves_;
    std::unordered_map<uint64_t, std::string> by_guid_;
};

// Level = rolled base + curve(node level). The offset is also kept for
// UCharacterInfo handle 14. A row with no owning node, or a guid with no
// curve, is left as rolled. Calling it again reads `level_base`, so a node
// level change replaces the previous offset instead of stacking it.
void apply_dynamic_level(NpcPlacement& placement, const DynamicLevelTable& table, int node_level);

}  // namespace aoc::world
