#pragma once
// Claimed-only wilderness mob clearance around buildable freehold estates
// (#1908 + #1924).
//
// Unclaimed buildable freehold plots (e.g. `Halcyon_S_48`, which overlaps 50
// goblin spawns north of Ursine Caves) keep their wilderness mobs alive until
// a player actually claims the estate. Once claimed (at startup from Postgres
// or dynamically via `FreeholdService::buy` / `grant` / `reconcile`), only the
// wilderness slots overlapping that claimed estate's fence footprint (within
// `margin_cm` horizontally and `kFreeholdMobExclusionVerticalCm` vertically)
// are held out of the world through `GameServer`'s population gate system.
// When a freehold is released/removed, those exact slots re-open immediately.
#include "features/freeholds/data/freehold_estate_catalog.h"
#include "world/monster_population.h"

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aoc::freeholds {

class FreeholdMobClearance {
public:
    struct IndexSummary {
        size_t indexed_slots = 0;
        size_t estates_with_overlaps = 0;
    };

    /// Stable slot identifier for a placement (`spawn_slot` when present, else `id`).
    static std::string slot_key_of(const aoc::world::NpcPlacement& placement);

    /// Indexes which non-boss, non-rare wilderness `world.json` slots overlap any
    /// buildable freehold estate's fence footprint (`FreeholdLayout::house_stands`)
    /// within `margin_cm` horizontally and `kFreeholdMobExclusionVerticalCm` vertically.
    /// Does NOT delete any placement from `wilderness`. A non-positive or non-finite
    /// `margin_cm` clears the index (disables freehold clearance).
    IndexSummary index_wilderness(const aoc::world::MonsterPopulation& wilderness,
                                  const FreeholdEstateCatalog& estates, double margin_cm);

    /// Updates claim state for a single estate and returns the slot keys whose held
    /// state actually changed (`false -> true` or `true -> false`).
    std::vector<std::string> set_claimed(int64_t estate_id, bool claimed);

    /// Replaces the entire claimed-estate set (used at startup and full reconcile)
    /// and returns every slot key whose held state changed.
    std::vector<std::string> sync_claimed(const std::set<int64_t>& claimed_estates);

    /// True when `placement` belongs to an indexed wilderness slot currently covered
    /// by at least one claimed freehold estate. Bosses and rare spawns are never held.
    bool held(const aoc::world::NpcPlacement& placement) const;

    /// True when `slot_key` is currently held by at least one claimed freehold estate.
    bool held_slot(std::string_view slot_key) const;

    size_t indexed_slot_count() const { return slot_estates_.size(); }
    size_t held_count() const { return held_slots_.size(); }
    size_t claimed_estate_count() const { return claimed_estates_.size(); }

private:
    bool slot_has_claimed_estate(const std::string& slot_key) const;

    std::unordered_map<int64_t, std::vector<std::string>> estate_slots_;
    std::unordered_map<std::string, std::vector<int64_t>> slot_estates_;
    std::unordered_set<int64_t> claimed_estates_;
    std::unordered_set<std::string> held_slots_;
};

}  // namespace aoc::freeholds
