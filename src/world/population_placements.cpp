// Reads design/population-placements.json; the header says what it holds.
#include "world/population_placements.h"

#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>

namespace aoc::world {

namespace {

// A guid as the file writes it: decimal digits, at most 20 of them, within 64
// bits and not zero (zero is the placement that has no record). Nothing else.
std::optional<uint64_t> decimal_guid(const std::string& text) {
    if (text.empty() || text.size() > 20 || text.find_first_not_of("0123456789") != std::string::npos)
        return std::nullopt;
    try {
        const uint64_t guid = std::stoull(text);
        if (guid != 0) return guid;
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

}  // namespace

PopulationPlacements PopulationPlacements::load(const std::filesystem::path& path) {
    PopulationPlacements out;
    try {
        std::ifstream input(path);
        if (!input) {
            out.problem_ = "missing";
            return out;
        }
        nlohmann::json document;
        input >> document;
        if (!document.is_object() || document.value("schema_version", 0) != 1 ||
            !document.contains("placements") || !document.at("placements").is_object()) {
            out.problem_ = "not a schema 1 placements file";
            return out;
        }
        size_t refused = 0;
        std::string first;
        for (const auto& [id, entry] : document.at("placements").items()) {
            PlacementRecord record;
            bool ok = entry.is_object() && entry.contains("rule") && entry.at("rule").is_string();
            if (ok) {
                const auto rule = entry.at("rule").get<std::string>();
                if (rule == "composed") record.rule = PlacementRecord::Rule::Composed;
                else if (rule == "random_flag") record.rule = PlacementRecord::Rule::RandomFlag;
                else if (rule == "area") record.rule = PlacementRecord::Rule::Area;
                else if (rule == "unmatched") record.rule = PlacementRecord::Rule::Unmatched;
                else ok = false;
            }
            if (ok && entry.contains("yaw_deg")) {
                const auto& yaw = entry.at("yaw_deg");
                ok = yaw.is_number() && std::isfinite(yaw.get<double>()) && yaw.get<double>() >= 0 &&
                     yaw.get<double>() < 360;
                if (ok) record.yaw_deg = yaw.get<double>();
            }
            // A composed placement is written with its yaw; the default, a
            // composed one facing 0, is not written at all.
            if (ok && record.rule == PlacementRecord::Rule::Composed && !record.yaw_deg) ok = false;
            if (ok && (entry.contains("set_level_min") || entry.contains("set_level_max"))) {
                const auto& low = entry.value("set_level_min", nlohmann::json());
                const auto& high = entry.value("set_level_max", nlohmann::json());
                ok = low.is_number_integer() && high.is_number_integer() && low.get<int>() >= 1 &&
                     low.get<int>() <= high.get<int>() && high.get<int>() <= 60;
                if (ok) record.set_level = std::make_pair(low.get<int32_t>(), high.get<int32_t>());
            }
            if (!ok) {
                if (refused++ == 0) first = id;
                continue;
            }
            out.records_.emplace(id, record);
        }
        if (refused) out.problem_ = std::to_string(refused) + " entries left out, the first " + first;
        // The spawns' own aggro radii, by instance guid and by asset guid in
        // decimal (design generator "The spawn's own aggro
        // radius"). Optional: a file written before them has none, and every
        // creature notices at its class's radius. A guid that is not a
        // number, or a radius that is not a finite 0..kMaxAggroRadiusCm, is
        // left out and counted.
        if (document.contains("aggro_radius_overrides")) {
            const auto& block = document.at("aggro_radius_overrides");
            size_t dropped = 0;
            std::string first_dropped;
            const auto read = [&](const char* name, std::unordered_map<uint64_t, double>& into) {
                if (!block.is_object() || !block.contains(name)) return;
                const auto& entries = block.at(name);
                if (!entries.is_object()) {
                    if (dropped++ == 0) first_dropped = name;
                    return;
                }
                for (const auto& [key, value] : entries.items()) {
                    const auto guid = decimal_guid(key);
                    bool ok = guid && value.is_number();
                    const double cm = ok ? value.get<double>() : 0.0;
                    ok = ok && std::isfinite(cm) && cm >= 0 && cm <= kMaxAggroRadiusCm;
                    if (!ok) {
                        if (dropped++ == 0) first_dropped = std::string(name) + " " + key;
                        continue;
                    }
                    into[*guid] = cm;
                }
            };
            if (!block.is_object()) {
                ++dropped;
                first_dropped = "aggro_radius_overrides";
            }
            read("instances", out.instance_aggro_);
            read("assets", out.asset_aggro_);
            if (dropped)
                out.problem_ += (out.problem_.empty() ? "" : "; ") + std::to_string(dropped) +
                                " aggro radius overrides left out, the first " + first_dropped;
        }
        // The population assets' own leash radii (t229 bOverrideLeashRadius/LeashRadius),
        // keyed by asset guid in decimal. Optional: a file written before them leaves
        // every creature at its class's LeashDistance.
        if (document.contains("leash_radius_overrides")) {
            const auto& block = document.at("leash_radius_overrides");
            size_t dropped = 0;
            std::string first_dropped;
            if (!block.is_object()) {
                ++dropped;
                first_dropped = "leash_radius_overrides";
            } else if (block.contains("assets")) {
                const auto& entries = block.at("assets");
                if (!entries.is_object()) {
                    ++dropped;
                    first_dropped = "assets";
                } else {
                    for (const auto& [key, value] : entries.items()) {
                        const auto guid = decimal_guid(key);
                        bool ok = guid && value.is_number();
                        const double cm = ok ? value.get<double>() : 0.0;
                        ok = ok && std::isfinite(cm) && cm >= 0 && cm <= kMaxLeashRadiusCm;
                        if (!ok) {
                            if (dropped++ == 0) first_dropped = "assets " + key;
                            continue;
                        }
                        out.asset_leash_[*guid] = cm;
                    }
                }
            }
            if (dropped)
                out.problem_ += (out.problem_.empty() ? "" : "; ") + std::to_string(dropped) +
                                " leash radius overrides left out, the first " + first_dropped;
        }
        // The spawn records that give a creature the rare-spawn tag, as
        // decimal guid strings: `assets` and `instances` are lists of them,
        // `instance_assets` a list of [instance, asset] pairs
        // (design generator, docs/monster-population.md "The
        // rare-spawn tag"). Optional: a file written before it tags nobody. A
        // guid that is not a number, or a pair that is not two of them, is
        // left out and counted.
        if (document.contains("rare_spawn_records")) {
            const auto& block = document.at("rare_spawn_records");
            size_t dropped = 0;
            std::string first_dropped;
            const auto drop = [&](const std::string& what) {
                if (dropped++ == 0) first_dropped = what;
            };
            const auto guid_of = [](const nlohmann::json& value) {
                std::optional<uint64_t> guid;
                if (value.is_string()) guid = decimal_guid(value.get<std::string>());
                return guid;
            };
            const auto list = [&](const char* name) -> const nlohmann::json* {
                if (!block.contains(name)) return nullptr;
                const auto& entries = block.at(name);
                if (entries.is_array()) return &entries;
                drop(name);
                return nullptr;
            };
            const auto read_guids = [&](const char* name, std::unordered_set<uint64_t>& into) {
                const auto* entries = list(name);
                if (!entries) return;
                for (const auto& value : *entries) {
                    if (const auto guid = guid_of(value)) into.insert(*guid);
                    else drop(std::string(name) + " " + value.dump());
                }
            };
            if (!block.is_object()) {
                drop("rare_spawn_records");
            } else {
                read_guids("assets", out.rare_assets_);
                read_guids("instances", out.rare_instances_);
                if (const auto* entries = list("instance_assets"))
                    for (const auto& value : *entries) {
                        const bool pair = value.is_array() && value.size() == 2;
                        const auto instance = pair ? guid_of(value[0]) : std::optional<uint64_t>();
                        const auto asset = pair ? guid_of(value[1]) : std::optional<uint64_t>();
                        if (instance && asset) out.rare_pairs_.emplace(*instance, *asset);
                        else drop("instance_assets " + value.dump());
                    }
            }
            if (dropped)
                out.problem_ += (out.problem_.empty() ? "" : "; ") + std::to_string(dropped) +
                                " rare-spawn records left out, the first " + first_dropped;
        }
    } catch (const std::exception& error) {
        PopulationPlacements empty;
        empty.problem_ = std::string("not read: ") + error.what();
        return empty;
    }
    return out;
}

const PlacementRecord* PopulationPlacements::find(const std::string& id) const {
    const auto found = records_.find(id);
    return found == records_.end() ? nullptr : &found->second;
}

std::optional<std::pair<double, bool>> PopulationPlacements::aggro_radius(uint64_t spawn_record,
                                                                          uint64_t definition_guid) const {
    // The asset's last, so it wins: retail writes it over the instance's
    // (protocol-ref after protocol-ref).
    if (definition_guid)
        if (const auto asset = asset_aggro_.find(definition_guid); asset != asset_aggro_.end())
            return std::make_pair(asset->second, true);
    if (spawn_record)
        if (const auto instance = instance_aggro_.find(spawn_record); instance != instance_aggro_.end())
            return std::make_pair(instance->second, false);
    return std::nullopt;
}

std::optional<double> PopulationPlacements::leash_radius(uint64_t definition_guid) const {
    if (definition_guid)
        if (const auto asset = asset_leash_.find(definition_guid); asset != asset_leash_.end())
            return asset->second;
    return std::nullopt;
}

bool PopulationPlacements::rare_spawn(uint64_t spawn_record, uint64_t definition_guid) const {
    // Any one of the records tags the creature (retail adds each one's tags,
    // protocol-ref); a pair is an asset set's tag for the assets
    // of that set under that instance, and for nothing else the instance lists.
    if (definition_guid && rare_assets_.count(definition_guid)) return true;
    if (spawn_record && rare_instances_.count(spawn_record)) return true;
    return spawn_record && definition_guid &&
           rare_pairs_.count(std::make_pair(spawn_record, definition_guid)) != 0;
}

double PopulationPlacements::seeded_yaw(const std::string& spawn_slot) {
    uint64_t hash = 0xCBF29CE484222325ULL;   // FNV-1a 64 offset basis
    for (const unsigned char c : spawn_slot) {
        hash ^= c;
        hash *= 0x100000001B3ULL;            // FNV-1a 64 prime
    }
    return static_cast<double>(hash % 36000ULL) / 100.0;
}

bool PopulationPlacements::apply(NpcPlacement& placement) const {
    // The spawn's own aggro radius first: by guid, so a placement `placements`
    // does not name -- a composed one facing 0, an area's creature, a file of
    // its own -- gets its spawn's too.
    if (const auto radius = aggro_radius(placement.spawn_record, placement.definition_guid)) {
        placement.aggro_radius_override_cm = radius->first;
        placement.aggro_radius_from_asset = radius->second;
    } else {
        placement.aggro_radius_override_cm.reset();
        placement.aggro_radius_from_asset = false;
    }
    placement.leash_radius_override_cm = leash_radius(placement.definition_guid);
    // Its rare-spawn tag the same way: by guid, so an alternative a respawn
    // can draw and a placement `placements` does not name get it too.
    placement.rare_spawn = rare_spawn(placement.spawn_record, placement.definition_guid);
    const auto* record = find(placement.id);
    if (!record) return false;
    switch (record->rule) {
    case PlacementRecord::Rule::Composed:
        placement.yaw_deg = *record->yaw_deg;
        break;
    case PlacementRecord::Rule::RandomFlag:
    case PlacementRecord::Rule::Area:
        placement.yaw_deg = seeded_yaw(placement.spawn_slot);
        break;
    case PlacementRecord::Rule::Unmatched:
        break;
    }
    // A population file that already stands the creature at its set's level
    // -- world.json, since the population import reads the set overrides
    // (docs/monster-population.md, "One placement, one answer") -- rolled its
    // level in that range once: the aggro curve reads that same level, not a
    // second roll of its own that would disagree with its health and damage.
    // Only a level the set's range does not hold (an older file's level 1 in
    // a set of 11..12) is given the range to roll for perception.
    if (record->set_level &&
        (placement.level < record->set_level->first || placement.level > record->set_level->second))
        placement.perception_level_range = record->set_level;
    return true;
}

PopulationPlacements::Applied PopulationPlacements::apply(MonsterPopulation& population) const {
    Applied applied;
    for (auto& placement : population.placements) {
        const auto* record = find(placement.id);
        const bool named = apply(placement);
        if (placement.aggro_radius_override_cm) {
            ++applied.aggro_overrides;
            if (*placement.aggro_radius_override_cm <= 0) ++applied.aggro_zero;
            if (placement.aggro_radius_from_asset) ++applied.aggro_from_asset;
        }
        if (placement.leash_radius_override_cm) ++applied.leash_overrides;
        if (placement.rare_spawn) ++applied.rare_spawns;
        if (!named) {
            ++applied.not_named;
            continue;
        }
        switch (record->rule) {
        case PlacementRecord::Rule::Composed: ++applied.composed; break;
        case PlacementRecord::Rule::RandomFlag:
        case PlacementRecord::Rule::Area: ++applied.seeded; break;
        case PlacementRecord::Rule::Unmatched: ++applied.unmatched; break;
        }
        if (record->set_level) ++applied.set_levels;
    }
    // What a respawn can draw at a slot stands where the drawn one stood and
    // faces the way its own record says.
    for (auto& [slot, choices] : population.alternatives)
        for (auto& choice : choices) apply(choice.placement);
    return applied;
}

size_t PopulationPlacements::mark_rare_spawns(MonsterPopulation& population) const {
    size_t marked = 0;
    for (auto& placement : population.placements) {
        placement.rare_spawn = rare_spawn(placement.spawn_record, placement.definition_guid);
        if (placement.rare_spawn) ++marked;
    }
    for (auto& entry : population.alternatives)
        for (auto& choice : entry.second)
            choice.placement.rare_spawn = rare_spawn(choice.placement.spawn_record, choice.placement.definition_guid);
    return marked;
}

size_t PopulationPlacements::apply_aggro_overrides(MonsterPopulation& population) const {
    const auto stamp = [&](NpcPlacement& placement) {
        const auto radius = aggro_radius(placement.spawn_record, placement.definition_guid);
        if (!radius) return false;
        placement.aggro_radius_override_cm = radius->first;
        placement.aggro_radius_from_asset = radius->second;
        return true;
    };
    size_t applied = 0;
    for (auto& placement : population.placements)
        if (stamp(placement)) ++applied;
    for (auto& entry : population.alternatives)
        for (auto& choice : entry.second) stamp(choice.placement);
    return applied;
}

size_t PopulationPlacements::apply_leash_overrides(MonsterPopulation& population) const {
    const auto stamp = [&](NpcPlacement& placement) {
        const auto radius = leash_radius(placement.definition_guid);
        if (!radius) return false;
        placement.leash_radius_override_cm = *radius;
        return true;
    };
    size_t applied = 0;
    for (auto& placement : population.placements)
        if (stamp(placement)) ++applied;
    for (auto& entry : population.alternatives)
        for (auto& choice : entry.second) stamp(choice.placement);
    return applied;
}

} // namespace aoc::world
