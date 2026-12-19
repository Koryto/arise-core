// Holds the bodies moved out of item_creation_rules.h.
// The header's own file comment explains the thing.
#include "items/item_creation_rules.h"

namespace aoc::items {

ItemCreationState ItemCreationRules::fully_repaired(uint64_t item_id,uint64_t creation_time,std::optional<uint32_t> quality) const {
        const auto at=definitions_.canonical_quality(item_id,quality.value_or(definitions_.at(item_id).default_quality));
        const auto maximum=definitions_.stat_value(item_id,kMaxDurability,at);
        if(!maximum || *maximum<=0) throw std::invalid_argument("Item needs an unsupported durability creation policy");
        ItemCreationState result{at,*maximum,creation_time};
        result.validate();return result;
}

ItemCreationState ItemCreationRules::non_durable(uint64_t item_id,uint64_t creation_time,std::optional<uint32_t> quality) const {
        const auto& definition=definitions_.at(item_id);
        if(definition.stats.contains(kMaxDurability))
            throw std::invalid_argument("Item defines durability; use the durable policy");
        ItemCreationState result{definitions_.canonical_quality(item_id,quality.value_or(definition.default_quality)),0,creation_time};
        result.validate();return result;
}

std::optional<ItemCreationState> ItemCreationRules::create(uint64_t item_id,uint64_t creation_time,std::optional<uint32_t> quality) const {
        if(!definitions_.at(item_id).stats.contains(kMaxDurability)) return non_durable(item_id,creation_time,quality);
        try { return fully_repaired(item_id,creation_time,quality); }
        catch(const std::invalid_argument&) { return std::nullopt; }
}

}  // namespace aoc::items
