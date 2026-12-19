#pragma once
// What a 943 ServerStartCraft at a profession station takes and makes
// (docs/crafting.md C2): a pure decision over the recipes, the station, the
// place, the request and the player's inventory, so test_recipe_craft can
// hold it to the design data and the captured crafts without a server.
//
// `plan_recipe_craft` refuses with a callout and a reason, checking in this
// order:
//
//  1. the recipe is one of the station definition's lists, and SubRecipeId
//     is 0;
//  2. the recipe's and its list's predicates hold: Biome the place's biome,
//     Node the place's node, NodeLevel nothing above Wilderness (no node has
//     advanced here), anything else (BuildingModification) fails;
//  3. its certification is not above the station's (Novice);
//  4. it is not Learnable, or the character's recipe book holds it
//     (`RecipeCraftRules::known_recipes`, PlayerKnownRecipeIds; config
//     `learnable_recipes` "allow" lets every one through for testing), and CacheDB
//     names every reagent's item; and a recipe that makes a crate (an output
//     whose equip slot is the CargoHold, 53: the construction crates) is
//     refused while one is on the back -- "Only one crate may be carried.",
//     whatever `materials_required` says, as the starter crate's;
//  5. the 943's GeneralResources and TagResources cover the general costs
//     for the units asked: each entry names an item the recipe takes -- a
//     named item, or one whose ItemTypeTags or RecipeFilterTags carry every
//     tag of a tag cost (a child tag counting as its parent; the processing
//     construction crates' "Artisanship.Processing.Metalworking" is carried
//     by RecipeFilterTags alone, as Tendonite Fragments' is) --, at least
//     the cost's rarity, not from the warehouse, as many as the cost takes;
//  6. the bags hold the primary reagents -- which the 943 does not name
//     (design generator): the
//     server picks their stacks -- and the stacks the 943 names;
//  7. the purse covers the fee, when it is checked.
//
// The plan takes the primary reagents first, then the general costs in the
// 943's order, the tag costs last -- the order of retail's Removes
// (fc_236_remove_reagent_briarhold_pkt228 before the partial pkt230). A
// processing output's quality is the ceiling of the mean over the general-cost
// lines of each line's count-weighted curve floor of the bands taken
// (craft_base_quality, retail's protocol-ref); a crafting
// profession's is read off the output's quality curve at the lines' mean
// rarity tier, as the client's craft window shows it (crafted_base_quality):
// 1 for T1 Common inputs under both. A crate is made at quality 0 whatever went
// in: retail's four captured construction crates all were, from quality-1
// wood and quality-6 metal fragments alike (lumber pkt991, Bonfire Trade
// Outpost pkt943/1809/2673). An All output is made; of the PureRandom ones
// one is picked. The first output is the main one: its Add carries the 943's
// transaction.
//
// A FastCraft 943 is one unit whatever its Quantity (docs/crafting.md "C0 as
// built"): `units` is 1, and a 943 naming more than a unit's worth has only
// a unit's taken. A processing job (C3) plans `units` at once.
#include "items/inventory.h"
#include "items/item_definition_catalog.h"
#include "items/item_rarity.h"
#include "items/stack_size_rule.h"
#include "protocol/emit/crafting_codec.h"
#include "protocol/emit/storage_event_replies.h"
#include "world/crafting_catalog.h"
#include "world/crafting_recipes.h"
#include "world/station_craft.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace aoc::world {

/// One stack's share a craft takes, and which cost it pays.
struct RecipeCraftTake {
    enum class Cost { Reagent, General, Tag };
    std::string instance_id;
    uint64_t item = 0;
    uint32_t quantity = 0;
    uint32_t quality = 0;
    Cost cost = Cost::General;
    size_t line = 0;            // the cost's index among the recipe's primary or general costs
};

struct RecipeCraftOutput {
    uint64_t item = 0;
    std::string name;           // the record name
    uint32_t count = 1;
    bool equipment = false;     // destination Equipment: the five Novice tools
    /// A crate: it goes onto the back (equipment slot 53, the CargoHold) or
    /// nowhere, stamped with a CrateGuid and the station's node.
    bool crate = false;
    uint32_t quality = 1;       // the plan's, or kCrateQuality for a crate
};

/// The quality a crafted crate is made at: 0 in all four of retail's
/// construction-crate packs captured, whatever went in.
inline constexpr uint32_t kCrateQuality = 0;

struct RecipeCraftPlan {
    const CraftingStationRecipe* recipe = nullptr;
    uint32_t units = 1;
    std::vector<RecipeCraftTake> takes;
    std::vector<RecipeCraftOutput> outputs;   // the main one first
    uint32_t quality = 1;
    uint64_t fee = 0;                         // all units', after tax, in copper
    /// With the materials not required: what was not taken, and why.
    std::vector<std::string> skipped;
};

struct RecipeCraftRefusal {
    std::string callout;   // what the player is told
    std::string why;       // what the log says
};

using RecipeCraftOutcome = std::variant<RecipeCraftPlan, RecipeCraftRefusal>;

/// What the planner knows of items: an item's rarity band at a quality, its
/// display name, its ItemTypeTags and its RecipeFilterTags (nothing for an
/// unknown item, or none), and whether it is a crate (its equip slots name
/// the CargoHold, 53), and its record (a crafted output's quality curve and stack size; nothing: unknown).
struct RecipeCraftItems {
    RarityOf rarity_of;
    NameOf name_of;
    std::function<const std::vector<std::string>*(uint64_t item)> tags_of;
    std::function<const std::vector<std::string>*(uint64_t item)> filter_tags_of;
    std::function<bool(uint64_t item)> is_crate;
    std::function<const ::aoc::items::ItemDefinition*(uint64_t item)> definition_of;
};

/// The switches and the moment's facts a plan is made under.
struct RecipeCraftRules {
    uint32_t units = 1;
    bool materials_required = true;       // config/crafting.json materials_required
    bool allow_learnable = false;         // learnable_recipes "allow" (a test switch: every Learnable recipe)
    /// The character's recipe book (player.known_recipes): a Learnable recipe it holds is craftable. Nothing: it holds none.
    const std::vector<uint64_t>* known_recipes = nullptr;
    protocol::emit::RuntimeTaxDetails tax;  // the 192's
    std::optional<uint64_t> purse;          // copper held, when the fee is checked
    /// A PureRandom pick: an index below `n`. The first when not set.
    std::function<uint32_t(uint32_t n)> pick;
    /// A fee as the player reads it ("55c"); "<n> copper" when not set.
    std::function<std::string(uint64_t copper)> money;
};

namespace recipe_detail {

// EItemRarity::Artifact is the last material rarity; cCount is a sentinel
// (client type layout).
inline constexpr uint8_t kMaxMaterialRarity = 6;

inline std::string hex(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(value));
    return text;
}

inline const char* rarity_name(uint8_t rarity) {
    return rarity < aoc::items::kRarityNames.size() ? aoc::items::kRarityNames[rarity] : "Artifact";
}

/// "Wood" for "Item.Resource.Raw.Wood": what a player calls a tag cost.
inline std::string tag_word(const std::vector<std::string>& tags) {
    std::string out;
    for (const auto& tag : tags) {
        const auto dot = tag.rfind('.');
        out += (out.empty() ? "" : " ") + (dot == std::string::npos ? tag : tag.substr(dot + 1));
    }
    return out;
}

/// Whether `carried` (an item's ItemTypeTags) has every one of `wanted`, a
/// child tag counting as its parent (UE's MatchesTag).
inline bool carries_all(const std::vector<std::string>* carried, const std::vector<std::string>& wanted) {
    if (!carried) return false;
    for (const auto& tag : wanted)
        if (std::none_of(carried->begin(), carried->end(),
                         [&](const std::string& has) { return items::tag_matches(has, tag); }))
            return false;
    return true;
}

/// The same over an item's two tag containers, ItemTypeTags and
/// RecipeFilterTags: each of `wanted` carried by one or the other.
inline bool carries_all(const std::vector<std::string>* type_tags, const std::vector<std::string>* filter_tags,
                        const std::vector<std::string>& wanted) {
    if (!type_tags && !filter_tags) return false;
    const auto in = [](const std::vector<std::string>* tags, const std::string& tag) {
        return tags && std::any_of(tags->begin(), tags->end(),
                                   [&](const std::string& has) { return items::tag_matches(has, tag); });
    };
    for (const auto& tag : wanted)
        if (!in(type_tags, tag) && !in(filter_tags, tag)) return false;
    return true;
}

/// Whether `items` counts `item` toward a tag cost of `wanted` tags.
inline bool counts_for(const RecipeCraftItems& items, uint64_t item, const std::vector<std::string>& wanted) {
    return carries_all(items.tags_of ? items.tags_of(item) : nullptr,
                       items.filter_tags_of ? items.filter_tags_of(item) : nullptr, wanted);
}

/// Takes `count` of `item` from what is left of the held stacks, at exactly
/// rarity band `rarity`, or at `rarity` or above when `at_least`. Nothing
/// when the player holds less; `left` is as it was then.
inline std::optional<std::vector<RecipeCraftTake>> take(const items::InventorySnapshot& inventory, uint64_t item,
                                                        uint8_t rarity, bool at_least, uint32_t count,
                                                        const RarityOf& rarity_of,
                                                        std::map<std::string, uint32_t>& left) {
    std::vector<RecipeCraftTake> out;
    uint32_t need = count;
    for (const auto* stack : detail::held_stacks(inventory, item)) {
        if (!need) break;
        const auto band = rarity_of(item, detail::quality_of(*stack));
        if (at_least ? band < rarity : band != rarity) continue;
        auto it = left.try_emplace(stack->id, stack->quantity).first;
        if (!it->second) continue;
        const uint32_t n = std::min(need, it->second);
        it->second -= n;
        need -= n;
        RecipeCraftTake taken;
        taken.instance_id = stack->id;
        taken.item = item;
        taken.quantity = n;
        taken.quality = detail::quality_of(*stack);
        out.push_back(std::move(taken));
    }
    if (need) {
        for (const auto& taken : out) left[taken.instance_id] += taken.quantity;
        return std::nullopt;
    }
    return out;
}

/// Why `p` refuses a craft at `place`; nothing when it holds.
inline std::optional<std::string> predicate_fails(const RecipePredicate& p, const CraftingPlace& place) {
    if (p.type == "Biome") {
        if (std::find(p.biomes.begin(), p.biomes.end(), place.biome) != p.biomes.end()) return std::nullopt;
        std::string biomes;
        for (const auto& b : p.biomes) biomes += (biomes.empty() ? "" : "/") + b;
        return "its Biome predicate names " + biomes + "; " + place.display_name + " is " + place.biome;
    }
    if (p.type == "Node") {
        if (std::find(p.nodes.begin(), p.nodes.end(), place.node) != p.nodes.end()) return std::nullopt;
        return "its Node predicate does not name " + place.display_name + "'s node " + hex(place.node);
    }
    if (p.type == "NodeLevel") {
        // No node advances on this server: every place is at Wilderness.
        if (node_level_rank(p.node_level) <= 0) return std::nullopt;
        return "its NodeLevel predicate needs a " + p.node_level + "; " + place.display_name + " is Wilderness";
    }
    return "its " + p.type + " predicate is not met here";
}

}  // namespace recipe_detail

/// FQualityCurveRecord's floor (X) at rarity band `rarity` of an item's quality curve: protocol-ref reads the FVector2D at
/// +0x40 + 16 x rarity and gives {1, 1} to an item with no curve (design generator).
/// Both of CacheDB's curves (t240, Default and Consumable) are whole at every band: 1, 6, 16, 31, 51, 71, 101.
inline uint32_t curve_floor(const std::optional<std::array<double, 13>>& curve, uint8_t rarity) {
    return curve && rarity <= 6 ? static_cast<uint32_t>((*curve)[rarity * 2]) : 1;
}

/// A processing job's base quality, retail's own reading (AProcessingStationActor::RollProcessingRewards protocol-ref calls
/// protocol-ref with its count-weighted flag clear, protocol-ref; fn_1461da630_processing_input_quality.asm): each general or
/// tag line is a list of (the input's curve floor at the band taken, `curve_floor`, count); per line the floors are summed
/// count-weighted in float (da837-da84f), the line's mean is that sum times 1/count (da88b-da8a1), and the job's quality is
/// CeilToInt of the lines' summed means times 2/lines (dad8c-dadb6), every step in float as the exe does it. A line that
/// weighs nothing is skipped; nothing weighed is 1, the made item's own DefaultQuality (1 on every item) that the roll's
/// max keeps (protocol-ref-protocol-ref). So a crafted q39 ingot weighs as Heroic's 31, not as 39.
inline uint32_t craft_base_quality(const std::vector<std::vector<std::pair<uint32_t, uint32_t>>>& lines) {
    float means = 0;
    int weighed = 0;
    for (const auto& line : lines) {
        float floors = 0;
        int32_t count = 0;
        for (const auto& [floor, n] : line) {
            floors = static_cast<float>(static_cast<double>(n) * static_cast<double>(floor) + static_cast<double>(floors));
            count += static_cast<int32_t>(n);
        }
        if (count <= 0) continue;
        ++weighed;
        means += (1.0f / static_cast<float>(count)) * floors;
    }
    if (!weighed) return 1;
    const float twice = (2.0f / static_cast<float>(weighed)) * means;
    // UE's CeilToInt: -((int)rint(-0.5f - 2x) >> 1), round-half-even as cvtss2si does.
    const int quality = -(static_cast<int>(std::nearbyint(-0.5f - twice)) >> 1);
    return static_cast<uint32_t>(std::max(1, quality));
}

/// The band a crafting recipe's or a crate's XP reads (craft_xp_grant): the ceiling of the mean over the general-cost
/// lines of each line's count-weighted stack quality, exact; 1 with nothing to weigh. Not a made item's quality --
/// retail's rule for this band is not in the exe (docs/crafting.md "Crafted quality"), so it stays the one the starting
/// places have used since #448.
inline uint32_t stack_quality_band(const std::vector<std::vector<std::pair<uint32_t, uint32_t>>>& lines) {
    double sum = 0;
    size_t weighed = 0;
    for (const auto& line : lines) {
        uint64_t weighted = 0, count = 0;
        for (const auto& [quality, n] : line) {
            weighted += static_cast<uint64_t>(quality) * n;
            count += n;
        }
        if (!count) continue;
        sum += static_cast<double>(weighted) / static_cast<double>(count);
        ++weighed;
    }
    return weighed ? std::max<uint32_t>(1, static_cast<uint32_t>(std::ceil(sum / weighed - 1e-9))) : 1;
}

/// The record name of `profession` (t49) when its FCharacterProfessionsRecord.Category is Crafting (EProfessionCategory 0,
/// client type layout, :34000), read from CacheDB t49 with design generator:
/// Weaponsmithing, Carpentry, ArcaneEngineering, Armorsmithing, Leatherworking, Tailoring, Jeweler, Scribe; empty for the
/// fourteen Processing and Gathering ones. Every recipe of these eight but the crates' names
/// `GetCraftingRecipeQuality() + EvalFormula(Artisan_Crafting_<that name>_Quality)` as its QualityFormula (t73 +0x1D8:
/// 2993 of 2993, docs/crafting.md "Crafted quality").
inline std::string_view crafting_profession_name(uint64_t profession) {
    switch (profession) {
        case 0x62e8f8d85678: return "Weaponsmithing";
        case 0x62e8f8d95679: return "Carpentry";
        case 0x62e8f8d9567a: return "ArcaneEngineering";
        case 0x62e8f8d9567b: return "Armorsmithing";
        case 0x62e8f8d9567c: return "Leatherworking";
        case 0x62e8f8da567d: return "Tailoring";
        case 0x62e8f8da567e: return "Jeweler";
        case 0x62e8f8da567f: return "Scribe";
        default: return {};
    }
}

/// Whether `profession` is one of the eight Crafting ones (crafting_profession_name).
inline bool crafting_profession(uint64_t profession) { return !crafting_profession_name(profession).empty(); }

/// A crafting profession's base quality, the number the client's craft window shows before the crafter's rating
/// (UFastCraftingMenu::UpdateSelectableMaterialDisplay protocol-ref -> protocol-ref; docs/crafting.md "Crafted quality").
/// `rarity_lines` are the general-cost lines as (rarity tier 0-6, count) of what each takes. M, the mean over the lines of
/// each line's count-weighted tier (protocol-ref, in float), picks band r = floor(M) of the OUTPUT's quality curve
/// [X, Y] (protocol-ref: FQualityCurveRecord's FVector2D per rarity); the quality is X, and for `gear` (a crafting
/// profession's output that does not stack: MaxStackSize 1, protocol-ref) X + floor((Y - X) x (M - r)). A Rare line and a
/// Heroic one: M 2.5, 16 + floor(14 x 0.5) = 23. No curve: 1 (protocol-ref's default). Nothing weighed: M is 0, Common's
/// floor. The floor of 1 is the recipe's DefaultQuality and the made item's (14696a047-14696a056): 0 or 1 on every
/// crafting recipe, 1 on every item a crafting recipe makes (CacheDB t73, t161).
inline uint32_t crafted_base_quality(const std::vector<std::vector<std::pair<uint8_t, uint32_t>>>& rarity_lines,
                                     const std::optional<std::array<double, 13>>& curve, bool gear) {
    float sum = 0;
    int weighed = 0;
    for (const auto& line : rarity_lines) {
        float tiers = 0, count = 0;
        for (const auto& [rarity, n] : line) {
            tiers += static_cast<float>(rarity) * static_cast<float>(n);
            count += static_cast<float>(n);
        }
        if (count <= 0) continue;
        sum += tiers / count;
        ++weighed;
    }
    if (!weighed || !curve) return 1;
    const float mean = sum / static_cast<float>(weighed);
    const int band = std::clamp(static_cast<int>(std::floor(mean)), 0, 6);
    const double low = (*curve)[band * 2];
    auto quality = static_cast<int64_t>(low);
    if (gear && band < 6) {
        const double fraction = static_cast<double>(mean - static_cast<float>(band));
        quality += static_cast<int64_t>(std::floor(((*curve)[band * 2 + 1] - low) * fraction));
    }
    return static_cast<uint32_t>(std::max<int64_t>(1, quality));
}

inline RecipeCraftOutcome plan_recipe_craft(const CraftingRecipes& recipes, const CraftingStationDef& def,
                                            const CraftingPlace& place, const protocol::emit::StartCraft& craft,
                                            const items::InventorySnapshot& inventory, const RecipeCraftRules& rules,
                                            const RecipeCraftItems& items) {
    using recipe_detail::hex;
    const auto name_of = [&](uint64_t item) { return items.name_of ? items.name_of(item) : hex(item); };
    const uint32_t units = std::max<uint32_t>(1, rules.units);

    // 1. The station makes it.
    const auto* recipe = recipes.recipe(craft.recipe);
    const auto* station = recipes.station(def.id);
    const auto* list = recipe ? recipes.list_holding(def.id, recipe->id) : nullptr;
    if (!recipe || !station || !list)
        return RecipeCraftRefusal{"This station does not make that.",
                                  "recipe " + hex(craft.recipe) +
                                      (!recipe ? std::string(" is not in design/crafting-station-recipes.json")
                                               : " (" + recipe->name + ") is not one of " + def.name + "'s")};
    const std::string named = recipe->name;
    if (craft.sub_recipe)
        return RecipeCraftRefusal{"This recipe's variants cannot be crafted here yet.",
                                  named + " with SubRecipeId " + hex(craft.sub_recipe)};

    // 2. Where it may be made: the list's predicates, then the recipe's.
    for (const auto* predicates : {&list->predicates, &recipe->predicates})
        for (const auto& p : *predicates)
            if (const auto why = recipe_detail::predicate_fails(p, place))
                return RecipeCraftRefusal{"This recipe cannot be crafted here.", named + ": " + *why};

    // 3. The station's certification.
    const int station_rank = std::max(0, certification_rank(station->max_certification));
    if (certification_rank(recipe->certification) > station_rank)
        return RecipeCraftRefusal{"This station's certification is too low for that recipe.",
                                  named + " needs " + recipe->certification + "; " + def.name + " is " +
                                      (station->max_certification.empty() ? "Novice" : station->max_certification)};

    // 4. Known to the player, and to CacheDB.
    const bool known = rules.known_recipes && std::find(rules.known_recipes->begin(), rules.known_recipes->end(),
                                                        recipe->id) != rules.known_recipes->end();
    if (recipe->learnable && !rules.allow_learnable && !known)
        return RecipeCraftRefusal{"You have not learned this recipe.",
                                  named + " is Learnable and the recipe book does not hold it (config/crafting.json "
                                          "learnable_recipes is \"refuse\")"};
    if (!recipe->reagents_known())
        return RecipeCraftRefusal{"This recipe cannot be crafted yet.",
                                  named + ": CacheDB names no item for one of its reagents"};
    // A crate goes onto the back, and one is carried at a time.
    const auto is_crate = [&](uint64_t item) { return items.is_crate && items.is_crate(item); };
    const bool makes_crate =
        std::any_of(recipe->outputs.begin(), recipe->outputs.end(), [&](const auto& o) { return is_crate(o.item); });
    if (makes_crate && inventory.equipment.contains(::aoc::items::EquipSlot::CargoHold))
        return RecipeCraftRefusal{"Only one crate may be carried.", named + ": a crate is on the back already"};

    RecipeCraftPlan plan;
    plan.recipe = recipe;
    plan.units = units;
    // A material the craft cannot have: refused, or -- materials not
    // required -- noted and left out.
    const auto refuse = [&](const std::string& callout) -> bool {
        if (rules.materials_required) return true;
        plan.skipped.push_back(callout);
        return false;
    };

    // 5. What the 943 names covers the general costs.
    struct Named {
        const protocol::emit::StationCraftResourceSelection* selection;
        size_t line;
        bool tag;
    };
    std::vector<Named> order;              // the 943's entries, in its order, with the cost each pays
    std::vector<uint64_t> named_count(recipe->general.size(), 0);
    for (const auto& selection : craft.general) {
        size_t line = recipe->general.size();
        for (size_t i = 0; i < recipe->general.size(); ++i)
            if (!recipe->general[i].by_tags() && recipe->general[i].item == selection.item) line = i;
        if (line == recipe->general.size()) {
            const auto callout = "The recipe does not take " + name_of(selection.item) + ".";
            if (refuse(callout))
                return RecipeCraftRefusal{callout, "the 943 names " + name_of(selection.item) + " " +
                                                       hex(selection.item) + ", which " + named + " does not take"};
            continue;
        }
        order.push_back({&selection, line, false});
    }
    for (const auto& entry : craft.tags) {
        size_t line = recipe->general.size();
        const std::set<std::string> wanted(entry.tags.begin(), entry.tags.end());
        for (size_t i = 0; i < recipe->general.size(); ++i)
            if (recipe->general[i].by_tags() &&
                std::set<std::string>(recipe->general[i].tags.begin(), recipe->general[i].tags.end()) == wanted)
                line = i;
        if (line == recipe->general.size()) {
            const std::string callout = "The recipe does not take these materials.";
            if (refuse(callout))
                return RecipeCraftRefusal{callout, "a 943 tag entry names tags " + named + " has no cost for"};
            continue;
        }
        const auto& cost = recipe->general[line];
        for (const auto& resource : entry.resources) {
            if (recipe_detail::counts_for(items, resource.item, cost.tags)) {
                order.push_back({&resource, line, true});
                continue;
            }
            const auto callout = name_of(resource.item) + " does not count as " + recipe_detail::tag_word(cost.tags) +
                                 " here.";
            if (refuse(callout))
                return RecipeCraftRefusal{callout, "the 943's " + recipe_detail::tag_word(cost.tags) + " names " +
                                                       name_of(resource.item) + " " + hex(resource.item) +
                                                       ", whose ItemTypeTags and RecipeFilterTags do not carry them"};
        }
    }
    for (const auto& entry : order) {
        const auto& cost = recipe->general[entry.line];
        for (const auto& chosen : entry.selection->costs) {
            if (chosen.count <= 0) continue;
            std::string callout;
            if (chosen.from_warehouse) callout = "Materials from the warehouse are not taken here.";
            else if (chosen.rarity > recipe_detail::kMaxMaterialRarity)
                callout = "The materials have an invalid rarity.";
            else if (chosen.rarity < cost.min_rarity)
                callout = name_of(entry.selection->item) + " must be " + recipe_detail::rarity_name(cost.min_rarity) +
                          " or better.";
            if (!callout.empty()) {
                if (refuse(callout))
                    return RecipeCraftRefusal{callout, named + ": " + callout};
                continue;
            }
            named_count[entry.line] += static_cast<uint32_t>(chosen.count);
        }
    }
    for (size_t i = 0; i < recipe->general.size(); ++i) {
        const auto& cost = recipe->general[i];
        const uint64_t need = static_cast<uint64_t>(cost.count) * units;
        if (named_count[i] >= need) continue;
        const auto what = cost.by_tags() ? recipe_detail::tag_word(cost.tags) : name_of(cost.item);
        const auto callout = "The recipe takes " + std::to_string(need) + " " + what + ".";
        if (refuse(callout))
            return RecipeCraftRefusal{callout, "the 943 names " + std::to_string(named_count[i]) + " " + what +
                                                   (cost.by_tags() ? " (" + recipe_detail::tag_word(cost.tags) + ")"
                                                                   : std::string{})};
    }

    // 6. The bags hold it: the reagents the server picks, then what the 943
    // named, a unit's worth of each cost -- never more.
    std::map<std::string, uint32_t> left;
    for (size_t i = 0; i < recipe->primary.size(); ++i) {
        const auto& reagent = recipe->primary[i];
        const uint32_t need = reagent.count * units;
        auto part = recipe_detail::take(inventory, reagent.item, reagent.rarity, true, need, items.rarity_of, left);
        if (!part) {
            const auto callout = "You do not carry " + std::to_string(need) + " " + name_of(reagent.item) + ".";
            if (refuse(callout))
                return RecipeCraftRefusal{callout, named + "'s reagent " + name_of(reagent.item) + " " +
                                                       hex(reagent.item) + ": " + std::to_string(need) +
                                                       " not held at " + recipe_detail::rarity_name(reagent.rarity) +
                                                       " or better"};
            continue;
        }
        for (auto& taken : *part) {
            taken.cost = RecipeCraftTake::Cost::Reagent;
            taken.line = i;
            plan.takes.push_back(std::move(taken));
        }
    }
    std::vector<uint64_t> still(recipe->general.size(), 0);
    for (size_t i = 0; i < recipe->general.size(); ++i) still[i] = static_cast<uint64_t>(recipe->general[i].count) * units;
    std::vector<std::vector<RecipeCraftTake>> by_line(recipe->general.size());
    for (const bool tags : {false, true})
        for (const auto& entry : order) {
            if (entry.tag != tags) continue;
            for (const auto& chosen : entry.selection->costs) {
                if (chosen.count <= 0 || chosen.from_warehouse ||
                    chosen.rarity > recipe_detail::kMaxMaterialRarity || !still[entry.line]) continue;
                const auto n = static_cast<uint32_t>(std::min<uint64_t>(still[entry.line], chosen.count));
                auto part = recipe_detail::take(inventory, entry.selection->item, chosen.rarity, false, n,
                                                items.rarity_of, left);
                if (!part) {
                    const auto callout = "You do not carry " + std::to_string(n) + " " +
                                         name_of(entry.selection->item) + ".";
                    if (refuse(callout))
                        return RecipeCraftRefusal{callout, "the 943 names " + std::to_string(n) + " " +
                                                               name_of(entry.selection->item) + " " +
                                                               hex(entry.selection->item) + " at " +
                                                               recipe_detail::rarity_name(chosen.rarity) +
                                                               ", not held"};
                    continue;
                }
                still[entry.line] -= n;
                for (auto& taken : *part) {
                    taken.cost = tags ? RecipeCraftTake::Cost::Tag : RecipeCraftTake::Cost::General;
                    taken.line = entry.line;
                    by_line[entry.line].push_back(taken);
                    plan.takes.push_back(std::move(taken));
                }
            }
        }

    // Its quality: a processing job's, craft_base_quality over each general line's stacks weighed as the curve floor
    // of the band taken (retail's protocol-ref); a crafting recipe's or a crate's, stack_quality_band over the stacks'
    // own qualities -- the band its XP reads; a crafting output is made at crafted_base_quality below, a crate at 0.
    const bool crafted = crafting_profession(recipe->profession_id) && items.definition_of && items.rarity_of;
    const bool floors = !crafted && !makes_crate && items.definition_of && items.rarity_of;
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> lines;
    for (const auto& taken : by_line) {
        auto& line = lines.emplace_back();
        for (const auto& t : taken) {
            const auto* input = floors ? items.definition_of(t.item) : nullptr;
            line.emplace_back(floors ? curve_floor(input ? input->quality_thresholds : std::nullopt, items.rarity_of(t.item, t.quality))
                                     : t.quality,
                              t.quantity);
        }
    }
    plan.quality = crafted || makes_crate ? stack_quality_band(lines) : craft_base_quality(lines);
    // A crafting profession's output is made at its own curve's quality for the lines' rarity tiers, as the craft
    // window shows it (crafted_base_quality); `plan.quality` stays the input-derived band the XP reads.
    std::vector<std::vector<std::pair<uint8_t, uint32_t>>> tiers;
    if (crafted)
        for (const auto& taken : by_line) {
            auto& line = tiers.emplace_back();
            for (const auto& t : taken) line.emplace_back(items.rarity_of(t.item, t.quality), t.quantity);
        }
    const auto made_quality = [&](uint64_t item) {
        const auto* definition = crafted ? items.definition_of(item) : nullptr;
        if (!definition) return plan.quality;
        return crafted_base_quality(tiers, definition->quality_thresholds, definition->max_stack_size <= 1);
    };

    // What it makes: every All output, and one of the random ones; a crate
    // at kCrateQuality, the rest at the plan's.
    std::vector<size_t> random;
    for (size_t i = 0; i < recipe->outputs.size(); ++i)
        if (recipe->outputs[i].selection != "All") random.push_back(i);
    std::optional<size_t> picked;
    if (!random.empty()) {
        const auto n = static_cast<uint32_t>(random.size());
        picked = random[rules.pick ? std::min(rules.pick(n), n - 1) : 0];
    }
    for (size_t i = 0; i < recipe->outputs.size(); ++i) {
        const auto& output = recipe->outputs[i];
        if (output.selection != "All" && picked != i) continue;
        RecipeCraftOutput made;
        made.item = output.item;
        made.name = output.name;
        made.count = output.count * units;
        made.equipment = recipe->destination == "Equipment";
        made.crate = is_crate(output.item);
        made.quality = made.crate ? kCrateQuality : made_quality(output.item);
        plan.outputs.push_back(std::move(made));
    }

    // 7. The fee.
    plan.fee = protocol::emit::CraftingCodec::unit_fee(recipe->fee_copper, rules.tax) * units;
    if (rules.purse && *rules.purse < plan.fee) {
        const auto text = rules.money ? rules.money(plan.fee) : std::to_string(plan.fee) + " copper";
        const auto held = rules.money ? rules.money(*rules.purse) : std::to_string(*rules.purse) + " copper";
        return RecipeCraftRefusal{"Not enough copper: the fee is " + text + ".",
                                  named + ": the fee " + text + " and the purse holds " + held};
    }
    return plan;
}

/// The first item a tag cost takes, for `!giverecipe`: an item the cost
/// counts (its ItemTypeTags or RecipeFilterTags carry `tags`), Common at its
/// lowest, not a NOTUSED_ record, of the lowest level, then the lowest record
/// id -- a resource when one counts (Oak Wood for Item.Resource.Raw.Wood,
/// Zinc Fragments for Artisanship.Processing.Metalworking), else anything
/// (a mount or beast of burden for Artisanship.Processing.AnimalHusbandry).
inline std::optional<uint64_t> first_item_for(const ::aoc::items::ItemDefinitionCatalog& definitions,
                                              const RecipeCraftItems& items, const std::vector<std::string>& tags) {
    for (const bool resources : {true, false}) {
        std::optional<uint64_t> best;
        uint32_t best_level = 0;
        for (const auto& [id, definition] : definitions.all()) {
            if ((resources && !definition.is_resource()) || definition.rarity_min != 0 ||
                definition.name.rfind("NOTUSED_", 0) == 0 || !recipe_detail::counts_for(items, id, tags))
                continue;
            if (!best || definition.level < best_level) {
                best = id;
                best_level = definition.level;
            }
        }
        if (best) return best;
    }
    return std::nullopt;
}

/// One general cost of a recipe as a 943 names it (`process_request_selections`): an item, or a tag cost's tags
/// (`item` 0), and the lowest rarity band it takes.
struct ProcessRequestCost {
    uint64_t item = 0;
    std::vector<std::string> tags;
    uint8_t min_rarity = 0;
};

/// The GeneralResources and TagResources of a 943 for `costs`, written from what `inventory` carries: what `!process`
/// (docs/chat-commands.md) sends, a dev command that queues a processing job with no client behind it, so a bot can
/// read the Duration the crafter's Processing Speed gives. A named item: its held stacks (the backpack, then the worn
/// resource bags -- detail::held_stacks, where both planners take from) counted by rarity band, lowest first. A tag
/// cost: the same of every carried item `items` counts for its tags, in the order first held. A band below the cost's
/// lowest is not named (the planners refuse one: "... must be Uncommon or better."), and a cost nothing carried pays is
/// not named at all, so the planner refuses it in its own words ("The recipe takes 80 Oak Wood."). Naming more than the
/// job takes is harmless: both planners take a units' worth and no more (plan_recipe_craft step 6, StationCraft::plan).
/// The reagents are never named: the server picks their stacks (step 6).
struct ProcessRequestSelections {
    std::vector<protocol::emit::StationCraftResourceSelection> general;
    std::vector<protocol::emit::CraftTagSelection> tags;
};
inline ProcessRequestSelections process_request_selections(const std::vector<ProcessRequestCost>& costs,
                                                           const ::aoc::items::InventorySnapshot& inventory,
                                                           const RecipeCraftItems& items) {
    const auto carried = [&](uint64_t item, uint8_t min_rarity) {
        protocol::emit::StationCraftResourceSelection selection;
        selection.item = item;
        std::map<uint8_t, uint64_t> by_band;
        for (const auto* stack : detail::held_stacks(inventory, item)) {
            const uint8_t band = items.rarity_of ? items.rarity_of(item, detail::quality_of(*stack)) : 0;
            if (band >= min_rarity) by_band[band] += stack->quantity;
        }
        for (const auto& [band, count] : by_band)
            selection.costs.push_back({band, static_cast<int32_t>(std::min<uint64_t>(count, INT32_MAX)), false});
        return selection;
    };
    ProcessRequestSelections out;
    std::set<uint64_t> named;
    for (const auto& cost : costs) {
        if (!cost.tags.empty()) {
            protocol::emit::CraftTagSelection entry;
            entry.tags = cost.tags;
            std::set<uint64_t> seen;
            const auto consider = [&](const ::aoc::items::ItemInstance& stack) {
                const uint64_t item = stack.variant.item_id;
                if (!seen.insert(item).second || !recipe_detail::counts_for(items, item, cost.tags)) return;
                if (auto selection = carried(item, cost.min_rarity); !selection.costs.empty())
                    entry.resources.push_back(std::move(selection));
            };
            for (const auto& [slot, stack] : inventory.backpack) consider(stack);
            for (const auto bag : ::aoc::items::kResourceBagSlots)
                for (const auto& [slot, stack] : inventory.resource_bag(bag)) consider(stack);
            if (!entry.resources.empty()) out.tags.push_back(std::move(entry));
            continue;
        }
        if (!cost.item || !named.insert(cost.item).second) continue;
        if (auto selection = carried(cost.item, cost.min_rarity); !selection.costs.empty())
            out.general.push_back(std::move(selection));
    }
    return out;
}

/// The stacks a plan's takes name, for craft_storage_events' `taken`: each take's instance id once, in the order the
/// plan first takes from it. A stack two takes drew on (T2 8 and T2 1 of one stack) is one id, at its first take's
/// place, as the inventory diff tells it as one Remove. `Takes` is a range of RecipeCraftTake or StationCraftTake
/// (anything with an `instance_id`), so a profession station's craft, a node's pack, a harbour's and an outpost's
/// all rank their Removes by this one rule.
template <typename Takes>
std::vector<std::string> craft_taken_ids(const Takes& takes) {
    std::vector<std::string> ids;
    for (const auto& take : takes)
        if (std::find(ids.begin(), ids.end(), take.instance_id) == ids.end()) ids.push_back(take.instance_id);
    return ids;
}

/// The 236s of a finished craft in retail's order
/// (design generator fc_236_*_briarhold_pkt228-235): a Remove
/// for each stack it took, in the plan's order (`taken`, instance ids), then
/// an Add for each stack it made, in the order made (`made`); only the first
/// of those, the main output, carries the 943's transaction. A partial take
/// names the stack as it was in ItemData and the count taken in the slot and
/// in the toast's ItemAssociated (pkt230). An output that joined a stack
/// held (`made` names that stack) is an Add of the stack's GUID with its new
/// total in ItemData and the share in the slot and the toast. `toast` makes
/// each event's loot callout (type 16 "Removed" or 6 "Acquired").
inline std::vector<protocol::emit::ItemStorageEventWire> craft_storage_events(
    const protocol::emit::StorageEventReplies& replies, const items::InventorySnapshot& before,
    const items::InventorySnapshot& after, const std::string& instigator, const std::vector<std::string>& taken,
    const std::vector<std::string>& made, const std::string& transaction,
    const std::function<protocol::emit::LootCalloutWire(const protocol::emit::PlainItemWireState&, uint8_t)>& toast) {
    namespace emit = protocol::emit;
    using EventType = emit::ItemStorageEventCodec::EventType;
    auto events = replies.events(before, after, instigator, true);
    const auto rank = [&](const emit::ItemStorageEventWire& event) -> size_t {
        const bool add = event.event_type == static_cast<uint8_t>(EventType::Add);
        const auto& ids = add ? made : taken;
        const size_t base = add ? taken.size() + 1 : 0;
        for (size_t i = 0; event.item && i < ids.size(); ++i)
            if (event.item->instance.id == ids[i]) return base + i;
        return base + ids.size();
    };
    std::stable_sort(events.begin(), events.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
    bool carried = false;
    for (auto& event : events) {
        if (!event.item) continue;
        const bool add = event.event_type == static_cast<uint8_t>(EventType::Add);
        if (toast) {
            // ItemAssociated and the toast text both carry the count moved
            // (matching trading.cpp send_trade_storage_events). Retail's
            // partial Remove (pkt230, pkt1116) left the pre-take stack total in
            // the toast text while putting the consumed count in ItemAssociated
            // and the slot, misleading players into thinking the whole stack
            // was consumed (#1957, #1959). ItemData still keeps the pre-take
            // stack total as retail expects.
            const uint32_t moved = emit::ItemStorageEventCodec::moved_quantity(event);
            auto shown = *event.item;
            shown.quantity = moved;
            event.loot = toast(shown, add ? emit::LootCalloutWire::kLoot : emit::LootCalloutWire::kLootRemoved);
            event.loot->quantity = moved;
        }
        if (add && !carried && !transaction.empty() && !made.empty() && event.item->instance.id == made.front()) {
            event.transaction_ids = {transaction};
            carried = true;
        }
    }
    return events;
}

}  // namespace aoc::world
