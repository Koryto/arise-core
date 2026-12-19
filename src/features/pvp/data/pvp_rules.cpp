#include "features/pvp/data/pvp_rules.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <climits>
#include <unistd.h>
#endif

namespace aoc::pvp {
namespace {

std::filesystem::path executable_dir() {
#ifdef _WIN32
    char buffer[MAX_PATH]{};
    if (::GetModuleFileNameA(nullptr, buffer, MAX_PATH) == 0) return {};
#else
    char buffer[PATH_MAX]{};
    const auto length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0) return {};
    buffer[length] = '\0';
#endif
    return std::filesystem::path(buffer).parent_path();
}

std::filesystem::path find_design_file(const char* filename) {
    std::error_code ec;
    const auto search_up = [&](std::filesystem::path dir) -> std::filesystem::path {
        for (int depth = 0; depth < 6 && !dir.empty(); ++depth) {
            const auto candidate = dir / "design" / filename;
            if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
            const auto parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
        return {};
    };
    if (auto found = search_up(std::filesystem::current_path(ec)); !found.empty()) return found;
    if (auto found = search_up(executable_dir()); !found.empty()) return found;
    return std::filesystem::path("design") / filename;
}

uint64_t parse_id(const nlohmann::json& value, const char* field) {
    if (value.is_number_unsigned()) return value.get<uint64_t>();
    if (!value.is_string()) throw std::runtime_error(std::string("pvp-rules.json: ") + field + " must be a hex string");
    const auto text = value.get<std::string>();
    if (text.empty()) throw std::runtime_error(std::string("pvp-rules.json: ") + field + " is empty");
    size_t used = 0;
    const auto parsed = std::stoull(text, &used, 0);
    if (used != text.size()) throw std::runtime_error(std::string("pvp-rules.json: invalid ") + field + ": " + text);
    return parsed;
}

PvpRules parse_file(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open PvP rules file: " + path.string());
    nlohmann::json doc;
    in >> doc;
    if (!doc.is_object()) throw std::runtime_error("pvp-rules.json must be a JSON object");

    PvpRules rules;
    rules.pvp_force_flag_effect_id = parse_id(doc.at("pvp_force_flag_effect_id"), "pvp_force_flag_effect_id");
    for (const auto& entry : doc.at("corruption_tier_effect_ids"))
        rules.corruption_tier_effect_ids.push_back(parse_id(entry, "corruption_tier_effect_ids"));
    if (const auto it = doc.find("corruption_rules"); it != doc.end() && it->is_object()) {
        const auto& c = *it;
        rules.corruption.level_gap = c.value("level_gap", rules.corruption.level_gap);
        rules.corruption.corruption_per_level = c.value("corruption_per_level", rules.corruption.corruption_per_level);
        rules.corruption.blight_per_level = c.value("blight_per_level", rules.corruption.blight_per_level);
        rules.corruption.blight_weight = c.value("blight_weight", rules.corruption.blight_weight);
        rules.corruption.minimum_reduction = c.value("minimum_reduction", rules.corruption.minimum_reduction);
        rules.corruption.reduction_share = c.value("reduction_share", rules.corruption.reduction_share);
        rules.corruption.remainder = c.value("remainder", rules.corruption.remainder);
        rules.corruption.avg_kills_per_redux = c.value("avg_kills_per_redux", rules.corruption.avg_kills_per_redux);
        rules.corruption.owned_creature_kill_corruption =
            c.value("owned_creature_kill_corruption", rules.corruption.owned_creature_kill_corruption);
    }
    return rules;
}

std::mutex g_mutex;
std::optional<PvpRules> g_rules;

}  // namespace

const PvpRules& load_pvp_rules(const std::filesystem::path& path) {
    auto parsed = parse_file(path);
    std::lock_guard lock(g_mutex);
    g_rules = std::move(parsed);
    return *g_rules;
}

void reset_pvp_rules() {
    std::lock_guard lock(g_mutex);
    g_rules.reset();
}

const PvpRules& pvp_rules() {
    std::lock_guard lock(g_mutex);
    if (!g_rules) {
        const auto path = find_design_file("pvp-rules.json");
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) {
            g_rules = parse_file(path);
        } else {
            g_rules.emplace();
        }
    }
    return *g_rules;
}

}  // namespace aoc::pvp
