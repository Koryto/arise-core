#include "world/node_layout_population.h"

#include <utility>

namespace aoc::world {

NodeLayoutPopulation NodeLayoutPopulation::load(const std::filesystem::path& population,
                                                const std::filesystem::path& gates, const std::filesystem::path& zois,
                                                const MonsterCatalog& catalog, bool enabled) {
    NodeLayoutPopulation out;
    if (!enabled) return out;
    if (!std::filesystem::exists(population)) {
        out.outcome = Outcome::NoFile;
        return out;
    }
    auto read = PopulationGates::load(gates, zois);
    if (!read.gated()) {
        out.outcome = Outcome::NoGates;
        return out;
    }
    out.population = MonsterPopulation::load(population, catalog);
    out.gates = std::move(read);
    out.outcome = Outcome::Stood;
    return out;
}

PopulationGates world_population_gates(const std::filesystem::path& gates, const std::filesystem::path& zois,
                                       const PopulationGates& node_layout_gates, size_t* joined) {
    auto out = PopulationGates::load(gates, zois);
    const size_t in = node_layout_gates.gated() ? out.merge(node_layout_gates) : 0;
    if (joined) *joined = in;
    return out;
}

}  // namespace aoc::world
