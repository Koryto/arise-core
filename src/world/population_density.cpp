#include "world/population_density.h"

#include "world/creature_ground.h"
#include "world/monster_definition.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <string_view>

namespace aoc::world {
namespace {

bool valid(double d) { return std::isfinite(d) && d > 0.0 && d <= 1.0; }

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool supplemental_region(std::string_view region) {
    return starts_with(region, "TRADE_") || starts_with(region, "VENDOR_") || starts_with(region, "STARTER_")
        || starts_with(region, "QUEST_") || starts_with(region, "HARBOUR_");
}

bool non_hostile_npc_class(const std::string& class_path) {
    if (!town_wildlife(class_path)) return true;
    return class_path.find("/PCRaces/ArtisanshipPOI/") != std::string::npos
        || class_path.find("/PCRaces/FIllerNPC/") != std::string::npos
        || class_path.find("/PCRaces/FillerNPC/") != std::string::npos
        || class_path.find("/PCRaces/Quest_NPC_Master") != std::string::npos
        || class_path.find("/DesignAssets/Quests/") != std::string::npos;
}

/// The value of the longest key of `by_prefix` the region starts with; nullptr when none does.
template <typename T>
const T* longest_prefix(const std::map<std::string, T>& by_prefix, const std::string& region) {
    const T* best = nullptr;
    size_t length = 0;
    for (const auto& [prefix, value] : by_prefix)
        if (prefix != "default" && starts_with(region, prefix) && (!best || prefix.size() > length)) {
            best = &value;
            length = prefix.size();
        }
    return best;
}

}  // namespace

PopulationDensity PopulationDensity::load(const std::filesystem::path& path) {
    PopulationDensity out;
    std::ifstream input(path);
    if (!input) {
        out.problem = "missing";
        return out;
    }
    try {
        const auto document = nlohmann::json::parse(input);
        const double fallback = document.value("default", 1.0);
        if (!valid(fallback)) throw std::runtime_error("default must be in (0, 1]");
        out.fallback = fallback;
        const auto regions = document.value("regions", nlohmann::json::object());
        for (const auto& [region, value] : regions.items()) {
            if (!value.is_number() || !valid(value.get<double>()))
                throw std::runtime_error("region " + region + ": density must be in (0, 1]");
            out.regions[region] = value.get<double>();
        }
        const auto prefixes = document.value("prefixes", nlohmann::json::object());
        for (const auto& [prefix, value] : prefixes.items()) {
            if (prefix.empty() || !value.is_number() || !valid(value.get<double>()))
                throw std::runtime_error("prefix " + prefix + ": density must be in (0, 1]");
            out.prefixes[prefix] = value.get<double>();
        }
        out.thin_areas = document.value("thin_areas", false);
        const auto node_levels = document.value("node_levels", nlohmann::json::object());
        for (const auto& [prefix, values] : node_levels.items()) {
            if (prefix.empty() || !values.is_array() || values.size() != 7)
                throw std::runtime_error("node_levels " + prefix + ": seven densities, Wilderness..Metropolis");
            std::array<double, 7> curve{};
            for (size_t level = 0; level < 7; ++level) {
                if (!values[level].is_number() || !valid(values[level].get<double>()))
                    throw std::runtime_error("node_levels " + prefix + ": density must be in (0, 1]");
                curve[level] = values[level].get<double>();
            }
            out.level_curves[prefix] = curve;
        }
        const auto from = document.value("elites_from_node_level", nlohmann::json::object());
        for (const auto& [rank, level] : from.items()) {
            if (!level.is_number_integer() || level.get<int>() < 0 || level.get<int>() > 6)
                throw std::runtime_error("elites_from_node_level " + rank + ": a node level 0..6");
            out.elites_from_node_level[std::stoi(rank)] = level.get<int>();
        }
        const auto dungeons = document.value("dungeons", nlohmann::json::object());
        for (const auto& marker : dungeons.value("markers", nlohmann::json::array()))
            out.dungeon_markers.push_back(marker.get<std::string>());
        for (const auto& region : dungeons.value("regions", nlohmann::json::array()))
            out.dungeon_regions.insert(region.get<std::string>());
        const auto elites = document.value("elites_stand", nlohmann::json::object());
        for (const auto& [prefix, rank] : elites.items()) {
            if (prefix.empty() || !rank.is_number_integer()) throw std::runtime_error("elites_stand " + prefix + ": a rank");
            out.elites_stand[prefix] = rank.get<int>();
        }
    } catch (const std::exception& error) {
        PopulationDensity none;
        none.problem = std::string("not read: ") + error.what();
        return none;
    }
    return out;
}

double PopulationDensity::of(const std::string& region) const {
    if (const auto it = regions.find(region); it != regions.end()) return it->second;
    const std::string* best = nullptr;
    double value = fallback;
    for (const auto& [prefix, d] : prefixes)
        if (region.compare(0, prefix.size(), prefix) == 0 && (!best || prefix.size() > best->size())) {
            best = &prefix;
            value = d;
        }
    return value;
}

bool PopulationDensity::dungeon(const std::string& region) const {
    if (dungeon_regions.count(region)) return true;
    return std::any_of(dungeon_markers.begin(), dungeon_markers.end(),
                       [&](const std::string& marker) { return region.find(marker) != std::string::npos; });
}

bool PopulationDensity::elite_locked(const NpcPlacement& placement, std::optional<uint8_t> node_level) const {
    if (!node_level || placement.elite_rank <= 0 || dungeon(placement.region) || always_stands_anyway(placement)) return false;
    // The entry for its rank, else the highest rank under it that has one.
    const auto it = elites_from_node_level.upper_bound(placement.elite_rank);
    if (it == elites_from_node_level.begin()) return false;
    return *node_level < std::prev(it)->second;
}

const std::array<double, 7>* PopulationDensity::curve_of(const std::string& region) const {
    if (regions.count(region) || dungeon(region)) return nullptr;
    // A flat prefix longer than every curve's that matches stands flat: "RVR_Ursine_": 0.3 means 0.3, not the curve.
    size_t flat = 0, curved = 0;
    for (const auto& [prefix, d] : prefixes)
        if (starts_with(region, prefix)) flat = std::max(flat, prefix.size());
    const std::array<double, 7>* curve = nullptr;
    for (const auto& [prefix, values] : level_curves)
        if (prefix != "default" && starts_with(region, prefix) && prefix.size() > curved) {
            curve = &values;
            curved = prefix.size();
        }
    if (flat > curved) return nullptr;
    if (curve) return curve;
    const auto it = level_curves.find("default");
    return it == level_curves.end() ? nullptr : &it->second;
}

double PopulationDensity::ceiling(const std::string& region) const {
    const auto* curve = curve_of(region);
    return curve ? std::max(of(region), *std::max_element(curve->begin(), curve->end())) : of(region);
}

bool PopulationDensity::always_stands_anyway(const NpcPlacement& placement) const {
    if (placement.boss || placement.rare_spawn) return true;
    // A rare spawn by its class's name too: the spawn records tag only 222 placements, and the named ones whose class is a
    // *_RareSpawn but no record tags them (34 of 89 point rows: Kesatal of the Old Ways in Multrok's Fall, Warchief Zaags, Corvus)
    // fell to the density's hash (#1201).
    if (placement.monster_definition && placement.monster_definition->class_path.find("_RareSpawn") != std::string::npos) return true;
    if (!thin_areas && area_creature(placement)) return true;
    if (supplemental_region(placement.region)) return true;
    return placement.monster_definition && non_hostile_npc_class(placement.monster_definition->class_path);
}

bool PopulationDensity::always_stands(const NpcPlacement& placement) const {
    if (always_stands_anyway(placement)) return true;
    const auto* rank = longest_prefix(elites_stand, placement.region);
    return rank && placement.elite_rank >= *rank;
}

bool PopulationDensity::stands(const NpcPlacement& placement, std::optional<uint8_t> node_level) const {
    if (elite_locked(placement, node_level)) return false;
    if (always_stands(placement)) return true;
    const auto* curve = curve_of(placement.region);
    const double d = curve && node_level && *node_level < 7 ? (*curve)[*node_level] : of(placement.region);
    return density_keeps(placement.spawn_slot, d);
}

bool area_creature(const NpcPlacement& placement) {
    constexpr std::string_view kPopulation = "population:";
    if (placement.id.compare(0, kPopulation.size(), kPopulation) != 0) return false;
    return std::count(placement.id.begin(), placement.id.end(), ':') >= 3;
}

bool density_keeps(const std::string& slot, double density) {
    if (density >= 1.0) return true;
    uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char c : slot) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    // FNV-1a's high bits barely move between keys that differ in their last character ("slot1", "slot2"): mixed
    // through SplitMix64's finalizer first, then the top 53 bits as a fraction in [0, 1).
    hash ^= hash >> 30;
    hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27;
    hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    return static_cast<double>(hash >> 11) / 9007199254740992.0 < density;
}

PopulationThinning thin_population(MonsterPopulation& population, const PopulationDensity& density) {
    PopulationThinning out;
    std::vector<NpcPlacement> kept;
    kept.reserve(population.placements.size());
    for (auto& placement : population.placements) {
        const double d = density.ceiling(placement.region);
        const bool stands = d >= 1.0 || density.always_stands(placement) || density_keeps(placement.spawn_slot, d);
        if (d < 1.0) {
            auto& counts = out.by_region[placement.region];
            (stands ? counts.first : counts.second) += 1;
        }
        if (stands) {
            kept.push_back(std::move(placement));
            ++out.kept;
            continue;
        }
        ++out.removed;
        population.alternatives.erase(placement.spawn_slot);
        if (const auto it = population.region_counts.find(placement.region);
            it != population.region_counts.end() && it->second && --it->second == 0)
            population.region_counts.erase(it);
    }
    population.placements = std::move(kept);
    return out;
}

}  // namespace aoc::world
