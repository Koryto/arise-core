#include "features/combat/data/target_sorting.h"
#include "abilities/targeting_catalog.h"
#include <nlohmann/json.hpp>
#include <utility>

namespace aoc::abilities {

std::optional<std::vector<TargetSorting>> target_sorting_from_json(const nlohmann::json& row) {
    const auto found = row.find("sorting");
    if (found == row.end() || !found->is_array()) return std::nullopt;
    std::vector<TargetSorting> result;
    for (const auto& value : *found) {
        if (!value.is_object() || !value.contains("method") || !value["method"].is_string()
            || !value.contains("filter") || !value["filter"].is_string()
            || !value.contains("score") || !value["score"].is_string()) return std::nullopt;
        const auto method = value["method"].get<std::string>();
        TargetSorting parsed;
        if (method == "None") parsed.method = TargetSortingMethod::None;
        else if (method == "Distance") parsed.method = TargetSortingMethod::Distance;
        else if (method == "Angle") parsed.method = TargetSortingMethod::Angle;
        else if (method == "Random") parsed.method = TargetSortingMethod::Random;
        else if (method == "Score") parsed.method = TargetSortingMethod::Score;
        else return std::nullopt;
        parsed.filter = value["filter"].get<std::string>();
        parsed.score = value["score"].get<std::string>();
        result.push_back(std::move(parsed));
    }
    return result;
}

const std::vector<TargetSorting>* TargetingCatalog::sorting_named(std::string_view record) const {
    const auto found = sorting_.find(std::string(record));
    return found == sorting_.end() ? nullptr : &found->second;
}

}  // namespace aoc::abilities
