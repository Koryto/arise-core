// Holds the bodies moved out of npc_stats.h.
// The header's own file comment explains the thing.
#include "world/npc_stats.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::world {

NpcStatCatalog NpcStatCatalog::load(const std::filesystem::path& path) {
        NpcStatCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& row : document.value("records", nlohmann::json::array())) {
            NpcStatDistribution entry;
            entry.class_name = row.value("class_name", std::string{});
            if (entry.class_name.empty()) continue;
            // The object is named, not taken from `value(...)` inline: that
            // returns a temporary and `items()` hands back a reference into
            // it, which dies before the loop body runs.
            const auto weights = row.value("weights", nlohmann::json::object());
            int total_weight = 0;
            for (const auto& [stat, weight] : weights.items()) {
                const auto w = weight.get<int>();
                if (w < 0 || w > 10000) throw std::runtime_error("weight for stat " + stat + " outside range [0,10000] in " + entry.class_name);
                entry.weights[stat] = w;
                total_weight += w;
            }
            if (total_weight <= 0) throw std::runtime_error("total weight must be positive in " + entry.class_name);
            catalog.records_.push_back(std::move(entry));
        }
        return catalog;
}

const NpcStatDistribution* NpcStatCatalog::find(std::string_view archetype) const {
        const auto it = std::find_if(records_.begin(), records_.end(), [&](const auto& row) {
            return row.class_name == archetype || row.class_name == std::string(archetype) + "_C";
        });
        return it == records_.end() ? nullptr : &*it;
}

int32_t NpcStatCatalog::max_health(const stats::StatDesignData& design, std::string_view archetype,
                                   uint32_t level, int elite_rank,
                                   const std::map<std::string, int>* weights,
                                   const std::string& scaling) const {
        const auto value = stat(design, archetype, level, kMaxHealthStat, elite_rank, weights,
                                scaling);
        return std::isfinite(value) && value > 0 && static_cast<double>(value) < 2147483647.0
            ? static_cast<int32_t>(std::lround(value)) : 0;
}

float NpcStatCatalog::reward_multiplier(const stats::StatDesignData& design, std::string_view archetype,
                                        uint32_t level, int elite_rank,
                                        const std::map<std::string, int>* weights,
                                        const std::string& scaling,
                                        const std::vector<std::string>* tags) const {
        auto sheet = sheet_for(design, archetype, level, elite_rank, weights, scaling, tags);
        if (!sheet) return 1.0f;
        const auto expression = "EvalFormula($#" + std::to_string(stats::kStatFormulaType) + ":"
                              + std::to_string(kRewardMultiplierFormula) + "$)";
        const auto value = sheet->evaluate(expression, "NPC reward multiplier");
        // A design record this server cannot evaluate must not silently wipe
        // out the reward: fall back to the unmultiplied curve.
        return value > 0 ? value : 1.0f;
}

float NpcStatCatalog::experience_decay(const stats::StatDesignData& design, uint32_t npc_level,
                                       uint32_t player_level) {
        stats::StatSheetInput input;
        input.level = npc_level;
        input.player_level = player_level;
        input.lists = chain();
        stats::StatSheet sheet(design, input);
        const auto expression = "EvalE($#" + std::to_string(stats::kStatEquationType) + ":"
                              + std::to_string(kExperienceDecayEquation) + "$)";
        const auto value = sheet.evaluate(expression, "experience decay");
        // A record this server cannot evaluate must not wipe out the reward.
        return value > 0 ? value : 1.0f;
}

std::optional<stats::StatSheet> NpcStatCatalog::sheet_for(const stats::StatDesignData& design,
                                                          std::string_view archetype, uint32_t level,
                                                          int elite_rank,
                                                          const std::map<std::string, int>* weights,
                                                          const std::string& scaling,
                                                          const std::vector<std::string>* tags) const {
        const auto* row = find(archetype);
        if (!row && !weights) return std::nullopt;
        stats::StatSheetInput input;
        input.level = level;
        input.lists = chain(scaling);
        input.stat_distribution = weights ? *weights : row->weights;
        input.elite_rank = elite_rank;
        if (tags) input.npc_tags = *tags;
        return stats::StatSheet(design, input);
}

}  // namespace aoc::world
