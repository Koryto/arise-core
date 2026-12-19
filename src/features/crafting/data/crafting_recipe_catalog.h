#pragma once
// The crafting recipes of design/crafting-recipes.json (docs/crafting-wire.md,
// "Recipe export"; design generator). Ids are the file's hex
// strings. What the file does not resolve stays visible here as an absent
// value (a non-integer formula), never as a zero.
#include "features/crafting/data/recipe_distribution.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

struct CraftingCost {
    enum class Kind { Fixed, General, Tag };
    Kind kind = Kind::Fixed;
    uint64_t item = 0;          // 0 for a tag cost
    std::vector<std::string> tags;  // a tag cost: every tag an item's ItemTypeTags must carry ("Item.Resource.Processed.Timber")
    uint32_t quantity = 0;
    bool consume = true;
    uint8_t min_rarity = 0;     // general costs
    uint8_t rarity = 0;         // fixed costs: the rarity the cost names, FCraftingPrimaryResourceCost::Rarity at +0x40 (client type layout); 0 for the others
};

struct CraftingCurrencyCost {
    uint64_t tier = 0;                    // the Money tier record ClientShowCurrencyCallout names
    int64_t base = 0;
    std::string formula;
    std::optional<int64_t> value;         // the formula when it is a plain integer
};

/// One XP entry of the recipe's reward sub-tables (docs/crafting-wire.md, "XP").
struct CraftingXp {
    uint32_t type = 0;              // world::kExperienceContextProfession (4) or ...Adventuring (1), as gathering's xp
    uint64_t leveling_type = 0;     // type 4: the LevelingType the amount goes to
    std::string formula;            // EvalFormula(...) text, evaluated on the crafter's stat sheet
};

struct CraftingRecipe {
    uint64_t id = 0;
    std::string name;
    struct Output {
        uint64_t item = 0;
        std::optional<uint32_t> quantity;  // absent: a formula, not a plain integer; an empty export value is 1
        std::string selection = "All";
        std::string reward_group;
        uint32_t reward_index = 0;
        std::optional<uint32_t> weight;
        int32_t number_to_select = 0;
    };
    std::vector<Output> outputs;
    /// The t99 byproduct table a processing job rolls a unit (ProcessingJobs::queue_job, roll_recipe_distribution):
    /// the 24 Crush and StoneFragments recipes of T1 to T3 at CL439850, laid on the export from the strict CacheDB
    /// parse (design generator, make_recipe_distributions.py). None for the rest.
    std::optional<RecipeDistribution> distribution;
    std::vector<CraftingCost> costs;
    std::optional<CraftingCurrencyCost> currency;
    bool has_standard_currency_cost = false;  // FCraftingRecipeDefRecordBase.StandardCurrencyCost (processing recipes: 737, none with a currency_cost)
    std::optional<int64_t> standard_currency;  // ... when its formula is a plain integer
    uint32_t duration_ms = 0;
    /// DurationFormula: `GetCraftingRecipeBaseDuration() * EvalFormula(<Artisan_Processing_<Prof>_Time>)` on the 815
    /// that carry one, empty on the rest. A processing job multiplies its base by that formula on the crafter's sheet
    /// (world/artisan_rating.h processing_speed, ProcessingJobs::queue_job).
    std::string duration_formula;
    uint64_t profession = 0;
    std::vector<CraftingXp> xp;
    int certification_tier = 0;   // GetSourceCertificationTier() of the XP formulas
};

/// One server-owned substitute for a retail null-item general cost slot (config/recipe-cost-patches.json).
struct GeneralCostPatch {
    std::string name;           // recipe name for error messages
    uint64_t recipe_id = 0;     // CraftingRecipe::id
    uint32_t general_slot = 0;  // 0-based index among the recipe's CraftingCost::Kind::General entries
    uint64_t item_id = 0;       // substitute item record id (nonzero)
    uint32_t quantity = 0;      // expected retail quantity at general_slot
};

class CraftingRecipeCatalog {
public:
    static CraftingRecipeCatalog load(const std::string& path);
    /// Applies server-owned substitutions for retail general costs whose export left item == 0 (null).
    /// Validates every patch before mutating any recipe (all-or-nothing) and throws std::runtime_error on any
    /// mismatch: missing recipe, out-of-range general_slot, non-null or tag-bearing retail slot, quantity mismatch,
    /// zero item_id, or duplicate (recipe_id, general_slot). Returns the number of patched slots.
    size_t apply_general_cost_patches(const std::vector<GeneralCostPatch>& patches);
    const CraftingRecipe* find(uint64_t recipe) const;
    size_t size() const { return recipes_.size(); }
    /// The recipes `text` names, for a game master's `!giverecipe` at a town's or plot's bench (net/game_server/crafting_stations.inl), by
    /// the one rule `!giverecipe` reads a name with (world/crafting_recipes.h CraftingRecipes::named_among): "0x5429e8935fc2064c" is the
    /// recipe with that id (nothing for an id that is malformed, 0 or no recipe's); any other text is matched on its letters and digits
    /// alone, a name equal to it the only answer, else every name that holds it, in id order. Nothing for a text with no letter or digit.
    std::vector<const CraftingRecipe*> named(std::string_view text) const;
    /// The leveling type `recipe`'s profession levels: its profession XP entry's, else the one the other recipes of
    /// its profession name -- 1:1 (FCharacterProfessionsRecordBase.LevelTypeId, design generator/
    /// h1_t49.json), and 8 recipes above Novice (Weaponsmithing_T5_Tool_Pickaxe_0 among them) carry no XP entry.
    /// Nothing when neither names one.
    std::optional<uint64_t> leveling_type_of(const CraftingRecipe& recipe) const;

private:
    std::map<uint64_t, CraftingRecipe> recipes_;
    std::map<uint64_t, uint64_t> leveling_types_;  // profession -> leveling type, from the profession XP entries
};

/// How many jobs may wait at a processing station besides the running one: the `queue_size` of each station
/// definition in design/crafting-station-defs.json (its `name` is the station class's asset name, e.g.
/// ProcessingStation_Metalworking_T2 = 2; docs/crafting-wire.md, "Processing stations").
class StationQueueSizes {
public:
    static StationQueueSizes load(const std::string& path);
    /// The queue size of the definition `class_path` (".../ProcessingStation_X_T1.ProcessingStation_X_T1_C") is the
    /// class of; nothing for a class no definition names.
    std::optional<uint32_t> of(const std::string& class_path) const;
    /// The most one order may make at the definition `class_path` is the class of: the record's
    /// MaximumBatchQuantityFormula (client CraftingStationDef offset 0xD8, `max_batch`; 250 at nearly every processing
    /// station, 25 at AnimalHusbandry, 5 at the FTUE stations). Nothing for a class no definition names or one whose
    /// record has no number there (the FastCraft stations).
    std::optional<uint32_t> max_batch(const std::string& class_path) const;
    size_t size() const { return sizes_.size(); }

private:
    static std::string definition_name(const std::string& class_path);
    std::map<std::string, uint32_t> sizes_;    // definition name -> queue_size
    std::map<std::string, uint32_t> batches_;  // definition name -> max_batch, where the record has one
};

}  // namespace aoc::world
