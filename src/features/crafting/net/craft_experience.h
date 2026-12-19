#pragma once
// What a finished craft pays in experience (docs/crafting-wire.md, "XP"): the amounts, a pure
// evaluation of the recipe's XP formulas on the crafter's stat sheet, and the grant, which
// pays them through the sink. Shared by a station craft (StationCraft) and a processing job
// (ProcessingJobs), which fixes the amounts at queue time and pays them at the claim.
#include "features/crafting/data/crafting_recipe_catalog.h"
#include "items/item_definition_catalog.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class IStationCraftSink;

class CraftExperience {
public:
    /// `leveling_type` 0 is the Adventuring total.
    struct Award {
        uint64_t leveling_type = 0;
        int64_t amount = 0;
    };

    CraftExperience(const aoc::items::ItemDefinitionCatalog& definitions, IStationCraftSink& sink)
        : definitions_(definitions), sink_(sink) {}

    /// The recipe's XP entries evaluated for the crafter, times `quantity`; nothing is paid.
    /// `item` and `quality` are the crafted item the formulas read the rarity and tags of.
    std::vector<Award> amounts(const std::string& client_key, const std::string& character_id,
                               const aoc::world::CraftingRecipe& recipe, uint64_t item,
                               std::optional<uint32_t> quality, int64_t quantity) const;
    /// Pays `awards` through the sink; the log tail (", xp: ...", empty for none).
    std::string grant(const std::string& client_key, const std::vector<Award>& awards) const;

private:
    const aoc::items::ItemDefinitionCatalog& definitions_;
    IStationCraftSink& sink_;
};

}  // namespace aoc::net
