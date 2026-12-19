// Holds the bodies moved out of hunting_interactions.h.
// The header's own file comment explains the thing.
#include "world/gathering/hunting_interactions.h"

#include <fstream>

#include <nlohmann/json.hpp>

namespace aoc::world {

HuntingInteractionCatalog HuntingInteractionCatalog::load(const std::filesystem::path& path) {
    HuntingInteractionCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    // Bound to a local: `.items()` on the temporary `value()` returns
    // would iterate a destroyed object.
    const auto creatures = document.value("creatures", nlohmann::json::object());
    for (const auto& entry : creatures) {
        const auto asset = entry.value("population_asset_id", std::string{});
        const auto gathering = entry.value("gathering_interaction_id", std::string{});
        const auto component = entry.value("component_def_id", std::string{});
        const auto player = entry.value("player_interaction_def_id", std::string{});
        if (asset.empty() || gathering.empty() || component.empty() || player.empty()) continue;
        catalog.entries_[std::stoull(asset, nullptr, 0)] = HuntingInteraction{
            std::stoull(gathering, nullptr, 0), std::stoull(component, nullptr, 0),
            std::stoull(player, nullptr, 0)};
    }
    return catalog;
}

}  // namespace aoc::world