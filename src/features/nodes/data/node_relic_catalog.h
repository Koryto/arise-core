#pragma once
// design/node-relics.json: CacheDB's FRelicRecord (t248) resolved through
// ActiveNodeModificationsIds / PassiveNodeModificationsIds (t213
// FNodeModificationRecord) -> EffectsIds (t209 FNodeEffectRecord.ZOIEffects) ->
// t4 FEffectRecord, plus CraftingRecipeSetsIds (t75 FCraftingRecipeSetRecord).
#include "features/commissions/data/mayor_node_reward_catalog.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::world {

struct NodeRelicMod {
    uint64_t mod = 0;
    std::string name;
    std::string display_name;
    int32_t node_essence = 0;
    int32_t active_relic_slots = 0;
    int32_t commission_slots = 0;
    float maintenance_cost_reduction = 0.0f;
    std::vector<uint64_t> crafting_recipe_sets;
    std::vector<NodeBoonEffect> effects;
};

struct NodeRelicDef {
    uint64_t relic_id = 0;
    std::string name;
    std::string display_name;
    std::string rarity;
    int32_t quantity_limit = 0;
    uint8_t node_essence_cost = 0;
    bool can_be_looted = true;
    int32_t shard_quantity = 0;
    uint64_t item_id = 0;
    std::string item_name;
    std::vector<NodeRelicMod> active_mods;
    std::vector<NodeRelicMod> passive_mods;
};

using NodeRelicDefinition = NodeRelicDef;

struct NodeRelicDefaults {
    int32_t min_node_level = 3;
    uint8_t base_max_node_essence = 70;
    uint8_t base_active_relic_slots = 3;
    uint8_t max_active_relic_slots = 0;
    int64_t reactivation_cooldown_s = 0;
    uint64_t construction_house_slot_expansion = 0x5429e86ac7970001ULL;
    uint8_t construction_house_bonus_slots = 1;
};

class NodeRelicCatalog {
public:
    static NodeRelicCatalog load(const std::filesystem::path& path);

    size_t size() const { return relics_.size(); }
    const NodeRelicDefaults& defaults() const { return defaults_; }
    const NodeRelicDef* by_relic_id(uint64_t relic_id) const;
    const NodeRelicDef* by_item_id(uint64_t item_id) const;
    const NodeRelicDef* by_name(const std::string& name) const;
    const std::unordered_map<uint64_t, NodeRelicDef>& relics() const { return relics_; }
    const std::unordered_map<uint64_t, NodeRelicDef>& all() const { return relics_; }

private:
    NodeRelicDefaults defaults_{};
    std::unordered_map<uint64_t, NodeRelicDef> relics_;
    std::unordered_map<uint64_t, uint64_t> relic_by_item_;
    std::unordered_map<std::string, uint64_t> relic_by_name_;
};

}  // namespace aoc::world

