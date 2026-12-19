#include "features/nodes/data/buy_order_catalog.h"

#include "items/biome.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cfloat>
#include <fstream>
#include <limits>
#include <stdexcept>

// BuyOrderCatalog::cost is the client's float32 arithmetic (FUN_14658c4c0: cvtdq2ps, subss, divss, mulss, cvttss2si), and a copper
// is what the arithmetic decides. It needs IEEE binary32 evaluated as binary32: an x87 build (FLT_EVAL_METHOD 2), -ffast-math or
// /fp:fast would round a term differently. There is no a * b + c in it, so a fused multiply-add has nothing to fuse.
static_assert(std::numeric_limits<float>::is_iec559, "BuyOrderCatalog::cost needs IEEE 754 binary32");
#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD != 0
#error "BuyOrderCatalog::cost needs float arithmetic evaluated in float (FLT_EVAL_METHOD 0)"
#endif
#if defined(__FAST_MATH__) || defined(_M_FP_FAST)
#error "BuyOrderCatalog::cost needs strict float arithmetic: no -ffast-math, no /fp:fast"
#endif

namespace aoc::world {

namespace {

uint64_t hex(const nlohmann::json& value) { return std::stoull(value.get<std::string>(), nullptr, 16); }

// One slider's share of the cost range, as FUN_14658c4c0 computes it: 0 when the slider's span is 0 (ucomiss,
// protocol notes, :48, :66), else cvttss2si(position / span * R3) (:40, :57, :73). Every step is a float of its
// own, so that no compiler may keep more precision across two of them.
int32_t slider_share(float span, float position, float third) {
    if (span == 0.0f) return 0;
    const float fraction = position / span;
    const float scaled = fraction * third;
    // |scaled| <= R3 <= 2^31 / 3 for a checked order (every slider within its span, buy_orders.cpp calls this after check()), so the
    // cast cannot overflow.
    return static_cast<int32_t>(scaled);
}

}  // namespace

BuyOrderCatalog BuyOrderCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    const auto document = nlohmann::json::parse(file);
    BuyOrderCatalog catalog;
    for (const auto& entry : document.at("commodities")) {
        BuyOrderCommodity commodity;
        commodity.item = hex(entry.at("item"));
        commodity.commodity_def = hex(entry.at("commodity_def"));
        commodity.name = entry.at("name").get<std::string>();
        commodity.category = entry.at("category").get<uint8_t>();
        for (const auto& r : entry.at("recipes")) {
            BuyOrderRecipe recipe;
            recipe.id = hex(r.at("id"));
            recipe.commodity = commodity.item;
            recipe.min_quantity = r.at("min_quantity").get<int32_t>();
            recipe.max_quantity = r.at("max_quantity").get<int32_t>();
            recipe.min_days = r.at("min_days").get<int32_t>();
            recipe.max_days = r.at("max_days").get<int32_t>();
            recipe.min_reward = r.at("min_reward").get<int32_t>();
            recipe.max_reward = r.at("max_reward").get<int32_t>();
            recipe.min_cost = r.at("min_cost").get<int32_t>();
            recipe.max_cost = r.at("max_cost").get<int32_t>();
            recipe.min_limit = r.at("min_limit").get<int32_t>();
            recipe.max_limit = r.at("max_limit").get<int32_t>();
            for (const auto& q : r.at("requirements")) {
                BuyOrderRequirement requirement;
                requirement.quantity = q.at("quantity").get<int32_t>();
                for (const auto& option : q.at("options")) requirement.options.push_back(hex(option));
                if (requirement.options.empty() || requirement.quantity <= 0)
                    throw std::runtime_error("buy orders: a requirement of recipe " + r.at("id").get<std::string>() +
                                             " has no option or no quantity");
                recipe.requirements.push_back(std::move(requirement));
            }
            for (const auto& name : r.at("biomes")) {
                const auto biome = aoc::items::biome_value(name.get<std::string>());
                if (!biome)
                    throw std::runtime_error("buy orders: recipe " + r.at("id").get<std::string>() + " names no EBiomeType " +
                                             name.get<std::string>());
                recipe.biomes.push_back(*biome);
            }
            if (recipe.biomes.empty())
                throw std::runtime_error("buy orders: recipe " + r.at("id").get<std::string>() + " is offered at no biome");
            if (recipe.min_quantity <= 0 || recipe.min_quantity > recipe.max_quantity || recipe.min_days <= 0 ||
                recipe.min_days > recipe.max_days || recipe.min_reward <= 0 || recipe.min_reward > recipe.max_reward ||
                recipe.min_limit <= 0 || recipe.min_limit > recipe.max_limit || recipe.min_cost < 0 ||
                recipe.min_cost > recipe.max_cost || recipe.requirements.empty())
                throw std::runtime_error("buy orders: recipe " + r.at("id").get<std::string>() + " has an empty or inverted range");
            // BuyOrders derives a material's cooldown from the order's row, so every order must outlive it: kept until it expires (migration 192), an
            // order lives min_days x 86400 s, and a recipe that can expire before kBuyOrderMaterialCooldownSeconds would free its materials early.
            if (recipe.min_days * kSecondsPerDay <= kBuyOrderMaterialCooldownSeconds)
                throw std::runtime_error("buy orders: recipe " + r.at("id").get<std::string>() +
                                         " can expire before its materials' cooldown ends");
            auto& listed = catalog.recipes_[recipe.id];
            for (const auto& [at, index] : listed) {
                (void)index;
                if (at == catalog.commodities_.size())
                    throw std::runtime_error("buy orders: recipe " + r.at("id").get<std::string>() + " is listed twice by one commodity");
            }
            listed.emplace_back(catalog.commodities_.size(), commodity.recipes.size());
            commodity.recipes.push_back(std::move(recipe));
        }
        catalog.commodities_.push_back(std::move(commodity));
    }
    return catalog;
}

bool BuyOrderRecipe::offered_at(const std::optional<uint8_t>& biome) const {
    return biome && std::find(biomes.begin(), biomes.end(), *biome) != biomes.end();
}

const BuyOrderRecipe* BuyOrderCatalog::recipe(uint64_t id) const {
    const auto it = recipes_.find(id);
    return it == recipes_.end() ? nullptr : &commodities_[it->second.front().first].recipes[it->second.front().second];
}

const BuyOrderRecipe* BuyOrderCatalog::recipe(uint64_t id, uint64_t commodity) const {
    const auto it = recipes_.find(id);
    if (it == recipes_.end()) return nullptr;
    for (const auto& [at, index] : it->second)
        if (commodities_[at].item == commodity) return &commodities_[at].recipes[index];
    return nullptr;
}

std::string BuyOrderCatalog::check(const BuyOrderRecipe& recipe, const BuyOrderChoice& choice) {
    if (choice.materials.size() != recipe.requirements.size()) return "the recipe takes " + std::to_string(recipe.requirements.size()) + " materials";
    for (size_t i = 0; i < choice.materials.size(); ++i) {
        const auto& requirement = recipe.requirements[i];
        const auto& material = choice.materials[i];
        if (std::find(requirement.options.begin(), requirement.options.end(), material.item) == requirement.options.end())
            return "material " + std::to_string(i) + " is no option of its slot";
        if (material.quantity != requirement.quantity) return "material " + std::to_string(i) + " is not the slot's quantity";
    }
    if (choice.quantity < recipe.min_quantity || choice.quantity > recipe.max_quantity) return "the quantity is outside the recipe's range";
    if (choice.reward < recipe.min_reward || choice.reward > recipe.max_reward) return "the price is outside the recipe's range";
    if (choice.limit < recipe.min_limit || choice.limit > recipe.max_limit) return "the contribution limit is outside the recipe's range";
    if (choice.duration_seconds < recipe.min_days * kSecondsPerDay || choice.duration_seconds > recipe.max_days * kSecondsPerDay)
        return "the duration is outside the recipe's range";
    return {};
}

int64_t BuyOrderCatalog::cost(const BuyOrderRecipe& recipe, int32_t quantity, int32_t reward, int64_t duration_seconds) {
    // FUN_14658c4c0 (protocol notes), the NodeCost the client shows and sends: a third of the cost range, cut in
    // integers first (:10-:20), for each slider.
    const float third = static_cast<float>((static_cast<int64_t>(recipe.max_cost) - recipe.min_cost) / 3);
    const float quantity_lo = static_cast<float>(recipe.min_quantity), quantity_hi = static_cast<float>(recipe.max_quantity);
    const float reward_lo = static_cast<float>(recipe.min_reward), reward_hi = static_cast<float>(recipe.max_reward);
    const float days_lo = static_cast<float>(recipe.min_days), days_hi = static_cast<float>(recipe.max_days);
    // The client's duration slider sends whole days; a duration between two of them is priced at the whole days below it.
    const float days = static_cast<float>(duration_seconds / kSecondsPerDay);
    const int32_t from_quantity = slider_share(quantity_hi - quantity_lo, static_cast<float>(quantity) - quantity_lo, third);
    const int32_t from_reward = slider_share(reward_hi - reward_lo, static_cast<float>(reward) - reward_lo, third);
    const int32_t from_days = slider_share(days_hi - days_lo, days_hi - days, third);  // the duration counts down from the longest
    const int64_t sum = static_cast<int64_t>(recipe.min_cost) + from_days + from_reward + from_quantity;
    return std::max<int64_t>(recipe.min_cost, std::min<int64_t>(sum, recipe.max_cost));  // :80-:83
}

}  // namespace aoc::world
