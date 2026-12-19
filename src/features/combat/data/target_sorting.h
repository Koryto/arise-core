#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace aoc::abilities {

// SDK ETargetSortingMethod; FAbilityTargetingRecordBase::Sorting +0x40.
enum class TargetSortingMethod : uint8_t { None = 0, Distance = 1, Angle = 2, Random = 3, Score = 4 };

struct TargetSorting {
    TargetSortingMethod method = TargetSortingMethod::None;
    std::string filter;
    std::string score;
};

// Missing/invalid differs from the native empty array.
std::optional<std::vector<TargetSorting>> target_sorting_from_json(const nlohmann::json& row);

}  // namespace aoc::abilities
