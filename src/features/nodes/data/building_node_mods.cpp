#include "features/nodes/data/building_node_mods.h"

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
    throw std::runtime_error("building node mods: unknown reputation rank " + name);
}

std::vector<NodeSkillPoints> points(const nlohmann::json& list) {
    std::vector<NodeSkillPoints> out;
    for (const auto& row : list) {
        NodeSkillPoints p{hex(row.at("type")), row.value("type_name", std::string{}), row.at("quantity").get<int32_t>()};
        if (!p.type || p.quantity <= 0) throw std::runtime_error("building node mods: a skill point entry without a type or quantity");
        out.push_back(std::move(p));
    }
    return out;
}

std::map<uint64_t, std::vector<uint64_t>> records(const nlohmann::json& section) {
    std::map<uint64_t, std::vector<uint64_t>> out;
    for (const auto& [id, record] : section.items()) {
        auto& mods = out[std::stoull(id, nullptr, 16)];
        for (const auto& mod : record.at("mods")) mods.push_back(hex(mod));
    }
    return out;
}

}  // namespace

BuildingNodeModCatalog BuildingNodeModCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    return from_json(nlohmann::json::parse(file));
}

BuildingNodeModCatalog BuildingNodeModCatalog::from_json(const nlohmann::json& document) {
    BuildingNodeModCatalog catalog;
    catalog.buildings_ = records(document.at("buildings"));
    catalog.expansions_ = records(document.at("expansions"));
    if (const auto income = document.find("passive_income"); income != document.end()) {
        const auto seconds = income->at("NodePassiveIncomeTimeInterval").get<double>();
        if (!(seconds > 0)) throw std::runtime_error("building node mods: NodePassiveIncomeTimeInterval must be above 0");
        catalog.passive_income_seconds_ = seconds;
    }
    for (const auto& [id, row] : document.at("mods").items()) {
        BuildingNodeMod mod;
        mod.mod = std::stoull(id, nullptr, 16);
        mod.name = row.at("name").get<std::string>();
        mod.skill_points = points(row.value("skill_points", nlohmann::json::array()));
        for (const auto& gift : row.value("commodities", nlohmann::json::array())) {
            NodeCommodityGift g{hex(gift.at("commodity_def")), gift.value("name", std::string{}), gift.at("quantity").get<int32_t>()};
            if (!g.commodity_def || g.quantity <= 0) throw std::runtime_error("building node mods: " + id + " gives a commodity without a quantity");
            mod.commodities.push_back(std::move(g));
        }
        for (const auto& effect : row.value("effects", nlohmann::json::array())) {
            NodeBoonEffect e;
            e.effect = hex(effect.at("effect"));
            e.effect_name = effect.at("effect_name").get<std::string>();
            const auto& classes = effect.at("classifications");
            e.characters = std::find(classes.begin(), classes.end(), "Character") != classes.end();
            e.citizen_only = effect.at("citizen_only").get<bool>();
            e.min_rank = rank(effect.at("min_rank").get<std::string>());
            e.global = effect.at("global").get<bool>();
            e.global_min_rank = rank(effect.at("global_min_rank").get<std::string>());
            mod.effects.push_back(std::move(e));
        }
        catalog.mods_.emplace(mod.mod, std::move(mod));
    }
    // Held by name: items() of value()'s temporary would outlive it in the range-for and read freed memory.
    const auto costs = document.value("rank_point_costs", nlohmann::json::object());
    for (const auto& [id, row] : costs.items())
        catalog.rank_costs_[std::stoull(id, nullptr, 16)] = points(row.at("skill_points"));
    for (const auto* section : {&catalog.buildings_, &catalog.expansions_})
        for (const auto& [record, mods] : *section)
            for (const auto mod : mods)
                if (!catalog.mods_.count(mod)) throw std::runtime_error("building node mods: a record names a mod the file does not hold");
    return catalog;
}

const std::vector<uint64_t>& BuildingNodeModCatalog::building_mods(uint64_t building) const {
    static const std::vector<uint64_t> none;
    const auto it = buildings_.find(building);
    return it == buildings_.end() ? none : it->second;
}

const std::vector<uint64_t>& BuildingNodeModCatalog::expansion_mods(uint64_t expansion) const {
    static const std::vector<uint64_t> none;
    const auto it = expansions_.find(expansion);
    return it == expansions_.end() ? none : it->second;
}

const BuildingNodeMod* BuildingNodeModCatalog::mod(uint64_t mod) const {
    const auto it = mods_.find(mod);
    return it == mods_.end() ? nullptr : &it->second;
}

const std::vector<NodeSkillPoints>& BuildingNodeModCatalog::rank_cost(uint64_t rank) const {
    static const std::vector<NodeSkillPoints> none;
    const auto it = rank_costs_.find(rank);
    return it == rank_costs_.end() ? none : it->second;
}

}  // namespace aoc::world
