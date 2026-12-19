#pragma once
// Every spawn point of a species that has a huntable variant draws between the
// two (config/gathering-tuning.json `hunting_mix`, docs/monster-population.md
// "Hunting mix"). A deviation of this server's own, not retail's: retail's data
// leaves 1 039 wolf points with one candidate only -- 792 that can only be
// Wolf_C and 247 (Pop_Hunting_Wolf) that can only be Hunting_Wolf_C -- so a
// player saw the same animals at the same points for the life of the server.
//
// The share is retail's: learned from the slots whose two alternatives are
// one huntable class and one ordinary class (a Wolf_C 93.75 / Hunting_Wolf_C
// 6.25 area, a Raven_Timid_C 95.24 / Hunting_Raven_C 4.76 one), the median
// over every such slot of the pair. A point that today stands one of the two
// gets the other at that share, and the point draws again at every respawn
// the way a mixed one already does (draw_population_placement). A class no
// two-way slot pairs (Hunting_Horse_C, Hunting_Bullywog_C, ...) has no retail
// share to use and keeps its point as it is.
//
// "Huntable" is aoc::world::huntable (monster_population.h), the rule
// stamp_hunting_ids and hunt_share read too.
#include "world/monster_population.h"

#include <cstddef>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

class PopulationHuntingMix {
public:
    /// What `apply` did, for the load line.
    struct Result {
        size_t slots_mixed = 0;      // single-candidate points that now draw between two
        size_t now_huntable = 0;     // of those, the ones whose load draw stood the huntable one
        size_t pairs = 0;            // class pairs learned from retail's two-way slots
        /// Each new alternative's id and the id of the placement it was made from: what is keyed by a row's id
        /// elsewhere (its population gate) is the source's for the twin too.
        std::vector<std::pair<std::string, std::string>> twins;
    };

    /// The pairs `population`'s two-way slots make, each class mapped to its partner and the huntable share.
    static PopulationHuntingMix learn(const MonsterPopulation& population);

    /// Each placement alone at its point whose class has a learned partner: the point gets both, at the pair's
    /// share, and which one stands now is drawn with `random` as the load draws a retail slot -- under `hunt_share`
    /// (the live rate, hunt_share_chances), its roll kept in `population.rolls` for respawn_alternative. The new
    /// alternative is a copy of the placement with the partner's class, asset and name; `dress`, when given, is
    /// run on it once made, for what is read by its asset (PopulationPlacements::apply: aggro, leash, rare tag).
    Result apply(MonsterPopulation& population, std::mt19937& random, double hunt_share = 1.0,
                 const std::function<void(NpcPlacement&)>& dress = {}) const;

private:
    struct Partner {
        NpcPlacement other;          // a retail placement of the partner class: its definition, asset and name
        double huntable_share = 0;   // the huntable class's chance over the pair's, median of its slots
        bool self_huntable = false;  // whether the class this is keyed by is the huntable one
    };
    std::map<std::string, Partner> partners_;   // by class_path
    size_t pairs_ = 0;
};

}  // namespace aoc::world
