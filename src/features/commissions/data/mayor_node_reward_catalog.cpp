#include "features/commissions/data/mayor_node_reward_catalog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace aoc::world {

namespace {

uint64_t hex(const nlohmann::json& value) { return std::stoull(value.get<std::string>(), nullptr, 16); }

// ENodeReputationRank (client type layout).
uint8_t rank(const std::string& name) {
    static const char* const names[] = {"Peasant", "Commoner", "Liege", "Noble", "Aristocrat"};
    for (uint8_t i = 0; i < 5; ++i)
        if (name == names[i]) return i;
    throw std::runtime_error("mayor node rewards: unknown reputation rank " + name);
}

}  // namespace

MayorNodeRewardCatalog MayorNodeRewardCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    const auto document = nlohmann::json::parse(file);
    MayorNodeRewardCatalog catalog;
    for (const auto& [reward_id, reward] : document.at("rewards").items()) {
        const auto id_of_reward = std::stoull(reward_id, nullptr, 16);
        auto& grants = catalog.rewards_[id_of_reward];
        if (reward.contains("war_declaration_v2")) {
            const auto& war = reward.at("war_declaration_v2");
            const auto token = hex(war.at("id"));
            if (!token) throw std::runtime_error("mayor node rewards: " + reward_id + " names war 0");
            catalog.war_tokens_[id_of_reward] = token;
            catalog.war_names_[token] = war.at("name").get<std::string>();
        }
        for (const auto& mod : reward.at("mods")) {
            const auto id = hex(mod.at("mod"));
            const auto seconds = mod.at("duration_s").get<int64_t>();
            if (seconds <= 0) throw std::runtime_error("mayor node rewards: " + reward_id + " has a mod that lasts no time");
            grants.push_back({id, seconds});
            NodeBoonMod parsed;
            parsed.mod = id;
            parsed.name = mod.at("name").get<std::string>();
            for (const auto& effect : mod.at("effects")) {
                NodeBoonEffect e;
                e.effect = hex(effect.at("effect"));
                e.effect_name = effect.at("effect_name").get<std::string>();
                const auto& classes = effect.at("classifications");
                e.characters = std::find(classes.begin(), classes.end(), "Character") != classes.end();
                e.citizen_only = effect.at("citizen_only").get<bool>();
                e.min_rank = rank(effect.at("min_rank").get<std::string>());
                e.global = effect.at("global").get<bool>();
                e.global_min_rank = rank(effect.at("global_min_rank").get<std::string>());
                parsed.effects.push_back(std::move(e));
            }
            // The same record in every reward that names it: the first read stands.
            catalog.mods_.emplace(id, std::move(parsed));
        }
    }
    return catalog;
}

const std::vector<MayorNodeRewardCatalog::Grant>& MayorNodeRewardCatalog::grants(uint64_t reward) const {
    static const std::vector<Grant> none;
    const auto it = rewards_.find(reward);
    return it == rewards_.end() ? none : it->second;
}

const NodeBoonMod* MayorNodeRewardCatalog::mod(uint64_t mod) const {
    const auto it = mods_.find(mod);
    return it == mods_.end() ? nullptr : &it->second;
}

uint64_t MayorNodeRewardCatalog::war_token(uint64_t reward) const {
    const auto it = war_tokens_.find(reward);
    return it == war_tokens_.end() ? 0 : it->second;
}

std::string MayorNodeRewardCatalog::war_name(uint64_t war) const {
    const auto it = war_names_.find(war);
    return it == war_names_.end() ? std::string{} : it->second;
}

std::vector<uint64_t> MayorNodeRewardCatalog::wars() const {
    std::vector<uint64_t> out;
    for (const auto& [war, name] : war_names_) out.push_back(war);
    return out;
}

}  // namespace aoc::world
