// The rule and the census behind it are in npc_roster_rules.h.
#include "net/npc/npc_roster_rules.h"

namespace aoc::net {

bool population_replaces_roster(const NpcRosterContext& context) {
    return context.population_up && !context.population_named && !context.roster_named;
}

std::string roster_default_archetype(const std::vector<world::NpcPlacement>& placements) {
    for (const auto& placement : placements)
        if (placement.role == world::NpcRole::Ambient) return placement.archetype;
    return {};
}

}  // namespace aoc::net
