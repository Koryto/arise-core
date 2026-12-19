#pragma once
// The node layouts' own population as the server takes it in (docs/monster-population.md, "Node layouts' own
// population"): the guards and townsfolk of each settlement level and the creature rings round each node that its
// layout's population sets place, config/monsters/populations/node-layouts.json, each gated row under a node-level gate
// of its own node in design/node-layout-gates.json (both written by design generator).
// GameServer::initialize_monster_population reads it with `NodeLayoutPopulation::load`, merges its rows into the
// world's and, once design/population-gates.json is read, its gates into those (`world_population_gates`).
#include "world/monster_catalog.h"
#include "world/monster_population.h"
#include "world/population_gates.h"

#include <cstddef>
#include <filesystem>

namespace aoc::world {

struct NodeLayoutPopulation {
    enum class Outcome {
        Off,       // AOC_NODE_LAYOUT_POPULATION_OFF=1: nothing read, the node towns stand as before the file
        NoFile,    // no node-layouts.json (the build did not unpack assets/populations/node-layouts.tar.xz)
        NoGates,   // design/node-layout-gates.json gates nothing (missing, unreadable, empty): not stood either,
                   // since every settlement level's guards and townsfolk would stand at once
        Stood,     // `population` and `gates` hold the file's rows and their gates
    };
    Outcome outcome = Outcome::Off;
    MonsterPopulation population;
    PopulationGates gates;

    /// `population`: config/monsters/populations/node-layouts.json; `gates`: design/node-layout-gates.json; `zois`:
    /// design/zois.json. `enabled` false (the off switch) reads nothing. Throws as MonsterPopulation::load does for a
    /// population file it cannot read.
    static NodeLayoutPopulation load(const std::filesystem::path& population, const std::filesystem::path& gates,
                                     const std::filesystem::path& zois, const MonsterCatalog& catalog, bool enabled);
};

/// What the server holds every population row against: design/population-gates.json (`gates`, with `zois`), with the
/// node layouts' gates (`NodeLayoutPopulation::gates`; empty when that population is not stood) joined to them
/// (`PopulationGates::merge`). `joined`, when given, gets how many of the layouts' gated rows came in.
PopulationGates world_population_gates(const std::filesystem::path& gates, const std::filesystem::path& zois,
                                       const PopulationGates& node_layout_gates, size_t* joined = nullptr);

}  // namespace aoc::world
