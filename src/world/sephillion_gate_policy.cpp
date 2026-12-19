#include "world/sephillion_gate_policy.h"

namespace aoc::world {
namespace {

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

SephillionGatePolicy::Result SephillionGatePolicy::apply(const MonsterPopulation& population, PopulationGates& gates) {
    Result out;
    out.normalized_filters = normalize_tier_filters(gates);
    for (const auto& placement : population.placements) {
        if (gate_ungated_ashen_haunt(placement, gates)) ++out.gated_ashen_haunts;
    }
    for (const auto& [slot, alternatives] : population.alternatives) {
        (void)slot;
        for (const auto& alt : alternatives) {
            if (gate_ungated_ashen_haunt(alt.placement, gates)) ++out.gated_ashen_haunts;
        }
    }
    return out;
}

}  // namespace aoc::world
