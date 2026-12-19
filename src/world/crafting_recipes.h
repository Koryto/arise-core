#pragma once
// The recipes of the starting areas' stations (docs/crafting.md, sections 2.2,
// 3.1 and C2): what a 943 at one of them may ask for, what it takes and what
// it makes.
//
// `design generator` writes
// `design/crafting-station-recipes.json` from the recipes verifier's strict CacheDB
// parse (design generator). Read here:
//
//  * the 20 station definitions (t76) of design/crafting-stations.json, each
//    with its recipe lists (t74) and their predicates -- the client lists a
//    station's recipes itself from the same records, the server sends none;
//  * the 629 distinct recipes (t73): certification, Learnable, predicates
//    (Biome, NodeLevel, Node), FastCraft or timed job, base duration,
//    destination, the fee before tax, the primary reagents (the server picks
//    their stacks; a 943 does not name them), the general costs (an item, or
//    tags an item must carry, with a minimum rarity), the outputs and their
//    selection (All, PureRandom, PerElementWeightedRandom), the t99
//    distribution table of a processing byproduct, and the XP the xp lane
//    read for C4;
//  * each item's RecipeFilterTags that a tag cost asks (`item_filter_tags`):
//    a tag cost counts an item whose ItemTypeTags or these carry its tags --
//    the construction crates' "Artisanship.Processing.<Profession>" costs
//    are carried here alone (docs/crafting.md "Construction crates as
//    built").
//
// Every rarity is EItemRarity: 0 Common, 1 Uncommon, 2 Rare, 3 Heroic, 4
// Epic, 5 Legendary, 6 Artifact.
#include "features/crafting/data/recipe_distribution_json.h"
#include "world/trade_catalog.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// A recipe's or a recipe list's condition on where it is crafted (t74/t73
/// predicates). `hidden`: the client hides what fails it rather than greying
/// it out.
struct RecipePredicate {
    std::string type;                 // Biome, NodeLevel, Node, BuildingModification, ...
    std::vector<uint64_t> nodes;      // Node: the nodes it may be crafted at
    std::vector<std::string> biomes;  // Biome: Riverlands, TabletopMountains, Highlands
    std::string node_level;           // NodeLevel: the least level (Village, Encampment)
    bool hidden = false;
};

/// A primary reagent: an item the server picks the stacks of, at least this
/// rarity.
struct RecipeReagent {
    uint64_t item = 0;                // 0: CacheDB names no item (five Learnable scrolls)
    std::string name;
    uint32_t count = 0;
    uint8_t rarity = 0;
};

/// A general cost: a named item, or any item carrying every one of `tags`
/// (a child tag counts as its parent), at least `min_rarity`. The 943 names
/// the stacks the player chose for it.
struct RecipeGeneralCost {
    uint64_t item = 0;                // 0: a tag cost
    std::string name;
    std::vector<std::string> tags;
    uint32_t count = 0;
    uint8_t min_rarity = 0;
    bool by_tags() const { return item == 0; }
};

struct RecipeOutput {
    uint64_t item = 0;
    std::string name;
    uint32_t count = 1;
    std::string selection;            // All, PureRandom, PerElementWeightedRandom
    std::string reward_group;         // reward-table path and container; rolled independently
    uint32_t reward_index = 0;        // items in the same FRewardDef are granted together
    std::optional<uint32_t> weight;   // WeightsPerReward, for PerElementWeightedRandom
    int32_t number_to_select = 0;     // CacheDB's 0 default and 1 both select one
};

// RecipeDistribution, the t99 table a processing recipe rolls a byproduct
// from, is features/crafting/data/recipe_distribution.h's: the town and plot
// stations' catalog (CraftingRecipeCatalog) reads the same tables.

/// The XP a craft of it is worth (the xp lane, docs/crafting.md C4): the
/// profession's at Common, Uncommon and Rare, the output's slot multiplier
/// (already in those), and the adventuring formula's name.
struct RecipeXp {
    uint64_t leveling_type = 0;
    std::vector<double> profession;
    std::optional<double> slot_multiplier;
    std::string slot_tag;
    std::string adventuring_formula;
};

struct CraftingStationRecipe {
    uint64_t id = 0;
    std::string name;                 // Tailoring_T1_Bag_SimpleRucksack
    bool basic = false;               // not Learnable, Novice, not blacklisted
    bool learnable = false;
    std::string certification;        // Novice, Apprentice
    std::string profession;
    uint64_t profession_id = 0;       // t49
    std::string category;             // Item.Bag, Item.Gear.Weapon.Sword
    std::vector<RecipePredicate> predicates;
    bool fast_craft = true;           // else a processing station's timed job
    double base_duration_s = 0;
    std::string duration_formula;
    std::string destination;          // Inventory; Equipment (the five Novice tools)
    std::string fee_record, fee_tier;
    uint64_t fee_copper = 0;          // a unit's, before tax
    std::vector<RecipeReagent> primary;
    std::vector<RecipeGeneralCost> general;
    std::vector<RecipeOutput> outputs;
    std::optional<RecipeDistribution> distribution;
    std::optional<RecipeXp> xp;

    /// Whether every reagent names its item.
    bool reagents_known() const {
        return std::all_of(primary.begin(), primary.end(), [](const RecipeReagent& r) { return r.item != 0; });
    }
};

struct RecipeList {
    uint64_t id = 0;
    std::string name;
    std::vector<RecipePredicate> predicates;
    std::vector<uint64_t> recipes;
};

/// A station definition's recipes, as the client lists them.
struct RecipeStation {
    uint64_t id = 0;                  // CraftingStationDef::id
    std::string name;
    std::string type;                 // FastCraft, Processing
    std::string max_certification;    // Novice
    std::string recipe_set_name;
    std::vector<RecipeList> lists;
};

/// Certification tiers in order; -1 for a name that is none of them.
inline int certification_rank(std::string_view name) {
    static constexpr std::string_view kTiers[] = {"Novice", "Apprentice", "Journeyman", "Master", "Grandmaster"};
    for (int i = 0; i < 5; ++i)
        if (kTiers[i] == name) return i;
    return -1;
}

/// A settlement's level as a NodeLevel predicate names it; -1 when unknown.
inline int node_level_rank(std::string_view name) {
    static constexpr std::string_view kLevels[] = {"Wilderness", "Expedition", "Encampment", "Village", "Town",
                                                   "City", "Metropolis"};
    for (int i = 0; i < 7; ++i)
        if (kLevels[i] == name) return i;
    return -1;
}

class CraftingRecipes {
public:
    static CraftingRecipes from_json(const nlohmann::json& document) {
        CraftingRecipes catalog;
        if (!document.is_object()) throw std::runtime_error("crafting recipes are a JSON object");
        for (const auto& row : document.value("recipes", nlohmann::json::array())) {
            CraftingStationRecipe recipe;
            recipe.id = id_of(row.at("id"));
            recipe.name = row.at("name").get<std::string>();
            const auto what = recipe.name + ": ";
            recipe.basic = row.value("basic", false);
            recipe.learnable = row.value("learnable", false);
            recipe.certification = row.value("certification", std::string("Novice"));
            if (certification_rank(recipe.certification) < 0)
                throw std::runtime_error(what + "no certification " + recipe.certification);
            recipe.profession = row.value("profession", std::string{});
            recipe.profession_id = optional_id(row, "profession_id");
            recipe.category = row.value("category", std::string{});
            for (const auto& p : row.value("predicates", nlohmann::json::array()))
                recipe.predicates.push_back(predicate(p));
            const auto mode = row.value("mode", std::string("fast_craft"));
            if (mode != "fast_craft" && mode != "timed_job")
                throw std::runtime_error(what + "a mode is fast_craft or timed_job");
            recipe.fast_craft = mode == "fast_craft";
            recipe.base_duration_s = row.value("base_duration_s", 0.0);
            if (!(recipe.base_duration_s >= 0) || recipe.base_duration_s > 86400.0)
                throw std::runtime_error(what + "a base duration is 0 to a day");
            recipe.duration_formula = row.value("duration_formula", std::string{});
            recipe.destination = row.value("destination", std::string("Inventory"));
            if (const auto fee = row.find("fee"); fee != row.end()) {
                recipe.fee_record = fee->value("record", nlohmann::json()).is_string()
                                        ? fee->at("record").get<std::string>() : std::string{};
                recipe.fee_tier = fee->value("tier", std::string("Money"));
                recipe.fee_copper = fee->at("copper").get<uint64_t>();
            }
            for (const auto& c : row.value("primary_costs", nlohmann::json::array())) {
                RecipeReagent reagent;
                reagent.item = optional_id(c, "item");
                reagent.name = c.value("name", nlohmann::json()).is_string() ? c.at("name").get<std::string>()
                                                                             : std::string{};
                reagent.count = c.at("count").get<uint32_t>();
                reagent.rarity = rarity_of(c.value("rarity", 0), what);
                if (!reagent.count) throw std::runtime_error(what + "a reagent takes at least one");
                recipe.primary.push_back(std::move(reagent));
            }
            for (const auto& g : row.value("general_costs", nlohmann::json::array())) {
                RecipeGeneralCost cost;
                cost.item = optional_id(g, "item");
                cost.name = g.value("name", nlohmann::json()).is_string() ? g.at("name").get<std::string>()
                                                                          : std::string{};
                cost.tags = g.value("tags", std::vector<std::string>{});
                cost.count = g.at("count").get<uint32_t>();
                cost.min_rarity = rarity_of(g.value("min_rarity", 0), what);
                if (!cost.count) throw std::runtime_error(what + "a general cost takes at least one");
                if (cost.by_tags() == cost.tags.empty())
                    throw std::runtime_error(what + "a general cost is an item or tags");
                recipe.general.push_back(std::move(cost));
            }
            for (const auto& o : row.value("outputs", nlohmann::json::array())) {
                RecipeOutput output;
                output.item = id_of(o.at("item"));
                output.name = o.value("name", std::string{});
                output.count = o.value("count", 1u);
                output.selection = o.value("selection", std::string("All"));
                output.reward_group = o.value("reward_group", std::string{});
                output.reward_index = o.value("reward_index", 0u);
                if (const auto w = o.find("weight"); w != o.end() && !w->is_null()) {
                    if (!w->is_number_integer() || w->get<int64_t>() < 0 || w->get<int64_t>() > UINT32_MAX)
                        throw std::runtime_error(what + "a reward weight is a nonnegative integer");
                    output.weight = w->get<uint32_t>();
                }
                output.number_to_select = o.value("number_to_select", 0);
                if (!output.count) throw std::runtime_error(what + "an output makes at least one");
                if (output.selection != "All" && output.selection != "PureRandom" &&
                    output.selection != "PerElementWeightedRandom")
                    throw std::runtime_error(what + "no output selection " + output.selection);
                if (output.selection != "All" && output.number_to_select != 0 && output.number_to_select != 1)
                    throw std::runtime_error(what + "only one random reward is supported");
                if (output.selection == "PerElementWeightedRandom" && !output.weight)
                    throw std::runtime_error(what + "a weighted reward names its weight");
                recipe.outputs.push_back(std::move(output));
            }
            if (recipe.outputs.empty()) throw std::runtime_error(what + "a recipe makes something");
            if (const auto d = row.find("distribution"); d != row.end() && !d->is_null())
                recipe.distribution = recipe_distribution_from_json(*d, what);
            if (const auto x = row.find("xp"); x != row.end() && !x->is_null()) {
                RecipeXp xp;
                xp.leveling_type = optional_id(*x, "leveling_type");
                xp.profession = x->value("profession", std::vector<double>{});
                if (const auto m = x->find("slot_multiplier"); m != x->end() && m->is_number())
                    xp.slot_multiplier = m->get<double>();
                xp.slot_tag = x->value("slot_tag", nlohmann::json()).is_string() ? x->at("slot_tag").get<std::string>()
                                                                                 : std::string{};
                xp.adventuring_formula = x->value("adventuring_formula", nlohmann::json()).is_string()
                                             ? x->at("adventuring_formula").get<std::string>() : std::string{};
                recipe.xp = std::move(xp);
            }
            if (catalog.index_.contains(recipe.id)) throw std::runtime_error(what + "a recipe is listed once");
            catalog.index_[recipe.id] = catalog.recipes_.size();
            catalog.recipes_.push_back(std::move(recipe));
        }
        for (const auto& row : document.value("definitions", nlohmann::json::array())) {
            RecipeStation station;
            station.id = id_of(row.at("id"));
            station.name = row.at("name").get<std::string>();
            station.type = row.value("type", std::string{});
            station.max_certification = row.value("max_certification", nlohmann::json()).is_string()
                                            ? row.at("max_certification").get<std::string>() : std::string{};
            station.recipe_set_name = row.value("recipe_set_name", std::string{});
            for (const auto& l : row.value("lists", nlohmann::json::array())) {
                RecipeList list;
                list.id = id_of(l.at("id"));
                list.name = l.value("name", std::string{});
                for (const auto& p : l.value("predicates", nlohmann::json::array()))
                    list.predicates.push_back(predicate(p));
                for (const auto& r : l.value("recipes", nlohmann::json::array())) {
                    const auto id = id_of(r);
                    if (!catalog.recipe(id))
                        throw std::runtime_error(station.name + "'s list " + list.name + " names a recipe not listed: " +
                                                 r.get<std::string>());
                    list.recipes.push_back(id);
                }
                station.lists.push_back(std::move(list));
            }
            if (catalog.station(station.id)) throw std::runtime_error(station.name + ": a definition is listed once");
            catalog.stations_.push_back(std::move(station));
        }
        // Each item's RecipeFilterTags a tag cost asks (CacheDB, verify-
        // recipes/v20_recipe_filter_tags.py): what a tag cost counts besides
        // the item's ItemTypeTags.
        if (const auto it = document.find("item_filter_tags"); it != document.end() && it->is_object())
            for (const auto& [item, tags] : it->items()) {
                auto& kept = catalog.filter_tags_[trade_record_id(item)];
                for (const auto& tag : tags) kept.push_back(tag.get<std::string>());
            }
        return catalog;
    }

    /// An absent file is an empty catalog: no profession station crafts, and
    /// the server says so.
    static CraftingRecipes load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return recipes_.empty(); }
    const std::vector<CraftingStationRecipe>& recipes() const { return recipes_; }
    const std::vector<RecipeStation>& stations() const { return stations_; }

    const CraftingStationRecipe* recipe(uint64_t id) const {
        const auto it = index_.find(id);
        return it == index_.end() ? nullptr : &recipes_[it->second];
    }
    const RecipeStation* station(uint64_t definition) const {
        for (const auto& each : stations_)
            if (each.id == definition) return &each;
        return nullptr;
    }
    /// The list of `definition` that holds `recipe`; nothing when none does.
    const RecipeList* list_holding(uint64_t definition, uint64_t recipe) const {
        const auto* at = station(definition);
        if (!at) return nullptr;
        for (const auto& list : at->lists)
            if (std::find(list.recipes.begin(), list.recipes.end(), recipe) != list.recipes.end()) return &list;
        return nullptr;
    }
    /// The leveling type a profession's XP goes to (docs/crafting.md C4): a
    /// processing job's XpRoll names the profession (t49), the grant needs
    /// its LevelingTypeDef -- the one its recipes' XP names (t49's
    /// LevelTypeId, verify-xp/r2/h1_t49.json). 0 when no recipe says.
    uint64_t leveling_type_of(uint64_t profession_id) const {
        if (!profession_id) return 0;
        for (const auto& each : recipes_)
            if (each.profession_id == profession_id && each.xp && each.xp->leveling_type) return each.xp->leveling_type;
        return 0;
    }
    /// An item's RecipeFilterTags that some recipe's tag cost asks
    /// ("Artisanship.Processing.Metalworking" on Tendonite Fragments, whose
    /// ItemTypeTags do not carry it); nothing for an item that carries none.
    const std::vector<std::string>* filter_tags(uint64_t item) const {
        const auto it = filter_tags_.find(item);
        return it == filter_tags_.end() ? nullptr : &it->second;
    }
    size_t filter_tagged_items() const { return filter_tags_.size(); }

    /// Every recipe `definition` lists, once each, in list order.
    std::vector<const CraftingStationRecipe*> recipes_of(uint64_t definition) const {
        std::vector<const CraftingStationRecipe*> out;
        std::set<uint64_t> seen;
        if (const auto* at = station(definition))
            for (const auto& list : at->lists)
                for (const auto id : list.recipes)
                    if (seen.insert(id).second) out.push_back(recipe(id));
        return out;
    }

    /// The recipes a game master names: "0x5429e9331a0d015e", a name whole
    /// (case and punctuation aside), else every name the words are part of.
    std::vector<const CraftingStationRecipe*> named(std::string_view text) const {
        return named_among(
            recipes_, text, [](const CraftingStationRecipe& each) -> const std::string& { return each.name; },
            [this](uint64_t id) { return recipe(id); });
    }

    /// The one rule for a recipe name a game master types, over any set of recipes: `named` asks it of the profession stations' recipes and
    /// pack_recipes_named (features/commodity_crates/data/pack_recipe_names.h) of a node's crate recipes, so `!giverecipe` reads one text the same way
    /// for both. `recipes` holds the recipes in the order the answers come in (a container, or a view of one: the answers point into it), `name_of`
    /// gives a recipe's name and `by_id` the recipe an id names, or nothing. Nothing for a text with no letter or digit in it (`key`). A text that
    /// begins "0x" is an id, and only an id: nothing when it is malformed, 0 or no recipe's. Any other text is matched on its letters and digits alone:
    /// a name equal to it is the only answer, else every name that holds it.
    template <class Recipes, class NameOf, class ById>
    static auto named_among(Recipes&& recipes, std::string_view text, NameOf name_of, ById by_id)
        -> std::vector<std::invoke_result_t<ById, uint64_t>> {
        using Found = std::invoke_result_t<ById, uint64_t>;
        std::vector<Found> out;
        const auto word = key(text);
        if (word.empty()) return out;
        if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
            try {
                if (const auto* found = by_id(trade_record_id(std::string(text)))) out.push_back(found);
            } catch (const std::exception&) {}
            return out;
        }
        for (const auto& each : recipes)
            if (key(name_of(each)) == word) return {&each};
        for (const auto& each : recipes)
            if (key(name_of(each)).find(word) != std::string::npos) out.push_back(&each);
        return out;
    }

    /// Lower case, letters and digits only: how names are matched.
    static std::string key(std::string_view text) {
        std::string out;
        for (const char c : text)
            if (std::isalnum(static_cast<unsigned char>(c)))
                out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        return out;
    }

private:
    static uint64_t id_of(const nlohmann::json& value) { return trade_record_id(value.get<std::string>()); }
    static uint64_t optional_id(const nlohmann::json& row, const char* name) {
        const auto it = row.find(name);
        return it == row.end() || it->is_null() ? 0 : id_of(*it);
    }
    static uint8_t rarity_of(int value, const std::string& what) {
        if (value < 0 || value > 6) throw std::runtime_error(what + "a rarity is 0 to 6");
        return static_cast<uint8_t>(value);
    }
    static RecipePredicate predicate(const nlohmann::json& row) {
        RecipePredicate p;
        p.type = row.at("type").get<std::string>();
        p.hidden = row.value("hidden", false);
        for (const auto& node : row.value("nodes", nlohmann::json::array())) p.nodes.push_back(id_of(node));
        p.biomes = row.value("biomes", std::vector<std::string>{});
        p.node_level = row.value("node_level", std::string{});
        if (p.type == "NodeLevel" && node_level_rank(p.node_level) < 0)
            throw std::runtime_error("no node level " + p.node_level);
        return p;
    }

    std::vector<CraftingStationRecipe> recipes_;
    std::map<uint64_t, size_t> index_;
    std::vector<RecipeStation> stations_;
    std::map<uint64_t, std::vector<std::string>> filter_tags_;
};

}  // namespace aoc::world
