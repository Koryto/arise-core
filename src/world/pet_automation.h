#pragma once
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world {

// Installed client: DefaultAbilities is appended in order by 146B946D0 /
// 146B90310; DecideOnAbilityByPriorityTask::Tick 145E81650 takes the first
// usable KnownAbilities entry. The three pet Blueprint arrays and their
// AIUseAbilityCondition records are loaded from design/pet-rules.json
// (docs/game/pet-automation.md).
enum class PetAutoGate { Never, NotMostHated, FullEssence, HurtFriend, CleanseFriend, FullEssenceEnemy };
struct PetAutoOption { std::string_view ability; PetAutoGate gate; };
struct PetAutoContext {
    bool enabled = false, attackable = false, helpable = false, hostile = false, friendly = false;
    bool most_hated = false, dispellable = false;
    float essence = 0, health = 0, max_health = 0;
};

namespace pet_automation_detail {

inline std::filesystem::path find_pet_rules_json() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path rel = fs::path("design") / "pet-rules.json";
    fs::path cur = fs::current_path(ec);
    for (int depth = 0; depth < 8 && !cur.empty(); ++depth) {
        const fs::path candidate = cur / rel;
        if (fs::exists(candidate, ec)) return candidate;
        const fs::path parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return {};
}

inline PetAutoGate parse_gate(std::string_view name) {
    if (name == "NotMostHated") return PetAutoGate::NotMostHated;
    if (name == "FullEssence") return PetAutoGate::FullEssence;
    if (name == "HurtFriend") return PetAutoGate::HurtFriend;
    if (name == "CleanseFriend") return PetAutoGate::CleanseFriend;
    if (name == "FullEssenceEnemy") return PetAutoGate::FullEssenceEnemy;
    return PetAutoGate::Never;
}

struct PetBarSkillRule {
    int32_t slot = 0;
    uint64_t ability_id = 0;
    std::string command;
};

struct PetVesselRules {
    uint64_t siphon_ability_id = 0;
    float siphon_mana_ratio = 0.0f;
    uint64_t extract_ability_id = 0;
    float extract_health_ratio = 0.0f;
    std::unordered_set<uint64_t> aimed_at_pet_ability_ids;
};

struct PetRulesTable {
    std::string base_stat_list;
    std::unordered_map<std::string, std::string> stat_lists;
    std::deque<std::string> ability_storage;
    std::unordered_map<std::string, std::vector<PetAutoOption>> options;
    std::unordered_map<std::string, std::vector<PetBarSkillRule>> bar_skills;
    std::unordered_set<std::string> disengage_hits;
    std::unordered_set<std::string> rest_effects;
    std::unordered_set<std::string> holds_ground_effects;
    std::unordered_set<std::string> toggle_abilities;
    std::unordered_set<std::string> pose_hold_abilities;
    std::unordered_set<std::string> auto_attack_pause_effects;
    std::string teleport_ability;
    PetVesselRules vessel;
};

inline uint64_t parse_u64(const nlohmann::json& obj, const char* key) {
    const auto text = obj.value(key, std::string{});
    return text.empty() ? 0ULL : std::stoull(text, nullptr, 0);
}

inline std::unordered_set<std::string> load_string_set(const nlohmann::json& obj, const char* key) {
    std::unordered_set<std::string> out;
    for (const auto& v : obj.value(key, nlohmann::json::array()))
        if (v.is_string()) out.insert(v.get<std::string>());
    return out;
}

inline PetRulesTable parse_pet_rules_file(const std::filesystem::path& path) {
    PetRulesTable loaded;
    if (path.empty()) return loaded;
    std::ifstream input(path);
    if (!input) return loaded;
    nlohmann::json doc;
    try {
        input >> doc;
    } catch (...) {
        return loaded;
    }
    loaded.base_stat_list = doc.value("base_stat_list", std::string{});
    if (const auto kr = doc.find("kit_rules"); kr != doc.end() && kr->is_object()) {
        loaded.disengage_hits = load_string_set(*kr, "disengage_hits");
        loaded.rest_effects = load_string_set(*kr, "rest_effects");
        loaded.holds_ground_effects = load_string_set(*kr, "holds_ground_effects");
        loaded.toggle_abilities = load_string_set(*kr, "toggle_abilities");
        loaded.pose_hold_abilities = load_string_set(*kr, "pose_hold_abilities");
        loaded.auto_attack_pause_effects = load_string_set(*kr, "auto_attack_pause_effects");
        loaded.teleport_ability = kr->value("teleport_ability", std::string{});
    }
    if (const auto vr = doc.find("vessel_rules"); vr != doc.end() && vr->is_object()) {
        loaded.vessel.siphon_ability_id = parse_u64(*vr, "siphon_ability_id");
        loaded.vessel.siphon_mana_ratio = vr->value("siphon_mana_ratio", 0.0f);
        loaded.vessel.extract_ability_id = parse_u64(*vr, "extract_ability_id");
        loaded.vessel.extract_health_ratio = vr->value("extract_health_ratio", 0.0f);
        for (const auto& v : vr->value("aimed_at_pet_ability_ids", nlohmann::json::array()))
            if (v.is_string()) loaded.vessel.aimed_at_pet_ability_ids.insert(std::stoull(v.get<std::string>(), nullptr, 0));
    }
    const auto families = doc.find("families");
    if (families != doc.end() && families->is_object()) {
        for (auto it = families->begin(); it != families->end(); ++it) {
            const std::string& kind = it.key();
            const auto& fam = it.value();
            if (auto sl = fam.value("stat_list", std::string{}); !sl.empty())
                loaded.stat_lists.emplace(kind, std::move(sl));
            std::vector<PetAutoOption> opts;
            for (const auto& entry : fam.value("automation", nlohmann::json::array())) {
                auto ab = entry.value("ability", std::string{});
                if (ab.empty()) continue;
                loaded.ability_storage.push_back(std::move(ab));
                opts.push_back(PetAutoOption{loaded.ability_storage.back(),
                                             parse_gate(entry.value("gate", std::string{}))});
            }
            loaded.options.emplace(kind, std::move(opts));
            std::vector<PetBarSkillRule> skills;
            for (const auto& entry : fam.value("bar_skills", nlohmann::json::array())) {
                skills.push_back(PetBarSkillRule{
                    entry.value("slot", 0),
                    parse_u64(entry, "ability_id"),
                    entry.value("command", std::string{}),
                });
            }
            if (!skills.empty()) loaded.bar_skills.emplace(kind, std::move(skills));
        }
    }
    return loaded;
}

struct PetRulesStore {
    std::mutex mutex;
    std::optional<PetRulesTable> table;
};

inline PetRulesStore& pet_rules_store() {
    static PetRulesStore store;
    return store;
}

inline void load_pet_rules(const std::filesystem::path& path) {
    auto parsed = parse_pet_rules_file(path);
    auto& store = pet_rules_store();
    std::lock_guard lock(store.mutex);
    store.table = std::move(parsed);
}

inline const PetRulesTable& pet_rules() {
    auto& store = pet_rules_store();
    std::lock_guard lock(store.mutex);
    if (!store.table) store.table = parse_pet_rules_file(find_pet_rules_json());
    return *store.table;
}

}  // namespace pet_automation_detail

inline std::span<const PetAutoOption> pet_auto_options(std::string_view kind) {
    const auto& table = pet_automation_detail::pet_rules().options;
    const auto it = table.find(std::string(kind));
    if (it == table.end()) return {};
    return it->second;
}

inline constexpr bool pet_auto_eligible(PetAutoGate gate, const PetAutoContext& context) {
    if (!context.enabled) return false;
    switch (gate) {
    case PetAutoGate::Never: return false; // AIUseAbilityCondition NeverConsider.
    case PetAutoGate::NotMostHated: return context.attackable && !context.most_hated;
    // AIConditionScript_SummonerAtMaxEssence compares to 100 with EqualEqual,
    // rather than comparing to the manual ability's lower activation cost.
    case PetAutoGate::FullEssence: return context.attackable && context.essence == 100.0f;
    case PetAutoGate::FullEssenceEnemy: return context.hostile && context.essence == 100.0f;
    // TargetHealth_Below%_80, strict LessThan in the recovered record.
    case PetAutoGate::HurtFriend:
        return context.helpable && context.health > 0 && context.max_health > 0
            && context.health * 100.0f < context.max_health * 80.0f;
    case PetAutoGate::CleanseFriend: return context.friendly && context.dispellable;
    }
    return false;
}

template <typename Ready>
std::string_view select_pet_automation(std::string_view kind, const PetAutoContext& context, Ready&& ready) {
    for (const auto& option : pet_auto_options(kind))
        if (pet_auto_eligible(option.gate, context) && ready(option.ability)) return option.ability;
    return {};
}

}  // namespace aoc::world
