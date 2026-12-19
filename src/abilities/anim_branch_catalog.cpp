// Holds the bodies of anim_branch_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/anim_branch_catalog.h"
#include "abilities/ability_catalog.h"

#include <algorithm>
#include <fstream>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

std::optional<int32_t> capped_hold_branch_key(const AbilityDefinition& ability, double held_seconds) {
    if (!ability.held || !std::isfinite(ability.max_hold_seconds) || ability.max_hold_seconds <= 0
        || !std::isfinite(held_seconds) || held_seconds <= ability.max_hold_seconds) return std::nullopt;
    return ability.cancel_hold_branch_key;
}

namespace {

uint64_t identifier(const nlohmann::json& object, const char* key) {
    const auto text = object.value(key, std::string{});
    return text.empty() ? 0 : std::stoull(text, nullptr, 0);
}

float number(const nlohmann::json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? it->get<float>() : 0.0f;
}

// A variant montage's own notifies, the shape design generator writes them in.
AbilityTiming timing_of(const std::string& montage, const nlohmann::json& row) {
    AbilityTiming timing;
    timing.montage = montage;
    timing.length = number(row, "length");
    timing.cast_end = number(row, "cast_end");
    timing.anim_end = number(row, "anim_end");
    for (const auto& value : row.value("spawns", nlohmann::json::array()))
        timing.spawns.push_back({value.value("at", 0.0f), value.value("key", 0)});
    for (const auto& value : row.value("fires", nlohmann::json::array())) {
        AbilityEvent fire{value.value("at", 0.0f), value.value("key", 0)};
        fire.existing = value.value("existing", false);
        fire.newest = value.value("newest", false);
        timing.fires.push_back(fire);
    }
    for (const auto& value : row.value("hits", nlohmann::json::array())) {
        AbilityEvent hit{value.value("at", 0.0f), value.value("key", 0)};
        hit.montage = hit.at;
        hit.targeting = value.value("targeting_key", 0);
        for (const auto& key : value.value("additional_keys", nlohmann::json::array()))
            if (key.is_number_integer()) hit.also.push_back(key.get<int>());
        timing.hits.push_back(std::move(hit));
    }
    std::sort(timing.hits.begin(), timing.hits.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
    for (const auto& value : row.value("hit_windows", nlohmann::json::array()))
        timing.windows.push_back({value.value("at", 0.0f), value.value("duration", 0.0f),
            value.value("key", 0), value.value("multiple_hits", false), value.value("interval", 0.0f),
            value.value("targeting_key", 0)});
    for (const auto& value : row.value("locks", nlohmann::json::array())) {
        LockWindow lock{value.value("at", 0.0f), value.value("end", 0.0f)};
        if (lock.end > lock.at) timing.locks.push_back(lock);
    }
    std::sort(timing.locks.begin(), timing.locks.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
    for (const auto& at : row.value("sections", nlohmann::json::array()))
        if (at.is_number()) timing.sections.push_back(at.get<float>());
    std::sort(timing.sections.begin(), timing.sections.end());
    timing.montages_read = true;
    return timing;
}

}  // namespace

AnimBranchCatalog AnimBranchCatalog::load(const std::filesystem::path& path) {
    AnimBranchCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    for (const auto& row : document.value("abilities", nlohmann::json::array())) {
        const auto name = row.value("ability", std::string{});
        if (name.empty()) continue;
        AbilityBranches branches;
        for (const auto& entry : row.value("branches", nlohmann::json::array())) {
            AnimBranch branch;
            branch.key = entry.value("key", 0);
            branch.record = entry.value("record", std::string{});
            branch.record_id = identifier(entry, "record_id");
            for (const auto& value : entry.value("montages", nlohmann::json::array())) {
                BranchVariant variant;
                variant.expression = value.value("expression", std::string{});
                variant.section = value.value("section", std::string{});
                variant.montage = value.value("montage", std::string{});
                variant.path = value.value("path", std::string{});
                if (const auto timing = value.find("timing"); timing != value.end() && timing->is_object()) {
                    variant.timed = true;
                    variant.start = number(*timing, timing->contains("start_exact") ? "start_exact" : "start");
                    variant.timing = timing_of(variant.montage, *timing);
                }
                branch.variants.push_back(std::move(variant));
            }
            branches.anim.push_back(std::move(branch));
        }
        for (const auto& entry : row.value("conditional_branches", nlohmann::json::array())) {
            ConditionalBranch branch;
            branch.key = entry.value("key", 0);
            branch.record = entry.value("record", std::string{});
            branch.record_id = identifier(entry, "record_id");
            branch.trigger = entry.value("trigger", std::string{});
            branch.evaluate_on_tick = entry.value("evaluate_on_tick", false);
            // Absent reads as predicted: a branch nobody said is the server's stays the client's.
            branch.predicted = entry.value("predicted_on_autonomous_client", true);
            branch.only_with_valid_target = entry.value("only_with_valid_target", false);
            branch.hit_events = entry.value("events", nlohmann::json::object()).value("HitEvents", uint8_t{0});
            branch.anim_branch = entry.value("anim_branch", std::string{});
            branch.anim_branch_id = identifier(entry, "anim_branch_id");
            branches.conditional.push_back(std::move(branch));
        }
        catalog.abilities_[name] = std::move(branches);
    }
    return catalog;
}

const AnimBranch* AnimBranchCatalog::server_branch(std::string_view ability) const {
    const auto* branches = find(ability);
    if (!branches) return nullptr;
    for (const auto& conditional : branches->conditional) {
        if (conditional.predicted) continue;
        const auto* branch = branches->anim_record(conditional.anim_branch_id);
        if (!branch || branch->variants.size() < 2) continue;
        const auto& first = branch->variants.front().montage;
        const bool moves_montage = std::any_of(branch->variants.begin() + 1, branch->variants.end(),
                                               [&](const BranchVariant& variant) {
                                                   return variant.timed && !variant.montage.empty() &&
                                                          variant.montage != first;
                                               });
        if (moves_montage) return branch;
    }
    return nullptr;
}

std::vector<const ConditionalBranch*> AnimBranchCatalog::hit_branches(std::string_view ability,
                                                                      uint8_t event) const {
    std::vector<const ConditionalBranch*> out;
    const auto* branches = find(ability);
    if (!branches) return out;
    for (const auto& conditional : branches->conditional)
        if (!conditional.predicted && (conditional.hit_events & event)
            && branches->anim_record(conditional.anim_branch_id))
            out.push_back(&conditional);
    return out;
}

std::vector<const AnimBranch*> AnimBranchCatalog::same_choice(std::string_view ability,
                                                             const AnimBranch& branch) const {
    std::vector<const AnimBranch*> out;
    const auto* branches = find(ability);
    if (!branches) return out;
    const auto choice = [](const AnimBranch& one) {
        std::vector<std::pair<std::string, std::string>> pairs;
        for (const auto& variant : one.variants) pairs.emplace_back(variant.montage, variant.section);
        return pairs;
    };
    const auto wanted = choice(branch);
    for (const auto& other : branches->anim)
        if (other.record_id != branch.record_id && choice(other) == wanted) out.push_back(&other);
    std::stable_sort(out.begin(), out.end(), [](const AnimBranch* a, const AnimBranch* b) { return a->key < b->key; });
    return out;
}

size_t AnimBranchCatalog::server_chosen() const {
    size_t count = 0;
    for (const auto& [name, branches] : abilities_)
        if (server_branch(name)) ++count;
    return count;
}

BranchPlan plan_branch(const BranchVariant& variant, double speed) {
    BranchPlan plan;
    plan.position = variant.start;
    const auto& timing = variant.timing;
    plan.rate = timing.play_rate(speed);
    for (const auto& hit : timing.hits) {
        if (hit.montage + 1e-4f < variant.start) continue;
        AbilityEvent landing = hit;
        landing.at = static_cast<float>(timing.wall_from(variant.start, hit.montage, plan.rate));
        plan.hits.push_back(std::move(landing));
    }
    if (timing.anim_end > variant.start)
        plan.ends_after = timing.wall_from(variant.start, timing.anim_end, plan.rate);
    plan.cleanup_after = timing.length > variant.start
        ? timing.wall_from(variant.start, timing.length, plan.rate) : plan.ends_after;
    for (const auto& window : timing.windows) {
        if (!window.key || window.duration <= 0 || variant.start < window.at
            || variant.start >= window.at + window.duration) continue;
        AbilityEvent entry{0, window.key, variant.start};
        entry.targeting = window.targeting_key;
        plan.window_entries.push_back(std::move(entry));
    }
    return plan;
}

}  // namespace aoc::abilities
