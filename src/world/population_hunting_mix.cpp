// Holds the bodies of population_hunting_mix.h.
// The header's own file comment explains the thing.
#include "world/population_hunting_mix.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace aoc::world {

namespace {

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const auto mid = values.size() / 2;
    return values.size() % 2 ? values[mid] : (values[mid - 1] + values[mid]) / 2.0;
}

}  // namespace

PopulationHuntingMix PopulationHuntingMix::learn(const MonsterPopulation& population) {
    struct Seen {
        const NpcPlacement* hunting = nullptr;
        const NpcPlacement* ordinary = nullptr;
        std::vector<double> shares;
    };
    std::map<std::pair<std::string, std::string>, Seen> pairs;   // (huntable class, ordinary class)
    for (const auto& [slot, choices] : population.alternatives) {
        if (choices.size() != 2) continue;
        const auto& a = choices[0];
        const auto& b = choices[1];
        if (!a.placement.monster_definition || !b.placement.monster_definition) continue;
        if (huntable(a.placement) == huntable(b.placement)) continue;
        const auto& h = huntable(a.placement) ? a : b;
        const auto& n = huntable(a.placement) ? b : a;
        auto& seen = pairs[{h.placement.monster_definition->class_path, n.placement.monster_definition->class_path}];
        if (!seen.hunting) {
            seen.hunting = &h.placement;
            seen.ordinary = &n.placement;
        }
        seen.shares.push_back(h.chance / (h.chance + n.chance));
    }
    // A class in more than one pair takes the one retail's data shows most often; the map's order settles a tie.
    PopulationHuntingMix mix;
    mix.pairs_ = pairs.size();
    std::map<std::string, size_t> best;   // class -> slots of the pair it holds now
    for (const auto& [classes, seen] : pairs) {
        const double share = median(seen.shares);
        const auto keep = [&](const std::string& self, const NpcPlacement& other, bool self_huntable) {
            if (best.count(self) && best[self] >= seen.shares.size()) return;
            best[self] = seen.shares.size();
            mix.partners_[self] = Partner{other, share, self_huntable};
        };
        keep(classes.first, *seen.ordinary, true);
        keep(classes.second, *seen.hunting, false);
    }
    return mix;
}

PopulationHuntingMix::Result PopulationHuntingMix::apply(MonsterPopulation& population, std::mt19937& random,
                                                         double hunt_share,
                                                         const std::function<void(NpcPlacement&)>& dress) const {
    Result result;
    result.pairs = pairs_;
    std::uniform_real_distribution<double> roll(0.0, 1.0);
    for (auto& placement : population.placements) {
        if (!placement.monster_definition || population.alternatives.count(placement.spawn_slot)) continue;
        const auto found = partners_.find(placement.monster_definition->class_path);
        if (found == partners_.end()) continue;
        const auto& partner = found->second;
        // The point and everything its record gives it stay the point's; the class, its asset and its name are
        // the partner's, as retail's own two-way slots pair them.
        auto other = placement;
        // No colon: a point row's id has two and an area creature's three (world/population_density.h area_creature).
        other.id = placement.id + "#hunting-mix";
        other.monster_definition = partner.other.monster_definition;
        other.archetype = partner.other.archetype;
        other.body_radius_cm = partner.other.body_radius_cm;
        other.display_name = partner.other.display_name;
        other.definition_guid = partner.other.definition_guid;
        other.elite_rank = other.monster_definition->elite_rank_at(other.level);
        // Each class stands its own capsule on the one floor (MonsterPopulation::from_json's areas).
        other.z_cm = placement.z_cm - placement.monster_definition->standing_height_cm +
                     other.monster_definition->standing_height_cm;
        if (dress) dress(other);
        if (const auto hours = population.active_hours.find(placement.id); hours != population.active_hours.end())
            population.active_hours.emplace(other.id, hours->second);
        result.twins.emplace_back(other.id, placement.id);
        const double hunting_percent = partner.huntable_share * 100.0;
        const double self_percent = partner.self_huntable ? hunting_percent : 100.0 - hunting_percent;
        auto& kept = population.alternatives[placement.spawn_slot];
        kept.push_back({placement, self_percent});
        kept.push_back({other, 100.0 - self_percent});
        ++result.slots_mixed;
        // The load's draw as MonsterPopulation::from_json makes it for a retail slot: the chances under hunt_share,
        // and the roll kept, so the slot keeps its kind across respawns when respawn.redraw_kind is off.
        const auto chances = hunt_share_chances({self_percent, 100.0 - self_percent},
                                                {partner.self_huntable, !partner.self_huntable}, hunt_share);
        const double rolled = roll(random) * 100.0;
        population.rolls[placement.spawn_slot] = rolled;
        const bool other_stands = draw_alternative(chances, rolled) == 1;
        if (other_stands) placement = std::move(other);
        if (other_stands != partner.self_huntable) ++result.now_huntable;
    }
    return result;
}

}  // namespace aoc::world
