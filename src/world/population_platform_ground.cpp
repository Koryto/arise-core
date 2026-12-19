// design/population-platform-ground.json: the population's slots on a typed
// node town's own landscape (world/population_platform_ground.h).
#include "world/population_platform_ground.h"
#include "world/monster_definition.h"
#include "world/standing_height.h"
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>

namespace aoc::world {

PopulationPlatformGround PopulationPlatformGround::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) {
        PopulationPlatformGround out;
        out.problem_ = "missing";
        return out;
    }
    try {
        return from_json(nlohmann::json::parse(input));
    } catch (const std::exception& error) {
        PopulationPlatformGround out;
        out.problem_ = std::string("not read: ") + error.what();
        return out;
    }
}

PopulationPlatformGround PopulationPlatformGround::from_json(const nlohmann::json& document) {
    PopulationPlatformGround out;
    if (!document.is_object() || document.value("schema_version", 0) != 1 || !document.contains("populations") ||
        !document.at("populations").is_object() || !document.at("populations").contains("world.json") ||
        !document.contains("rows") || !document.at("rows").is_array()) {
        out.problem_ = "not a schema 1 table of the population's slots";
        return out;
    }
    size_t refused = 0;
    std::string first;
    for (const auto& entry : document.at("rows")) {
        const auto number = [&](const char* key) {
            const auto it = entry.find(key);
            return it != entry.end() && it->is_number() && std::isfinite(it->get<double>());
        };
        if (!entry.is_object() || !entry.contains("slot") || !entry.at("slot").is_string() ||
            entry.at("slot").get<std::string>().empty() || !number("x") || !number("y") || !number("from") ||
            !number("z")) {
            if (!refused++) first = entry.dump().substr(0, 120);
            continue;
        }
        const auto match = entry.value("match", std::string("feet"));
        if (match != "feet" && match != "middle") {
            if (!refused++) first = entry.dump().substr(0, 120);
            continue;
        }
        PlatformGroundRow row{entry.at("x").get<double>(), entry.at("y").get<double>(),
                              entry.at("from").get<double>(), entry.at("z").get<double>(), match == "middle",
                              entry.value("keep", false)};
        if (const auto to = entry.find("to"); to != entry.end()) {
            if (!to->is_array() || to->size() != 2 || !(*to)[0].is_number() || !(*to)[1].is_number()) {
                if (!refused++) first = entry.dump().substr(0, 120);
                continue;
            }
            row.across = true;
            row.to_x_cm = (*to)[0].get<double>();
            row.to_y_cm = (*to)[1].get<double>();
        }
        if (!out.rows_.emplace(entry.at("slot").get<std::string>(), row).second && !refused++)
            first = "a second row of slot " + entry.at("slot").get<std::string>();
    }
    if (refused) out.problem_ = std::to_string(refused) + " rows refused, the first " + first;
    return out;
}

const PlatformGroundRow* PopulationPlatformGround::row(const std::string& slot) const {
    const auto it = rows_.find(slot);
    return it == rows_.end() ? nullptr : &it->second;
}

bool PopulationPlatformGround::apply(NpcPlacement& placement) const {
    const auto* row = this->row(placement.spawn_slot);
    if (!row) return false;
    const double standing = standing_height_of(placement.monster_definition);
    const double at = row->middle ? placement.z_cm : placement.z_cm - standing;
    if (std::abs(placement.x_cm - row->x_cm) > kSameSpotCm || std::abs(placement.y_cm - row->y_cm) > kSameSpotCm ||
        std::abs(at - row->from_cm) > kSameFeetCm)
        return false;
    if (!row->keep) placement.z_cm = row->z_cm + standing;
    if (row->across) {
        placement.x_cm = row->to_x_cm;
        placement.y_cm = row->to_y_cm;
    }
    placement.platform_ground = true;
    return true;
}

PopulationPlatformGround::Applied PopulationPlatformGround::apply(MonsterPopulation& population) const {
    Applied out;
    std::unordered_map<std::string, bool> seen;   // slot -> one of its placements was moved
    for (auto& placement : population.placements) {
        if (!row(placement.spawn_slot)) continue;
        const bool moved = apply(placement);
        seen[placement.spawn_slot] |= moved;
        moved ? ++out.placements : ++out.stale;
    }
    for (auto& [slot, alternatives] : population.alternatives) {
        if (!row(slot)) continue;
        for (auto& alternative : alternatives) {
            const bool moved = apply(alternative.placement);
            seen[slot] |= moved;
            moved ? ++out.alternatives : ++out.stale;
        }
    }
    for (const auto& [slot, moved] : seen) out.slots += moved;
    // A row whose slot stood nowhere: not drawn this run (its slot came up
    // empty, its region is off), or not in this world.json at all.
    for (const auto& [slot, row] : rows_) out.absent += !seen.count(slot);
    return out;
}

namespace {

// Kept where it stands, on no floor of the two files.
SpawnGround kept_at(double x, double y, double z) {
    SpawnGround out;
    out.x = x;
    out.y = y;
    out.z = z;
    out.known = false;
    out.why = SpawnGround::Why::NoFloor;
    out.platform = true;
    return out;
}

}  // namespace

SpawnGround platform_ground_spawn(const NpcPlacement& placement) {
    return kept_at(placement.x_cm, placement.y_cm, placement.z_cm);
}

SpawnGround set_down_spawn(const WorldGround& ground, double x, double y, double z, double standing_cm,
                           const GroundAgent& agent, double search_cm, bool node_platform, bool platform_kept) {
    if (platform_kept) return kept_at(x, y, z);
    return place_spawn(ground, x, y, z, standing_cm, agent, search_cm, node_platform);
}

SettlementNpcGroundApplied ground_settlement_layout_npcs(MonsterPopulation& population, const NodePlatforms& platforms,
                                                         const std::function<bool(int64_t)>& snaps_to_ground) {
    SettlementNpcGroundApplied out;
    const auto step_one = [&](NpcPlacement& placement, size_t& grounded, size_t& flagged) {
        if (placement.region.rfind("LAYOUT_", 0) != 0) return;
        if (!placement.monster_definition || town_wildlife(placement.monster_definition->class_path)) return;
        const auto plat_z = platforms.landscape(placement.x_cm, placement.y_cm);
        if (!plat_z) return;
        const double standing = standing_height_of(placement.monster_definition);
        double feet = placement.z_cm - standing;
        const double dz = feet - *plat_z;
        const bool snaps = !placement.spawn_record || !snaps_to_ground || snaps_to_ground(placement.spawn_record);
        const bool is_priest = placement.monster_definition->class_path.find("/Node_Priest_") != std::string::npos;
        if ((snaps && dz > kOnSettlementGroundCm && dz <= kSettlementSnapGroundMaxDzCm) ||
            (is_priest && !snaps && dz > kOnSettlementGroundCm && dz <= kSettlementPriestGroundMaxDzCm)) {
            ++grounded;
            placement.z_cm = *plat_z + standing;
            placement.platform_ground = true;
            feet = *plat_z;
        }
        if (std::abs(feet - *plat_z) <= kOnSettlementGroundCm) {
            placement.platform_ground = true;
            if (!placement.interact_info.exact_location_spawn) {
                placement.interact_info.exact_location_spawn = true;
                ++flagged;
            }
        }
    };
    for (auto& placement : population.placements)
        step_one(placement, out.grounded_placements, out.exact_flagged_placements);
    for (auto& [slot, alternatives] : population.alternatives)
        for (auto& alternative : alternatives)
            step_one(alternative.placement, out.grounded_alternatives, out.exact_flagged_alternatives);
    return out;
}

}  // namespace aoc::world
