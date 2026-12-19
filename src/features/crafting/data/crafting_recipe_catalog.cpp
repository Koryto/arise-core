#include "features/crafting/data/crafting_recipe_catalog.h"

#include "features/crafting/data/recipe_distribution_json.h"
#include "world/crafting_recipes.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <cstdlib>
#include <fstream>
#include <ranges>
#include <set>
#include <stdexcept>
#include <utility>

namespace aoc::world {

namespace {
uint64_t id(const nlohmann::json& text) { return std::stoull(text.get<std::string>(), nullptr, 16); }
std::optional<uint32_t> whole(const std::string& text) {
    if (text.empty()) return std::nullopt;
    char* end = nullptr;
    const auto value = std::strtoll(text.c_str(), &end, 10);
    if (*end || value < 0 || value > INT32_MAX) return std::nullopt;
    return static_cast<uint32_t>(value);
}
// A recipe's profession XP entry's leveling type: type 4 is kExperienceContextProfession (world/gathering/gathering.h).
std::optional<uint64_t> profession_xp(const CraftingRecipe& recipe) {
    for (const auto& xp : recipe.xp)
        if (xp.type == 4 && xp.leveling_type) return xp.leveling_type;
    return std::nullopt;
}

std::string hex_id(uint64_t value) {
    char digits[16];
    const auto written = std::to_chars(digits, digits + sizeof digits, value, 16);
    return "0x" + std::string(digits, written.ptr);
}
}  // namespace

CraftingRecipeCatalog CraftingRecipeCatalog::load(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path);
    const auto document = nlohmann::json::parse(file);
    CraftingRecipeCatalog catalog;
    for (const auto& record : document.at("records")) {
        CraftingRecipe recipe;
        recipe.id = id(record.at("id"));
        recipe.name = record.at("name").get<std::string>();
        for (const auto& out : record.at("outputs")) {
            CraftingRecipe::Output parsed;
            parsed.item = id(out.at("item"));
            // An empty export quantity is 1, as the starting places' recipes read it (docs/crafting.md "Two data readings":
            // the Learnable shirts; here Tailoring_T1..T3 Artisan_Scribe_Shirt and _AnimalHusbandry_Shirt). A formula stays absent.
            const auto quantity = out.at("quantity").get<std::string>();
            parsed.quantity = quantity.empty() ? std::optional<uint32_t>(1) : whole(quantity);
            parsed.selection = out.value("selection", std::string("All"));
            parsed.reward_group = out.value("reward_group", std::string{});
            parsed.reward_index = out.value("reward_index", 0u);
            if (const auto w = out.find("weight"); w != out.end() && !w->is_null()) {
                if (!w->is_number_integer() || w->get<int64_t>() < 0 || w->get<int64_t>() > UINT32_MAX)
                    throw std::runtime_error(recipe.name + ": a reward weight is a nonnegative integer");
                parsed.weight = w->get<uint32_t>();
            }
            parsed.number_to_select = out.value("number_to_select", 0);
            if (parsed.selection != "All" && parsed.selection != "PureRandom" &&
                parsed.selection != "PerElementWeightedRandom")
                throw std::runtime_error(recipe.name + ": no output selection " + parsed.selection);
            if (parsed.selection != "All" && parsed.number_to_select != 0 && parsed.number_to_select != 1)
                throw std::runtime_error(recipe.name + ": only one random reward is supported");
            if (parsed.selection == "PerElementWeightedRandom" && !parsed.weight)
                throw std::runtime_error(recipe.name + ": a weighted reward names its weight");
            recipe.outputs.push_back(std::move(parsed));
        }
        // The byproduct table, read as the starting places' recipes read theirs (world/crafting_recipes.h).
        if (const auto d = record.find("distribution"); d != record.end() && !d->is_null())
            recipe.distribution = recipe_distribution_from_json(*d, recipe.name + ": ");
        for (const auto& cost : record.at("costs")) {
            CraftingCost parsed;
            const auto kind = cost.at("kind").get<std::string>();
            parsed.kind = kind == "fixed" ? CraftingCost::Kind::Fixed
                        : kind == "general" ? CraftingCost::Kind::General : CraftingCost::Kind::Tag;
            if (cost.contains("item") && cost.at("item").is_string()) parsed.item = id(cost.at("item"));
            if (cost.contains("tags"))
                for (const auto& tag : cost.at("tags")) parsed.tags.push_back(tag.get<std::string>());
            parsed.quantity = cost.at("quantity").get<uint32_t>();
            parsed.consume = cost.at("consume").get<bool>();
            if (cost.contains("min_rarity")) parsed.min_rarity = cost.at("min_rarity").get<uint8_t>();
            if (cost.contains("rarity") && cost.at("rarity").is_number()) parsed.rarity = cost.at("rarity").get<uint8_t>();
            recipe.costs.push_back(parsed);
        }
        if (const auto& currency = record.at("currency_cost"); currency.is_object()) {
            CraftingCurrencyCost parsed;
            parsed.tier = id(currency.at("tier"));
            parsed.base = currency.at("base").get<int64_t>();
            parsed.formula = currency.at("formula").get<std::string>();
            if (const auto value = whole(parsed.formula)) parsed.value = *value;
            recipe.currency = parsed;
        }
        const auto standard = record.at("standard_currency_cost").get<std::string>();
        recipe.has_standard_currency_cost = !standard.empty();
        if (const auto value = whole(standard)) recipe.standard_currency = *value;
        recipe.duration_ms = record.at("duration_ms").get<uint32_t>();
        if (const auto formula = record.find("duration_formula"); formula != record.end() && formula->is_string())
            recipe.duration_formula = formula->get<std::string>();
        if (const auto& profession = record.at("profession"); profession.is_string()) recipe.profession = id(profession);
        for (const auto& xp : record.at("xp")) {
            CraftingXp parsed;
            parsed.type = xp.at("type").get<uint32_t>();
            if (xp.contains("leveling_type")) parsed.leveling_type = id(xp.at("leveling_type"));
            parsed.formula = xp.at("formula").get<std::string>();
            recipe.xp.push_back(std::move(parsed));
        }
        if (const auto& tier = record.at("certification_tier"); tier.is_number()) recipe.certification_tier = tier.get<int>();
        if (const auto leveling = profession_xp(recipe)) catalog.leveling_types_.emplace(recipe.profession, *leveling);
        catalog.recipes_.emplace(recipe.id, std::move(recipe));
    }
    return catalog;
}

size_t CraftingRecipeCatalog::apply_general_cost_patches(const std::vector<GeneralCostPatch>& patches) {
    std::vector<std::pair<CraftingCost*, uint64_t>> planned;
    planned.reserve(patches.size());
    std::set<std::pair<uint64_t, uint32_t>> seen;
    for (const auto& patch : patches) {
        const std::string label = patch.name.empty() ? hex_id(patch.recipe_id) : patch.name;
        if (patch.recipe_id == 0) throw std::runtime_error(label + ": recipe_id must be nonzero");
        if (patch.item_id == 0) throw std::runtime_error(label + ": item_id must be nonzero");
        if (patch.quantity == 0) throw std::runtime_error(label + ": quantity must be at least 1");
        if (!seen.emplace(patch.recipe_id, patch.general_slot).second) {
            throw std::runtime_error(label + ": duplicate patch for recipe " + hex_id(patch.recipe_id) +
                                     " general slot " + std::to_string(patch.general_slot));
        }
        const auto found = recipes_.find(patch.recipe_id);
        if (found == recipes_.end()) {
            throw std::runtime_error(label + ": recipe " + hex_id(patch.recipe_id) + " is not in the catalog");
        }
        uint32_t general_index = 0;
        CraftingCost* target = nullptr;
        for (auto& cost : found->second.costs) {
            if (cost.kind != CraftingCost::Kind::General) continue;
            if (general_index == patch.general_slot) {
                target = &cost;
                break;
            }
            ++general_index;
        }
        if (!target) {
            throw std::runtime_error(label + ": general slot " + std::to_string(patch.general_slot) +
                                     " is out of range (recipe has " + std::to_string(general_index) + " general cost(s))");
        }
        if (target->item != 0) {
            throw std::runtime_error(label + ": general slot " + std::to_string(patch.general_slot) +
                                     " already names item " + hex_id(target->item));
        }
        if (!target->tags.empty()) {
            throw std::runtime_error(label + ": general slot " + std::to_string(patch.general_slot) +
                                     " carries tags and is not a null-item slot");
        }
        if (target->quantity != patch.quantity) {
            throw std::runtime_error(label + ": general slot " + std::to_string(patch.general_slot) +
                                     " has quantity " + std::to_string(target->quantity) + ", patch expects " +
                                     std::to_string(patch.quantity));
        }
        planned.emplace_back(target, patch.item_id);
    }
    for (const auto& [cost, item_id] : planned) cost->item = item_id;
    return planned.size();
}

std::optional<uint64_t> CraftingRecipeCatalog::leveling_type_of(const CraftingRecipe& recipe) const {
    if (const auto own = profession_xp(recipe)) return own;
    const auto it = leveling_types_.find(recipe.profession);
    return it == leveling_types_.end() ? std::nullopt : std::optional(it->second);
}

const CraftingRecipe* CraftingRecipeCatalog::find(uint64_t recipe) const {
    const auto it = recipes_.find(recipe);
    return it == recipes_.end() ? nullptr : &it->second;
}

std::vector<const CraftingRecipe*> CraftingRecipeCatalog::named(std::string_view text) const {
    // CraftingRecipes::named_among's rule, as pack_recipes_named (features/commodity_crates/data/pack_recipe_names.cpp) gives it the
    // node crate recipes: here the export's, in id order, named by their name, an id going to `find`.
    return CraftingRecipes::named_among(
        recipes_ | std::views::values, text, [](const CraftingRecipe& recipe) -> const std::string& { return recipe.name; },
        [this](uint64_t recipe) { return find(recipe); });
}

StationQueueSizes StationQueueSizes::load(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path);
    const auto document = nlohmann::json::parse(file);
    StationQueueSizes sizes;
    for (const auto& record : document.at("records")) {
        const auto name = record.at("name").get<std::string>();
        sizes.sizes_[name] = record.at("queue_size").get<uint32_t>();
        if (const auto batch = record.find("max_batch"); batch != record.end() && batch->is_number_unsigned())
            sizes.batches_[name] = batch->get<uint32_t>();
    }
    return sizes;
}

std::string StationQueueSizes::definition_name(const std::string& class_path) {
    const auto slash = class_path.rfind('/');
    const auto start = slash == std::string::npos ? 0 : slash + 1;
    return class_path.substr(start, class_path.find('.', start) - start);
}

std::optional<uint32_t> StationQueueSizes::of(const std::string& class_path) const {
    const auto it = sizes_.find(definition_name(class_path));
    return it == sizes_.end() ? std::nullopt : std::optional(it->second);
}

std::optional<uint32_t> StationQueueSizes::max_batch(const std::string& class_path) const {
    const auto it = batches_.find(definition_name(class_path));
    return it == batches_.end() ? std::nullopt : std::optional(it->second);
}

}  // namespace aoc::world
