#include "abilities/volume_sweep.h"

#include "abilities/ability_hit_catalog.h"

#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

namespace {

struct SweepRules {
    std::unordered_set<std::string> sweeps_around_dancer;
    std::unordered_set<std::string> sweeps_around_caster;
    std::unordered_set<std::string> reaims_each_tick;
};

std::filesystem::path find_targeting_json() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path rel("design/ability-targeting.json");
    fs::path cur = fs::current_path(ec);
    for (int depth = 0; depth < 6 && !cur.empty(); ++depth) {
        const fs::path candidate = cur / rel;
        if (fs::exists(candidate, ec)) return candidate;
        const fs::path parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
#ifdef AOC_REPO_ROOT
    const fs::path rooted = fs::path(AOC_REPO_ROOT) / rel;
    if (fs::exists(rooted, ec)) return rooted;
#endif
    return {};
}

SweepRules parse_sweep_rules(const std::filesystem::path& path) {
    SweepRules loaded;
    if (path.empty()) return loaded;
    std::ifstream input(path);
    if (!input) return loaded;
    nlohmann::json document;
    try {
        input >> document;
    } catch (...) {
        return loaded;
    }
    for (const auto& entry : document.value("abilities", nlohmann::json::array())) {
        const auto name = entry.value("name", std::string{});
        if (name.empty()) continue;
        if (entry.value("sweeps_around_dancer", false)) {
            loaded.sweeps_around_dancer.insert(name);
            loaded.sweeps_around_caster.insert(name);
            loaded.reaims_each_tick.insert(name);
        }
        if (entry.value("sweeps_around_caster", false)) {
            loaded.sweeps_around_caster.insert(name);
        }
        if (entry.value("reaims_each_tick", false)) {
            loaded.reaims_each_tick.insert(name);
        }
    }
    return loaded;
}

std::mutex g_sweep_mutex;
std::optional<SweepRules> g_sweep_rules;

const SweepRules& sweep_rules() {
    std::lock_guard lock(g_sweep_mutex);
    if (!g_sweep_rules) g_sweep_rules = parse_sweep_rules(find_targeting_json());
    return *g_sweep_rules;
}

}  // namespace

void load_sweep_rules(const std::filesystem::path& path) {
    auto parsed = parse_sweep_rules(path);
    std::lock_guard lock(g_sweep_mutex);
    g_sweep_rules = std::move(parsed);
}

bool sweeps_around_the_dancer(std::string_view ability_name) {
    return sweep_rules().sweeps_around_dancer.count(std::string(ability_name)) != 0;
}

bool sweeps_around_the_caster(std::string_view ability_name) {
    return sweep_rules().sweeps_around_caster.count(std::string(ability_name)) != 0;
}

bool reaims_each_tick(std::string_view ability_name) {
    return sweep_rules().reaims_each_tick.count(std::string(ability_name)) != 0;
}

std::vector<uint64_t> caught_by(const std::vector<AbilityReach>& shapes, const SweepPose& pose,
                                const std::vector<SweptBody>& bodies, double scale, bool use_facing) {
    std::vector<uint64_t> caught;
    for (const auto& body : bodies) {
        if (inside_any_shape(shapes, body.x - pose.x, body.y - pose.y, pose.yaw_deg, body.slack, scale, use_facing,
                             body.floor - pose.floor))
            caught.push_back(body.id);
    }
    return caught;
}

std::optional<double> window_interval(const std::vector<AbilityEvent>& impacts, size_t shot) {
    if (shot >= impacts.size()) return std::nullopt;
    for (size_t before = shot; before-- > 0;)
        if (impacts[before].key == impacts[shot].key)
            return static_cast<double>(impacts[shot].at) - impacts[before].at;
    return std::nullopt;
}

bool step_targets_locked_melee(uint64_t ability_id, const std::vector<AbilityEvent>& hits,
                               const AbilityHitCatalog& catalog) {
    if (hits.empty()) return false;
    return std::all_of(hits.begin(), hits.end(), [&](const AbilityEvent& hit) {
        return catalog.targeting_of(ability_id, hit.targeting) == "Default_Melee_LockedTargetRange";
    });
}

bool mixes_locked_melee_and_area(uint64_t ability_id, const AbilityTiming& record,
                                 const AbilityHitCatalog& catalog) {
    bool has_locked = false;
    bool has_area = false;
    for (const auto& step : record.steps) {
        if (step.hits.empty()) continue;
        if (step_targets_locked_melee(ability_id, step.hits, catalog))
            has_locked = true;
        else
            has_area = true;
        if (has_locked && has_area) return true;
    }
    return false;
}

}  // namespace aoc::abilities
