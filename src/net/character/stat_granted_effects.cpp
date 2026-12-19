#include "net/character/stat_granted_effects.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <regex>
#include <stdexcept>

namespace aoc::net {

namespace {
constexpr uint64_t kPassiveStatLifesteal = 0x5429e46669420ec9ULL;  // the effect engine's own (net/effect_engine.cpp)

uint64_t hex(const std::string& text) { return std::stoull(text, nullptr, 16); }
}  // namespace

StatGrantedEffects StatGrantedEffects::load(const std::filesystem::path& path) {
    StatGrantedEffects out;
    std::ifstream input(path);
    if (!input) return out;
    const auto document = nlohmann::json::parse(input);
    // "GetStat(GetInstigator(), $#<type>:<stat id>$) > 0.0", whitespace folded by the export.
    static const std::regex kPositive(R"(^GetStat\(GetInstigator\(\), \$#\d+:(\d+)\$\) > 0\.0$)");
    for (const auto& row : document.at("granted")) {
        StatGrantedEffect granted;
        granted.stat = row.at("stat").get<std::string>();
        granted.stat_id = hex(row.at("stat_id").get<std::string>());
        granted.effect = row.at("effect").get<std::string>();
        granted.effect_id = hex(row.at("effect_id").get<std::string>());
        std::smatch match;
        const auto expression = row.at("should_grant").get<std::string>();
        if (granted.effect_id == kPassiveStatLifesteal || !std::regex_match(expression, match, kPositive) ||
            std::stoull(match[1].str()) != granted.stat_id) {
            ++out.skipped_;
            continue;
        }
        out.rows_.push_back(std::move(granted));
    }
    return out;
}

std::set<uint64_t> StatGrantedEffects::wanted(const std::function<float(uint64_t)>& stat_of) const {
    std::set<uint64_t> out;
    for (const auto& row : rows_)
        if (stat_of(row.stat_id) > 0.0f) out.insert(row.effect_id);
    return out;
}

}  // namespace aoc::net
