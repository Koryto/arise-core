#pragma once
// Production treasure reward bridge. No I/O, population rewards or fallback tables.
#include "items/loot_tables.h"
#include "items/stat_design_loot_context.h"
#include "stats/stat_design_data.h"
#include "world/treasure_maps.h"

#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <string_view>
#include <vector>

namespace aoc::items {

// Named mapping, not a cast of the story enum. Throws for an invalid story rarity.
// client type layout: EItemRarity Common=0 .. Legendary=5.
uint8_t treasure_client_rarity(world::StoryTreasureRarity rarity);

// Formulas, equations, curves, terms and names are StatDesignLootContext's, the
// part a creature's loot evaluates with too, so one reward expression answers the
// same in both (a term nothing binds reads 0). This adds the treasure map's
// rarity, and refuses what a creature's loot lets through: a function that is
// not dice or arithmetic, a wrong argument count, a non-finite number, an
// expression nested deeper than 32. Catalog and RNG must outlive the context.
// Unknown functions, records, recursion and invalid numeric arguments throw
// ExpressionError.
class TreasureLootContext final : public StatDesignLootContext {
public:
    TreasureLootContext(std::mt19937_64& random, world::StoryTreasureRarity rarity,
                        const stats::StatDesignData& expressions);
    float call(std::string_view function, const std::vector<stats::Argument>& arguments) override;

private:
    float evaluate(std::string_view expression) override;
    uint8_t rarity_;
    unsigned depth_ = 0;
};

// Caller supplies ONLY the bound map's rarity-setting roots, authoritative held
// map rarity and injected RNG. Load catalogs once at startup: treasure tables and
// variations are in design/story-quests.json["reward_tables"] (the standalone
// design/reward-tables.json alone does NOT contain these roots). Load StatDesignData
// with stat-definitions, stat-initializers, stat-equations, stat-curves AND
// stat-formulas JSON paths. See docs/treasure-maps.md, "Reward tables at startup".
// All payouts/notes survive conversion. Nonempty notes/currencies/experience are
// a fail-closed result for Stage C, not permission to grant the partial items.
world::TreasureRoll roll_treasure_rewards(
    const RewardTableCatalog& tables, const ItemDefinitionCatalog& definitions,
    std::span<const uint64_t> roots, world::StoryTreasureRarity rarity,
    std::mt19937_64& random, const stats::StatDesignData& expressions);

} // namespace aoc::items
