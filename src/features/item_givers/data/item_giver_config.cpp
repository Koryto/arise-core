#include "features/item_givers/data/item_giver_config.h"

#include "stats/stat_sheet.h"

#include <fstream>
#include <stdexcept>
#include <system_error>

#include <spdlog/spdlog.h>

namespace aoc::item_givers {

namespace {

uint64_t record_id(const nlohmann::json& value, const std::string& what) {
    try {
        const auto text = value.get<std::string>();
        size_t used = 0;
        const uint64_t id = std::stoull(text, &used, 0);
        if (used != text.size() || id == 0) throw std::invalid_argument("not a record id");
        return id;
    } catch (const std::exception&) {
        throw std::invalid_argument(what + ": not a record id");
    }
}

}  // namespace

ItemGiverConfig ItemGiverConfig::parse(const nlohmann::json& document) {
    ItemGiverConfig config;
    const auto& givers = document.at("givers");
    if (!givers.is_object()) throw std::invalid_argument("givers: not an object");
    for (auto it = givers.begin(); it != givers.end(); ++it) {
        GiverKind kind;
        kind.label = it.key();
        if (kind.label.empty() || kind.label.find(';') != std::string::npos)
            throw std::invalid_argument("a giver whose label is empty or holds ';'");
        if (config.find(kind.label)) throw std::invalid_argument(kind.label + ": listed twice");
        const auto& row = it.value();
        try {
            kind.npc_name = row.at("npc_name").get<std::string>();
            kind.template_key = row.at("template").get<std::string>();
        } catch (const std::exception& ex) {
            throw std::invalid_argument(kind.label + ": " + ex.what());
        }
        if (kind.npc_name.empty() || kind.template_key.empty()) throw std::invalid_argument(kind.label + ": an empty name or template");
        // A kind has EITHER a store (`vendor_def`) OR the dialogue that hands its item over (the three dialogue fields).
        const bool dialogue = row.contains("dialogue_root") || row.contains("dialogue_node") || row.contains("claim_choice");
        if (row.contains("vendor_def") == dialogue)
            throw std::invalid_argument(kind.label + ": either a vendor_def or dialogue_root, dialogue_node and claim_choice");
        if (row.contains("vendor_def")) {
            kind.vendor_def = record_id(row.at("vendor_def"), kind.label + " vendor_def");
        } else {
            kind.dialogue_root = record_id(row.at("dialogue_root"), kind.label + " dialogue_root");
            kind.dialogue_node = record_id(row.at("dialogue_node"), kind.label + " dialogue_node");
            const auto choice = row.at("claim_choice").get<int64_t>();
            if (choice < 0 || choice > 255) throw std::invalid_argument(kind.label + ": claim_choice is not a choice index");
            kind.claim_choice = static_cast<uint32_t>(choice);
        }
        config.kinds_.push_back(std::move(kind));
    }
    return config;
}

ItemGiverConfig ItemGiverConfig::load(const std::filesystem::path& path) {
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) return {};
    try {
        std::ifstream stream(path);
        if (!stream) return {};
        nlohmann::json document;
        stream >> document;
        auto config = parse(document);
        spdlog::info("[ItemGivers] {} kind(s) of giver read from {}", config.kinds().size(), path.string());
        return config;
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemGivers] cannot read {}: {} -- no giver can be placed", path.string(), ex.what());
        return {};
    }
}

const GiverKind* ItemGiverConfig::find(const std::string& label) const {
    for (const auto& kind : kinds_)
        if (aoc::stats::ci_equals(kind.label, label)) return &kind;
    return nullptr;
}

}  // namespace aoc::item_givers
