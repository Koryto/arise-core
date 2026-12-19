#pragma once
// Curated Sephillion (New Aela) node-level population gate policy (#1938).
//
// In retail CacheDB.dbc (CL439850), three of New Aela's Sephillion tier filters
// carry overlapping lower-level ranges (docs/population-gates.md):
//   - `NewAela_is_Levels_3_to_6` (0x5429e6730b71001d): authored as [1..3] instead of [3..6]
//   - `NewAela_is_Levels_4_to_6` (0x5429e6dc668c0000): authored as [0..2] instead of [4..6]
//   - `NewAela_is_Levels_5_to_6` (0x5429e6dd85080011): authored as [0..2] instead of [5..6]
// In addition, three `Pop_Ashen_Haunt_Mix_3star` slots in
// `RVR_SPH_Platinum_District_Base_Pop` (`:80`-`:88`) carry no `FilteringOverrideId`
// even though they stand directly beside `NewAela_is_Levels_0_to_2` Cultists and
// all 156 other `Pop_Ashen_Haunt_Mix_3star` rows in Sephillion are gated under
// `NewAela_is_Levels_3_to_6`.
//
// As a result, when New Aela is at Level 1-2, all four Sephillion tiers
// (`0_to_2`, `3_to_6`, `4_to_6`, `5_to_6`) plus the ungated Platinum Ashen Haunts
// spawn simultaneously on top of each other across all five Sephillion districts.
//
// `SephillionGatePolicy` normalizes those three New Aela tier filters to the
// non-overlapping node-level ranges their names declare ([3..6], [4..6], [5..6])
// and binds ungated Sephillion `AshenHaunt_*` rows to `NewAela_is_Levels_3_to_6`.
// All three filters are used exclusively by Sephillion (`RVR_SPH_*` and
// `RVR_Wilderness_Sephillion_South_01`).

#include "world/monster_population.h"
#include "world/population_gates.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace aoc::world {

/// Normalizes overlapping New Aela Sephillion tier filters and gates ungated Sephillion Ashen Haunts
/// together with any ungated sibling rows sharing a mixed Ashen Haunt respawn slot (#1938, #2054).
class SephillionGatePolicy final {
public:
    /// New Aela city node GUID (`design/population-gates.json`).
    static constexpr int64_t kNewAelaNodeId = 0x000062d0427a567bLL;

    /// Retail CacheDB `FFilteringOverrideRecord` GUIDs for New Aela's Sephillion tiers.
    static constexpr uint64_t kNewAelaLevels0To2FilterId = 0x5429e6db1fcb0000ULL;
    static constexpr uint64_t kNewAelaLevels3To6FilterId = 0x5429e6730b71001dULL;
    static constexpr uint64_t kNewAelaLevels4To6FilterId = 0x5429e6dc668c0000ULL;
    static constexpr uint64_t kNewAelaLevels5To6FilterId = 0x5429e6dd85080011ULL;

    struct Result {
        size_t normalized_filters = 0;
        size_t gated_ashen_haunts = 0;
        size_t gated_mixed_siblings = 0;
    };

    /// Returns true if `region` is one of Sephillion's district population regions (`RVR_SPH_*`).
    static bool is_sephillion_district_region(std::string_view region) noexcept;

    /// Returns true if `placement` is an Ashen Haunt creature (`AshenHaunt_*`).
    static bool is_ashen_haunt(const NpcPlacement& placement) noexcept;

    /// Normalizes the three overlapping `NewAela_is_Levels_*` filters in `gates`
    /// to [3..6], [4..6], and [5..6]. Returns how many filters changed.
    static size_t normalize_tier_filters(PopulationGates& gates);

    /// If `placement` is an ungated Ashen Haunt in a Sephillion district region,
    /// binds it to `NewAela_is_Levels_3_to_6` ([3..6]). Returns true if newly gated.
    static bool gate_ungated_ashen_haunt(const NpcPlacement& placement, PopulationGates& gates);

    /// Gates any ungated Sephillion Ashen Haunt alternatives in a spawn slot to [3..6] and,
    /// when the slot contains a gated Sephillion Ashen Haunt, binds any ungated non-Ashen-Haunt
    /// sibling alternatives in that slot to `NewAela_is_Levels_0_to_2` ([0..2]) so `judge_slot`
    /// redraws cleanly instead of holding the slot empty on respawn (#2054).
    /// Returns how many Ashen Haunt alternatives were newly gated; increments `*gated_siblings`
    /// (when non-null) by how many sibling alternatives were newly gated.
    static size_t gate_slot_alternatives(const std::vector<MonsterPopulation::Alternative>& alternatives,
                                         PopulationGates& gates, size_t* gated_siblings = nullptr);

    /// Applies tier-filter normalization, ungated Ashen Haunt gating, and mixed-slot sibling gating
    /// over all placements and respawn alternatives in `population`.
    static Result apply(const MonsterPopulation& population, PopulationGates& gates);
};

}  // namespace aoc::world
