#include "features/wars/data/war_catalog.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <stdexcept>

namespace aoc::wars {
namespace {

uint64_t hex(const nlohmann::json& value) {
    if (!value.is_string()) return 0;
    return std::stoull(value.get<std::string>(), nullptr, 16);
}

}  // namespace

WarCatalog WarCatalog::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) {
        WarCatalog out;
        out.problem_ = "missing";
        return out;
    }
    try {
        return from_json(nlohmann::json::parse(input));
    } catch (const std::exception& error) {
        WarCatalog out;
        out.problem_ = std::string("not read: ") + error.what();
        return out;
    }
}

WarCatalog WarCatalog::from_json(const nlohmann::json& document) {
    WarCatalog out;
    if (!document.is_object() || !document.contains("wars") || !document.contains("phases")) {
        out.problem_ = "not a war table";
        return out;
    }
    if (const auto it = document.find("constants"); it != document.end() && it->is_object()) {
        out.max_charges_ = it->value("max_declaration_charges", 0);
        out.charge_recovery_ = it->value("charge_recovery_seconds", int64_t{0});
    }
    for (const auto& row : document.value("victory_point_tables", nlohmann::json::array()))
        out.kill_values_[hex(row.at("id"))] = row.value("kill_value", 0);
    for (const auto& row : document.at("phases")) {
        WarPhase phase;
        phase.id = hex(row.at("id"));
        phase.name = row.value("name", "");
        phase.display_name = row.value("display_name", "");
        phase.seconds = row.value("duration_seconds", int64_t{0});
        const auto& completion = row.at("completion");
        const auto kind = completion.value("kind", "never");
        if (kind == "elapsed") {
            phase.completion = WarPhase::Completion::Elapsed;
            phase.seconds = completion.value("seconds", phase.seconds);
        } else if (kind == "immediate") {
            phase.completion = WarPhase::Completion::Immediate;
        } else if (kind == "score") {
            phase.completion = WarPhase::Completion::Score;
            phase.points = completion.value("points", 0);
        } else if (kind == "total_points") {
            phase.completion = WarPhase::Completion::TotalPoints;
            phase.points = completion.value("points", 0);
        }
        phase.flagged_against_each_other = row.value("flagged_against_each_other", false);
        phase.flagged_in_relevant_node_zois = row.value("flagged_in_relevant_node_zois", false);
        phase.can_surrender = row.value("can_surrender", false);
        phase.surrender_after_seconds = row.value("surrender_after_seconds", int64_t{0});
        phase.use_parent_victory_points = row.value("use_parent_victory_points", false);
        if (row.contains("victory_points")) phase.victory_points = hex(row.at("victory_points"));
        out.phases_[phase.id] = std::move(phase);
    }
    for (const auto& row : document.at("wars")) {
        WarRecord war;
        war.id = hex(row.at("id"));
        war.name = row.value("name", "");
        war.display_name = row.value("display_name", "");
        war.type = static_cast<WarType>(row.value("type", 0));
        for (const auto& phase : row.value("phases", nlohmann::json::array())) war.phases.push_back(hex(phase));
        if (row.contains("victory_points")) war.victory_points = hex(row.at("victory_points"));
        war.cooldown_seconds = row.value("cooldown_seconds", int64_t{0});
        war.cooldown_on_target = row.value("cooldown_applies_to", "Declaring") == "Target";
        out.wars_[war.id] = std::move(war);
    }
    return out;
}

const WarRecord* WarCatalog::war(uint64_t id) const {
    const auto it = wars_.find(id);
    return it == wars_.end() ? nullptr : &it->second;
}

const WarRecord* WarCatalog::war_named(const std::string& name) const {
    for (const auto& [id, war] : wars_)
        if (war.name == name) return &war;
    return nullptr;
}

const WarPhase* WarCatalog::phase(uint64_t id) const {
    const auto it = phases_.find(id);
    return it == phases_.end() ? nullptr : &it->second;
}

const WarPhase* WarCatalog::phase_of(const WarRecord& war, size_t index) const {
    return index < war.phases.size() ? phase(war.phases[index]) : nullptr;
}

std::map<uint64_t, int64_t> load_zoi_nodes(const std::filesystem::path& path) {
    std::map<uint64_t, int64_t> out;
    std::ifstream input(path);
    if (!input) return out;
    try {
        const auto document = nlohmann::json::parse(input);
        for (const auto& record : document.value("records", nlohmann::json::array())) {
            if (!record.is_object() || !record.contains("city_node_id") || !record.at("city_node_id").is_object()) continue;
            const auto zoi = hex(record.value("guid", nlohmann::json{}));
            const auto node = hex(record.at("city_node_id").value("guid", nlohmann::json{}));
            if (zoi && node) out[zoi] = static_cast<int64_t>(node);
        }
    } catch (const std::exception&) {
        out.clear();
    }
    return out;
}

int WarCatalog::kill_value(const WarRecord& war, const WarPhase& phase) const {
    const auto table = phase.use_parent_victory_points ? war.victory_points : phase.victory_points;
    const auto it = kill_values_.find(table);
    return it == kill_values_.end() ? 0 : it->second;
}

}  // namespace aoc::wars
