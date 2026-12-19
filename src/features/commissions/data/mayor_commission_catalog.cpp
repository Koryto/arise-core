#include "features/commissions/data/mayor_commission_catalog.h"

#include "world/commission_catalog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>

namespace aoc::world {

namespace {

uint64_t hex(const nlohmann::json& value) { return std::stoull(value.get<std::string>(), nullptr, 16); }

}  // namespace

MayorCommissionCatalog MayorCommissionCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    const auto document = nlohmann::json::parse(file);
    MayorCommissionCatalog catalog;

    const auto& purchase = document.at("purchase");
    catalog.terms_.money_cost = purchase.at("money_cost").get<int64_t>();
    catalog.terms_.expiration_seconds = purchase.at("expiration_ms").get<int64_t>() / 1000;
    catalog.terms_.cooldown_seconds = purchase.at("cooldown_ms").get<int64_t>() / 1000;
    catalog.terms_.hand_refresh_seconds = document.at("hand_refresh_seconds").get<int64_t>();
    const auto overrides = document.value("record_overrides", nlohmann::json::object());  // a named copy: items() keeps a reference
    for (const auto& [guid, record] : overrides.items())
        if (record.value("disabled", false)) catalog.disabled_.push_back(std::stoull(guid, nullptr, 16));
    std::sort(catalog.disabled_.begin(), catalog.disabled_.end());

    const auto& reward = document.at("reward");
    for (const auto& item : reward.at("items"))
        catalog.reward_.items.push_back({hex(item.at("item")), item.at("quantity").get<uint32_t>(), item.at("quality").get<uint32_t>()});
    catalog.reward_.node_experience = reward.at("node_experience").get<int32_t>();
    catalog.reward_.guild_experience = reward.at("guild_experience").get<int32_t>();
    for (const auto& entry : reward.at("experience"))
        catalog.reward_.experience.push_back({hex(entry.at("id")), hex(entry.at("type")), entry.at("amount").get<int32_t>()});
    for (const auto& entry : reward.at("sources")) catalog.reward_.sources.push_back({hex(entry.at("id")), hex(entry.at("type"))});

    std::map<std::string, Modification> modifications;
    for (const auto& [guid, record] : document.at("modifications").items()) {
        Modification modification;
        for (const auto& id : record.at("ncs_commission_ids")) modification.ids.push_back(hex(id));
        modification.slots = record.at("commission_slots").get<int32_t>();
        modification.hand_slots = record.at("commission_hand_slots").get<int32_t>();
        modifications[guid] = std::move(modification);
    }
    for (const auto& [guid, record] : document.at("nodes").items())
        for (const auto& [level, guids] : record.at("levels").items())
            for (const auto& mod : guids)
                catalog.nodes_[static_cast<int64_t>(std::stoull(guid, nullptr, 16))][static_cast<uint8_t>(std::stoul(level))].push_back(
                    modifications.at(mod.get<std::string>()));
    if (catalog.terms_.money_cost <= 0 || catalog.terms_.expiration_seconds <= 0 || catalog.terms_.hand_refresh_seconds <= 0)
        throw std::runtime_error("mayor commissions: purchase terms must be positive");
    return catalog;
}

MayorCommissionCatalog MayorCommissionCatalog::load(const std::filesystem::path& path, const CommissionCatalog& records) {
    auto catalog = load(path);
    catalog.rows_ = true;
    // The row's terms are checked where the row is read (CommissionCatalog::from_json: a positive cost and expiration, a
    // cooldown not negative).
    for (const auto& row : records.commissions())
        if (row.mayoral) {
            catalog.record_terms_[row.quest] = {row.mayoral->money_cost, row.mayoral->expiration_seconds,
                                                row.mayoral->cooldown_seconds, catalog.terms_.hand_refresh_seconds};
            if (row.mayoral->node_reward) catalog.record_rewards_[row.quest] = row.mayoral->node_reward;
            catalog.record_counts_[row.quest] = row.mayoral->completion_count;
        }
    return catalog;
}

MayorCommissionTerms MayorCommissionCatalog::terms(uint64_t record) const {
    const auto it = record_terms_.find(record);
    return it == record_terms_.end() ? terms_ : it->second;
}

bool MayorCommissionCatalog::disabled(uint64_t record) const {
    return std::binary_search(disabled_.begin(), disabled_.end(), record);
}

uint64_t MayorCommissionCatalog::node_reward(uint64_t record) const {
    const auto it = record_rewards_.find(record);
    return it == record_rewards_.end() ? 0 : it->second;
}

int32_t MayorCommissionCatalog::completion_count(uint64_t record) const {
    const auto it = record_counts_.find(record);
    return it == record_counts_.end() ? 0 : it->second;
}

MayorCommissionPool MayorCommissionCatalog::pool(int64_t node, uint8_t level) const {
    MayorCommissionPool pool;
    const auto it = nodes_.find(node);
    if (it == nodes_.end()) return pool;
    std::set<uint64_t> ids;
    for (const auto& [at_level, modifications] : it->second) {
        if (at_level > level) break;
        for (const auto& modification : modifications) {
            for (const auto id : modification.ids)
                if (!disabled(id)) ids.insert(id);
            pool.slots += modification.slots;
            pool.hand_slots += modification.hand_slots;
        }
    }
    pool.ids.assign(ids.begin(), ids.end());
    return pool;
}

}  // namespace aoc::world
