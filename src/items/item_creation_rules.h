#pragma once
#include "items/inventory.h"
#include "items/item_definition_catalog.h"
#include <cmath>

namespace aoc::items {
// Explicit creation policy for a new, fully repaired durable item: its
// durability is the MaxDurability its quality gives it
// (ItemDefinitionCatalog::stat_value). A missing or non-positive value is
// never silently replaced by zero or a guessed percentage.
class ItemCreationRules {
public:
    explicit ItemCreationRules(const ItemDefinitionCatalog& definitions):definitions_(definitions) {}
    const ItemDefinitionCatalog& definitions() const { return definitions_; }
    static constexpr uint64_t kMaxDurability=0x5429e45906750000ULL;
    ItemCreationState fully_repaired(uint64_t item_id,uint64_t creation_time,std::optional<uint32_t> quality=std::nullopt) const;
    // Items whose definition carries no MaxDurability stat at all (the Bard
    // head and the resource bag among the starters) have nothing to repair:
    // they are created at their quality with durability 0. This is an
    // explicit policy for that case only.
    ItemCreationState non_durable(uint64_t item_id,uint64_t creation_time,std::optional<uint32_t> quality=std::nullopt) const;
    // The creation policy for any catalog item at its default quality or the
    // one requested (GM grants), or nullopt when none applies.
    std::optional<ItemCreationState> create(uint64_t item_id,uint64_t creation_time,std::optional<uint32_t> quality=std::nullopt) const;
private:
    const ItemDefinitionCatalog& definitions_;
};
}
