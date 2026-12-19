#include "world/sephillion_gate_policy.h"

namespace aoc::world {
namespace {

PopulationFilter make_new_aela_0_to_2_fallback() {
    PopulationFilter f;
    f.name = "NewAela_is_Levels_0_to_2";
    f.nodes = {SephillionGatePolicy::kNewAelaNodeId};
    f.node_level_min = 0;
    f.node_level_max = 2;
    return f;
}

PopulationFilter make_new_aela_3_to_6_fallback() {
    PopulationFilter f;
    f.name = "NewAela_is_Levels_3_to_6";
    f.nodes = {SephillionGatePolicy::kNewAelaNodeId};
    f.node_level_min = 3;
    f.node_level_max = 6;
    return f;
}

}  // namespace

bool SephillionGatePolicy::is_sephillion_district_region(std::string_view region) noexcept {
    return region.rfind("RVR_SPH_", 0) == 0;
}

bool SephillionGatePolicy::is_ashen_haunt(const NpcPlacement& placement) noexcept {
    if (placement.monster_definition &&
        placement.monster_definition->class_path.find("AshenHaunt_") != std::string::npos) {
        return true;
    }
    return placement.archetype.find("AshenHaunt_") != std::string::npos;
}

size_t SephillionGatePolicy::normalize_tier_filters(PopulationGates& gates) {
    size_t changed = 0;
    if (gates.set_filter_node_level_range(kNewAelaLevels3To6FilterId, 3, 6)) ++changed;
    if (gates.set_filter_node_level_range(kNewAelaLevels4To6FilterId, 4, 6)) ++changed;
    if (gates.set_filter_node_level_range(kNewAelaLevels5To6FilterId, 5, 6)) ++changed;
    return changed;
}

bool SephillionGatePolicy::gate_ungated_ashen_haunt(const NpcPlacement& placement, PopulationGates& gates) {
    if (placement.id.empty()) return false;
    if (!is_sephillion_district_region(placement.region)) return false;
    if (!is_ashen_haunt(placement)) return false;
    if (gates.gates(placement.id)) return false;

    const PopulationFilter* existing = gates.find_filter(kNewAelaLevels3To6FilterId);
    const PopulationFilter filter = existing ? *existing : make_new_aela_3_to_6_fallback();
    return gates.add_row_gate(placement.id, kNewAelaLevels3To6FilterId, filter);
}

size_t SephillionGatePolicy::gate_slot_alternatives(const std::vector<MonsterPopulation::Alternative>& alternatives,
                                                    PopulationGates& gates, size_t* gated_siblings) {
    size_t gated_haunts = 0;
    bool has_gated_sephillion_haunt = false;
    for (const auto& alt : alternatives) {
        if (gate_ungated_ashen_haunt(alt.placement, gates)) ++gated_haunts;
        if (!alt.placement.id.empty() && is_sephillion_district_region(alt.placement.region) &&
            is_ashen_haunt(alt.placement) && gates.gates(alt.placement.id)) {
            has_gated_sephillion_haunt = true;
        }
    }
    if (!has_gated_sephillion_haunt) return gated_haunts;

    const PopulationFilter* existing = gates.find_filter(kNewAelaLevels0To2FilterId);
    const PopulationFilter low_tier = existing ? *existing : make_new_aela_0_to_2_fallback();
    for (const auto& alt : alternatives) {
        const auto& p = alt.placement;
        if (p.id.empty() || !is_sephillion_district_region(p.region) || is_ashen_haunt(p)) continue;
        if (gates.gates(p.id)) continue;
        if (gates.add_row_gate(p.id, kNewAelaLevels0To2FilterId, low_tier) && gated_siblings) {
            ++(*gated_siblings);
        }
    }
    return gated_haunts;
}

SephillionGatePolicy::Result SephillionGatePolicy::apply(const MonsterPopulation& population, PopulationGates& gates) {
    Result out;
    out.normalized_filters = normalize_tier_filters(gates);
    for (const auto& placement : population.placements) {
        if (gate_ungated_ashen_haunt(placement, gates)) ++out.gated_ashen_haunts;
    }
    for (const auto& [slot, alternatives] : population.alternatives) {
        (void)slot;
        out.gated_ashen_haunts += gate_slot_alternatives(alternatives, gates, &out.gated_mixed_siblings);
    }
    return out;
}

}  // namespace aoc::world
