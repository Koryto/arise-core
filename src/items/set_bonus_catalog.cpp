#include "items/set_bonus_catalog.h"

#include "items/item_definition_catalog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <functional>
#include <stdexcept>

namespace aoc::items {
namespace {

uint8_t rarity_index(const nlohmann::json& value) {
    const auto n = value.get<int>();
    if (n < 0 || n >= kRarityCount) throw std::runtime_error("set bonus rarity is outside EItemRarity");
    return static_cast<uint8_t>(n);
}

}  // namespace

SetBonusCatalog SetBonusCatalog::load(const std::filesystem::path& design_directory) {
    SetBonusCatalog catalog;
    const auto path = design_directory / "set-bonuses.json";
    if (!std::filesystem::exists(path)) return catalog;
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path.string());
    const auto document = nlohmann::json::parse(in);
    for (const auto& record : document.at("sets")) {
        Set set;
        set.id = ItemDefinitionCatalog::hex_id(record.at("id"));
        std::unordered_map<int, Threshold> by_pieces;
        for (const auto& step : record.at("stat_thresholds")) {
            auto& threshold = by_pieces[step.at("pieces").get<int>()];
            threshold.pieces = step.at("pieces").get<int>();
            for (const auto& bonus : step.at("stats")) {
                StatBonus stat;
                stat.stat_id = ItemDefinitionCatalog::hex_id(bonus.at("stat_id"));
                for (const auto& [key, cell] : bonus.at("values").items()) {
                    const auto rarity = rarity_index(nlohmann::json(std::stoi(key)));
                    stat.values[rarity] = cell.get<float>();
                    stat.present[rarity] = true;
                }
                threshold.stats.push_back(std::move(stat));
            }
        }
        for (const auto& step : record.at("effect_thresholds")) {
            auto& threshold = by_pieces[step.at("pieces").get<int>()];
            threshold.pieces = step.at("pieces").get<int>();
            for (const auto& bonus : step.at("effects")) {
                EffectBonus effect;
                effect.effect_id = ItemDefinitionCatalog::hex_id(bonus.at("effect_id"));
                effect.min_rarity = rarity_index(bonus.at("min_rarity"));
                effect.max_rarity = rarity_index(bonus.at("max_rarity"));
                threshold.effects.push_back(std::move(effect));
            }
        }
        for (auto& [pieces, threshold] : by_pieces) {
            (void)pieces;
            uint64_t common_effect_id = 0;
            for (const auto& effect : threshold.effects) {
                if (effect.min_rarity == 0 && effect.effect_id) {
                    common_effect_id = effect.effect_id;
                    break;
                }
            }
            if (common_effect_id) {
                for (const auto& effect : threshold.effects) {
                    if (effect.min_rarity > 0 && effect.effect_id && effect.effect_id != common_effect_id)
                        catalog.common_effect_by_id_.emplace(effect.effect_id, common_effect_id);
                }
            }
            set.thresholds.push_back(std::move(threshold));
        }
        catalog.sets_.emplace(set.id, std::move(set));
    }
    for (const auto& [item_hex, entry] : document.at("membership").items()) {
        const auto item_id = ItemDefinitionCatalog::hex_id(nlohmann::json(item_hex));
        std::vector<uint64_t> sets;
        for (const auto& set_hex : entry.at("sets")) sets.push_back(ItemDefinitionCatalog::hex_id(set_hex));
        catalog.membership_.emplace(item_id, std::move(sets));
    }
    return catalog;
}

SetBonusCatalog::Active SetBonusCatalog::evaluate(const std::vector<Piece>& pieces) const {
    // Every counted piece's rarity, per set.
    std::unordered_map<uint64_t, std::vector<uint8_t>> groups;
    for (const auto& piece : pieces) {
        if (!piece.set_id || piece.rarity >= kRarityCount) continue;
        groups[piece.set_id].push_back(piece.rarity);
    }
    Active active;
    for (auto& [set_id, rarities] : groups) {
        const auto found = sets_.find(set_id);
        if (found == sets_.end()) continue;
        // Best first: a threshold of k pieces reads the k-th of them (the file comment in the header).
        std::sort(rarities.begin(), rarities.end(), std::greater<>());
        const int count = static_cast<int>(rarities.size());
        for (const auto& threshold : found->second.thresholds) {
            if (threshold.pieces < 1 || threshold.pieces > count) continue;
            const uint8_t rarity = tier_rule_ == TierRule::Lowest ? rarities.back() : rarities[threshold.pieces - 1];
            for (const auto& stat : threshold.stats) {
                if (!stat.present[rarity]) continue;
                active.stats.push_back({stat.stat_id, stat.values[rarity]});
            }
            for (const auto& effect : threshold.effects) {
                if (rarity < effect.min_rarity || rarity > effect.max_rarity) continue;
                active.effects.push_back({effect.effect_id});
            }
        }
    }
    return active;
}

std::vector<uint64_t> SetBonusCatalog::sets_for_item(uint64_t item_id) const {
    const auto found = membership_.find(item_id);
    return found == membership_.end() ? std::vector<uint64_t>{} : found->second;
}

uint64_t SetBonusCatalog::common_effect_for(uint64_t effect_id) const {
    const auto found = common_effect_by_id_.find(effect_id);
    return found == common_effect_by_id_.end() ? effect_id : found->second;
}

}  // namespace aoc::items
