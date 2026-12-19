#include "world/settlement_wildlife_gate.h"

#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aoc::world {
namespace {

uint64_t fnv1a_48(std::string_view text) {
    uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char ch : text) {
        hash ^= static_cast<uint64_t>(ch);
        hash *= 1099511628211ULL;
    }
    const uint64_t folded = (hash ^ (hash >> 48)) & 0x0000FFFFFFFFFFFFULL;
    return folded == 0 ? 1ULL : folded;
}

struct CitizenAnchor {
    double x_cm = 0.0;
    double y_cm = 0.0;
    int node_level_min = 0;
    std::vector<int64_t> nodes;
};

struct CandidatePlacement {
    std::string id;
    double x_cm = 0.0;
    double y_cm = 0.0;
};

}  // namespace

bool SettlementWildlifeGate::is_settlement_layout_region(std::string_view region) {
    return region.rfind("LAYOUT_", 0) == 0;
}

bool SettlementWildlifeGate::is_guard_class(const NpcPlacement& placement) {
    if (placement.monster_definition &&
        placement.monster_definition->class_path.find("/Guards/") != std::string::npos) {
        return true;
    }
    return placement.archetype.find("Guard") != std::string::npos;
}

SettlementWildlifeGate::Result SettlementWildlifeGate::apply(const MonsterPopulation& layout_population,
                                                             PopulationGates& layout_gates, const Config& config) {
    Result out;
    if (config.overlap_radius_cm <= 0.0 || config.min_settlement_level < 1) return out;

    struct RegionBucket {
        std::vector<CitizenAnchor> citizens;
        std::vector<CandidatePlacement> ungated;
        std::unordered_set<std::string> seen_citizen_ids;
        std::unordered_set<std::string> seen_ungated_ids;
    };
    std::map<std::string, RegionBucket> regions;

    const auto inspect = [&](const NpcPlacement& placement) {
        if (!is_settlement_layout_region(placement.region)) return;
        if (!std::isfinite(placement.x_cm) || !std::isfinite(placement.y_cm)) return;
        auto& bucket = regions[placement.region];
        const auto* filter = layout_gates.filter_of(placement.id);
        if (filter) {
            if (!filter->nodes.empty() && filter->node_level_min >= config.min_settlement_level &&
                !is_guard_class(placement) && bucket.seen_citizen_ids.insert(placement.id).second) {
                bucket.citizens.push_back({placement.x_cm, placement.y_cm, filter->node_level_min, filter->nodes});
            }
        } else if (bucket.seen_ungated_ids.insert(placement.id).second) {
            bucket.ungated.push_back({placement.id, placement.x_cm, placement.y_cm});
        }
    };

    for (const auto& placement : layout_population.placements) inspect(placement);
    for (const auto& [slot, alternatives] : layout_population.alternatives) {
        (void)slot;
        for (const auto& alternative : alternatives) inspect(alternative.placement);
    }

    const double radius_sq = config.overlap_radius_cm * config.overlap_radius_cm;
    for (const auto& [region, bucket] : regions) {
        if (bucket.citizens.empty() || bucket.ungated.empty()) continue;
        size_t region_gated = 0;

        for (const auto& candidate : bucket.ungated) {
            int lowest_citizen_level = 0;
            const CitizenAnchor* chosen_citizen = nullptr;
            double best_dist_sq = radius_sq + 1.0;

            for (const auto& citizen : bucket.citizens) {
                const double dx = candidate.x_cm - citizen.x_cm;
                const double dy = candidate.y_cm - citizen.y_cm;
                const double dist_sq = dx * dx + dy * dy;
                if (dist_sq > radius_sq) continue;
                const int lvl = citizen.node_level_min;
                if (!chosen_citizen || lvl < lowest_citizen_level ||
                    (lvl == lowest_citizen_level && dist_sq < best_dist_sq)) {
                    lowest_citizen_level = lvl;
                    chosen_citizen = &citizen;
                    best_dist_sq = dist_sq;
                }
            }

            if (!chosen_citizen || lowest_citizen_level < 1) continue;

            const int max_wildlife_level = lowest_citizen_level - 1;
            PopulationFilter gate;
            gate.name = "SettlementWildlifeOverlap_MaxL" + std::to_string(max_wildlife_level) + "@" + region;
            gate.nodes = chosen_citizen->nodes;
            gate.node_level_min = 0;
            gate.node_level_max = max_wildlife_level;
            gate.unknown_level = 0;

            const uint64_t filter_id = kFilterIdPrefix | fnv1a_48(gate.name);
            if (layout_gates.add_row_gate(candidate.id, filter_id, gate)) {
                ++region_gated;
                ++out.gated_rows;
            }
        }

        if (region_gated > 0) {
            out.by_region[region] = region_gated;
            ++out.regions_affected;
        }
    }

    return out;
}

}  // namespace aoc::world
