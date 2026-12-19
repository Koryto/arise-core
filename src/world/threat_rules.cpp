#include "world/threat_rules.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world::threat {

std::optional<Term> term_of(uint64_t term_id) {
    switch (term_id) {
    case kBaseTermId: return Term::Base;
    case kAdditiveTermId: return Term::Additive;
    case kMultiplierTermId: return Term::Multiplier;
    default: return std::nullopt;
    }
}

Merge merge_of(std::string_view text) {
    // design/effect-records.json writes the enum whole:
    // "EMergeRuleOverride::Merge_Add". Only the part after the last ':'
    // decides.
    const auto colon = text.rfind(':');
    const auto name = colon == std::string_view::npos ? text : text.substr(colon + 1);
    if (name == "Merge_Add") return Merge::Add;
    if (name == "Merge_Multiply") return Merge::Multiply;
    return Merge::Default;
}

namespace {
void apply(double& slot, const BoundTerm& bound) {
    // CacheDB FTermRecordBase::MergeRule is Merge_Add for all three Threat terms
    // (0x5429e3ef83680000/2/3), so Merge_Default falls back to addition rather than
    // overwriting Tank ThreatGeneration (e.g. Pulverize "+300% additional threat").
    switch (bound.merge) {
    case Merge::Default:
    case Merge::Add: slot += bound.value; break;
    case Merge::Multiply: slot *= bound.value; break;
    }
}
}  // namespace

double damage_threat(double health_taken, double threat_generation, bool weapon_combo,
                     const std::vector<BoundTerm>& terms) {
    // ThreatToTarget's own three terms (design/stat-formulas.json L5162-5185).
    double base = std::max(health_taken, 0.0);
    double mult = weapon_combo ? 1.0 : threat_generation;
    double add = 0.0;
    for (const auto& bound : terms) {
        switch (bound.term) {
        case Term::Base: apply(base, bound); break;
        case Term::Multiplier: apply(mult, bound); break;
        case Term::Additive: apply(add, bound); break;
        }
    }
    return base * mult + add;
}

double heal_threat(double healed, double threat_generation) {
    // ThreatObserved (design/stat-formulas.json L5137-5158).
    return std::max(healed, 0.0) * kHealThreatFactor * threat_generation;
}

namespace {

struct ThreatOverrideRule {
    bool applies_to_observed = true;
    std::optional<double> fixed;
    std::optional<double> magical_power_mult;
};

std::filesystem::path find_effect_records_json() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path rel("design/effect-records.json");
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

struct TransparentStringHash {
    using is_transparent = void;
    size_t operator()(std::string_view value) const noexcept { return std::hash<std::string_view>{}(value); }
    size_t operator()(const std::string& value) const noexcept { return std::hash<std::string_view>{}(value); }
};

struct TransparentStringEqual {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const noexcept { return a == b; }
};

using ThreatOverrideMap = std::unordered_map<std::string, ThreatOverrideRule, TransparentStringHash, TransparentStringEqual>;

ThreatOverrideMap parse_threat_overrides(const std::filesystem::path& path) {
    ThreatOverrideMap loaded;
    if (path.empty()) return loaded;
    std::ifstream input(path);
    if (!input) return loaded;
    nlohmann::json doc;
    try {
        input >> doc;
    } catch (...) {
        return loaded;
    }
    const auto hits = doc.find("hits");
    if (hits == doc.end() || !hits->is_object()) return loaded;
    for (auto it = hits->begin(); it != hits->end(); ++it) {
        const auto ov = it.value().find("threat_override");
        if (ov == it.value().end() || !ov->is_object()) continue;
        ThreatOverrideRule rule;
        rule.applies_to_observed = ov->value("observed", true);
        if (ov->contains("fixed") && (*ov)["fixed"].is_number())
            rule.fixed = (*ov)["fixed"].get<double>();
        if (ov->contains("magical_power_mult") && (*ov)["magical_power_mult"].is_number())
            rule.magical_power_mult = (*ov)["magical_power_mult"].get<double>();
        loaded.emplace(it.key(), rule);
    }
    return loaded;
}

std::mutex g_threat_mutex;
// Retired tables stay alive for process lifetime so hot-path readers stay lock-free without atomic shared_ptr.
std::vector<std::unique_ptr<ThreatOverrideMap>> g_threat_snapshots;
std::atomic<const ThreatOverrideMap*> g_threat_overrides{nullptr};

const ThreatOverrideMap& threat_overrides() {
    if (const auto* current = g_threat_overrides.load(std::memory_order_acquire)) return *current;
    auto parsed = std::make_unique<ThreatOverrideMap>(parse_threat_overrides(find_effect_records_json()));
    std::lock_guard lock(g_threat_mutex);
    if (const auto* existing = g_threat_overrides.load(std::memory_order_relaxed)) return *existing;
    const auto* raw = parsed.get();
    g_threat_snapshots.push_back(std::move(parsed));
    g_threat_overrides.store(raw, std::memory_order_release);
    return *raw;
}

}  // namespace

void load_threat_overrides(const std::filesystem::path& path) {
    auto parsed = std::make_unique<ThreatOverrideMap>(parse_threat_overrides(path));
    std::lock_guard lock(g_threat_mutex);
    const auto* raw = parsed.get();
    g_threat_snapshots.push_back(std::move(parsed));
    g_threat_overrides.store(raw, std::memory_order_release);
}

void ensure_threat_overrides_loaded(const std::filesystem::path& path) {
    if (g_threat_overrides.load(std::memory_order_acquire)) return;
    auto parsed = std::make_unique<ThreatOverrideMap>(parse_threat_overrides(path));
    std::lock_guard lock(g_threat_mutex);
    if (g_threat_overrides.load(std::memory_order_relaxed)) return;
    const auto* raw = parsed.get();
    g_threat_snapshots.push_back(std::move(parsed));
    g_threat_overrides.store(raw, std::memory_order_release);
}

std::optional<double> whole_override(std::string_view hit_name, bool observed, double magical_power) {
    // Driven by optional `threat_override` on hit records in design/effect-records.json.
    const auto& table = threat_overrides();
    const auto it = table.find(hit_name);
    if (it == table.end()) return std::nullopt;
    const auto& rule = it->second;
    if (observed && !rule.applies_to_observed) return std::nullopt;
    if (rule.fixed.has_value()) return *rule.fixed;
    if (rule.magical_power_mult.has_value()) return magical_power * (*rule.magical_power_mult);
    return std::nullopt;
}

double threat_generation_or_default(std::optional<double> sheet_value) {
    if (!sheet_value || !(*sheet_value > 0.0)) return kNoThreatGeneration;
    return *sheet_value;
}

namespace {

void sort_rows(std::vector<ThreatRow>& rows) {
    std::stable_sort(rows.begin(), rows.end(), [](const ThreatRow& a, const ThreatRow& b) {
        if (a.ranked() != b.ranked()) return a.ranked() > b.ranked();
        return a.name < b.name;
    });
}

}  // namespace

std::vector<std::string> format_threat_table(const std::string& creature, std::vector<ThreatRow> rows) {
    sort_rows(rows);
    std::vector<std::string> lines;
    char buffer[256];
    if (rows.empty()) {
        std::snprintf(buffer, sizeof buffer, "%s: no threat", creature.c_str());
        lines.emplace_back(buffer);
        return lines;
    }
    std::snprintf(buffer, sizeof buffer, "%s: %zu on its map", creature.c_str(), rows.size());
    lines.emplace_back(buffer);
    const double top = rows.front().ranked();
    int rank = 0;
    for (const auto& row : rows) {
        ++rank;
        const double pct = top > 0.0 ? 100.0 * row.ranked() / top : 0.0;
        std::snprintf(buffer, sizeof buffer, "#%d %s threat %.0f dmg %.0f heal %.0f %.0f%%", rank,
                      row.name.c_str(), row.threat, row.damage, row.healing, pct);
        std::string line = buffer;
        if (row.target) line += " *";
        if (row.taunt_seconds > 0.0) {
            std::snprintf(buffer, sizeof buffer, " taunt %.1fs", row.taunt_seconds);
            line += buffer;
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

std::string format_threat_standing(const std::string& creature, std::vector<ThreatRow> rows,
                                   const std::string& me) {
    sort_rows(rows);
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const ThreatRow& row) { return row.name == me; });
    if (it == rows.end()) return {};
    const auto rank = static_cast<std::size_t>(it - rows.begin()) + 1;
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, "%s: you #%zu of %zu, %.0f", creature.c_str(), rank, rows.size(),
                  it->ranked());
    std::string line = buffer;
    if (rank == 1) {
        if (rows.size() > 1) {
            std::snprintf(buffer, sizeof buffer, ", %.0f ahead of %s", it->ranked() - rows[1].ranked(),
                          rows[1].name.c_str());
            line += buffer;
        }
    } else {
        std::snprintf(buffer, sizeof buffer, ", %.0f behind %s", rows.front().ranked() - it->ranked(),
                      rows.front().name.c_str());
        line += buffer;
    }
    if (it->target) line += " *";
    if (it->taunt_seconds > 0.0) {
        std::snprintf(buffer, sizeof buffer, " taunt %.1fs", it->taunt_seconds);
        line += buffer;
    }
    return line;
}

}  // namespace aoc::world::threat
