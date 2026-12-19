#include "features/combat/data/unit_cast_target_rule.h"

#include "abilities/ability_catalog.h"
#include "abilities/targeting_catalog.h"
#include "world/relationships.h"

#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace aoc::combat {

namespace {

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

std::unordered_set<std::string> parse_no_self_body_montage(const std::filesystem::path& path) {
    std::unordered_set<std::string> loaded;
    if (path.empty()) return loaded;
    std::ifstream input(path);
    if (!input) return loaded;
    nlohmann::json doc;
    try {
        input >> doc;
    } catch (...) {
        return loaded;
    }
    for (const auto& entry : doc.value("abilities", nlohmann::json::array())) {
        if (entry.value("no_self_body_montage", false)) {
            if (auto name = entry.value("name", std::string{}); !name.empty())
                loaded.insert(std::move(name));
        }
    }
    return loaded;
}

std::mutex g_montage_mutex;
std::optional<std::unordered_set<std::string>> g_no_self_body_montage;

const std::unordered_set<std::string>& no_self_body_montage_abilities() {
    std::lock_guard lock(g_montage_mutex);
    if (!g_no_self_body_montage) g_no_self_body_montage = parse_no_self_body_montage(find_targeting_json());
    return *g_no_self_body_montage;
}

}  // namespace

void load_body_montage_rules(const std::filesystem::path& path) {
    auto parsed = parse_no_self_body_montage(path);
    std::lock_guard lock(g_montage_mutex);
    g_no_self_body_montage = std::move(parsed);
}

UnitCastTargetRule unit_cast_target_rule(const abilities::AbilityDefinition& ability,
                                           const abilities::TargetingCatalog& targeting) {
    if (targeting.aim_mode(ability.id) != "unit") return {};
    const auto mask = targeting.applicable_targets(ability.id);
    if (!mask) return {};
    // design/ability-aim.json fields.applicable_targets: the client's
    // FAoCAbilityRecordBase::ApplicableTargets / EAffectedTarget bits.
    return {true, (*mask & world::affected_target::kSelf) != 0,
                  (*mask & (world::affected_target::kAlly | world::affected_target::kParty
                      | world::affected_target::kRaid | world::affected_target::kEventParticipant)) != 0,
                  (*mask & world::affected_target::kEnemy) != 0};
}

bool body_montage_allowed(std::string_view ability_name, bool self_target) {
    // Driven by `no_self_body_montage` in design/ability-targeting.json
    // (abilities whose self-targeted AnimMontage entry has empty AbilityAnimationSoftPaths).
    if (!self_target) return true;
    return no_self_body_montage_abilities().count(std::string(ability_name)) == 0;
}

}  // namespace aoc::combat
