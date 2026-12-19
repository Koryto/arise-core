#include "items/treasure_loot.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <string>
#include <utility>

namespace aoc::items {
namespace {
using stats::Argument;
using stats::ExpressionError;

void arity(std::string_view function, const std::vector<Argument>& args, size_t expected) {
    if (args.size() != expected)
        throw ExpressionError(std::string(function) + " has invalid argument count");
}
const stats::RecordRef& record(std::string_view function, const std::vector<Argument>& args, uint64_t type) {
    if (args.empty() || !args[0].record || args[0].record->type != type)
        throw ExpressionError(std::string(function) + " wants a record of type " + std::to_string(type));
    return *args[0].record;
}
float number(std::string_view function, const Argument& arg) {
    if (arg.record || arg.text || !std::isfinite(arg.number))
        throw ExpressionError(std::string(function) + " wants a finite number");
    return arg.number;
}
float finite(float value) {
    if (!std::isfinite(value)) throw ExpressionError("non-finite treasure expression result");
    return value;
}

// A pile take of more than MaxStackSize cannot be granted. grant_item places
// a loot-pile take as one stack (`single_stack`, top_up false:
// equipment_service.cpp, loot_piles.cpp) and refuses the whole quantity when
// it does not fit that stack. Retail mob loot places what fits, each piece at
// the stack limit (docs/mob-drops.md). Dull Glint's cap is 10
// (design/item-definitions.json, Certificate_T1_Glint) and #1756's loot window
// shows that reward at x286 and x604; Flax and Giant Bluebell cap at 20 and
// the same window shows x36 and x30. Split a freshly rolled slot so each
// published row fits one bag stack of the item's own MaxStackSize. This does
// not skip the worn-bag rule: a resource with no accepting bag still cannot
// be taken. A live instance is never cloned. Rolls that already carry a note
// are not published, so they are left whole — expanding a diagnosed overflow
// would allocate one piece per stack of a quantity the roller already refused
// to merge.
std::vector<world::LootPileItem> split_at_stack_limit(std::vector<world::LootPileItem> items,
                                                      const ItemDefinitionCatalog& definitions) {
    std::vector<world::LootPileItem> out;
    out.reserve(items.size());
    for (auto& item : items) {
        const bool minted = !item.instance_id.empty() || item.instance.has_value();
        const auto* def = definitions.all().contains(item.variant.item_id)
                              ? &definitions.at(item.variant.item_id) : nullptr;
        const uint32_t cap = def ? def->max_stack_size : 0;
        if (minted || cap == 0 || item.quantity <= cap) {
            out.push_back(std::move(item));
            continue;
        }
        uint32_t left = item.quantity;
        while (left > 0) {
            auto piece = item;
            piece.quantity = std::min(left, cap);
            left -= piece.quantity;
            out.push_back(std::move(piece));
        }
    }
    return out;
}
} // namespace

uint8_t treasure_client_rarity(world::StoryTreasureRarity rarity) {
    // client type layout
    switch (rarity) {
    case world::StoryTreasureRarity::Common: return 0;
    case world::StoryTreasureRarity::Uncommon: return 1;
    case world::StoryTreasureRarity::Rare: return 2;
    case world::StoryTreasureRarity::Heroic: return 3;
    case world::StoryTreasureRarity::Epic: return 4;
    case world::StoryTreasureRarity::Legendary: return 5;
    }
    throw ExpressionError("invalid activated treasure map rarity");
}

TreasureLootContext::TreasureLootContext(std::mt19937_64& random, world::StoryTreasureRarity rarity,
                                       const stats::StatDesignData& expressions)
    : StatDesignLootContext(random, &expressions), rarity_(treasure_client_rarity(rarity)) {}

float TreasureLootContext::evaluate(std::string_view expression) {
    if (depth_ >= 32) throw ExpressionError("treasure expression recursion limit");
    ++depth_;
    struct Pop { unsigned& depth; ~Pop() { --depth; } } pop{depth_};
    return finite(StatDesignLootContext::evaluate(expression));
}

float TreasureLootContext::call(std::string_view function, const std::vector<Argument>& args) {
    if (function == "GetActivatedItemRarity") {
        arity(function, args, 0);
        return rarity_;
    }
    if (function == "EvalCurve" || function == "EvalC") {
        arity(function, args, 2);
        const auto& curve = curve_of(record(function, args, stats::kStatCurveType));
        return finite(curve.evaluate(number(function, args[1])));
    }
    if (function == "EvalFormula" || function == "EvalF") {
        arity(function, args, 1);
        return formula_of(record(function, args, stats::kStatFormulaType));
    }
    if (function == "EvalEquation" || function == "EvalE") {
        arity(function, args, 1);
        return equation_of(record(function, args, stats::kStatEquationType));
    }
    if (function == "GetTerm") {
        arity(function, args, 1);
        // Terms are record ids bound by the enclosing formula, not stat values.
        if (!args[0].record) throw ExpressionError("GetTerm wants a record");
        return term_of(*args[0].record);
    }
    // Validate before the shared dice implementation narrows RandIntRange with
    // lround (long is 32-bit on MSVC). Do not invent values for missing context.
    size_t expected = 1;
    if (function == "RandDouble" || function == "RandBool") expected = 0;
    else if (function == "RandIntRange" || function == "RandDoubleRange" ||
             function == "Max" || function == "max" || function == "Min" || function == "min") expected = 2;
    else if (function == "SelectInt" || function == "SelectFloat" || function == "selectInt" ||
             function == "selectFloat" || function == "Clamp") expected = 3;
    arity(function, args, expected);
    for (const auto& arg : args) number(function, arg);
    if (function == "RandIntRange") {
        for (const auto& arg : args) {
            const double rounded = std::round(static_cast<double>(arg.number));
            if (rounded < std::numeric_limits<int32_t>::min() || rounded > std::numeric_limits<int32_t>::max())
                throw ExpressionError("treasure RandIntRange exceeds supported int32 range");
        }
        if (args[1].number < args[0].number) throw ExpressionError("invalid treasure RandIntRange bounds");
    }
    if ((function == "RandDoubleRange" && args[1].number < args[0].number) ||
        (function == "Clamp" && args[2].number < args[1].number))
        throw ExpressionError("invalid treasure numeric bounds");
    return finite(LootExpressionContext::call(function, args));
}

world::TreasureRoll roll_treasure_rewards(
    const RewardTableCatalog& tables, const ItemDefinitionCatalog& definitions,
    std::span<const uint64_t> roots, world::StoryTreasureRarity rarity,
    std::mt19937_64& random, const stats::StatDesignData& expressions) {
    world::TreasureRoll result;
    try {
        TreasureLootContext context(random, rarity, expressions);
        LootRoller roller(tables, &definitions, context, true);
        if (roots.empty()) result.notes.push_back("treasure rarity setting has no reward roots");
        for (const auto root : roots) {
            if (!root) {
                result.notes.push_back("treasure rarity setting has a null reward root");
                continue;
            }
            auto roll = roller.roll(root);
            for (const auto& item : roll.items) {
                if (!definitions.all().contains(item.item_id))
                    result.notes.push_back("treasure reward has missing item definition " + std::to_string(item.item_id));
                result.items.push_back({{item.item_id, item.variation}, item.quantity, item.quality, {}});
            }
            result.currencies.insert(result.currencies.end(),
                std::make_move_iterator(roll.currencies.begin()), std::make_move_iterator(roll.currencies.end()));
            result.experience.insert(result.experience.end(),
                std::make_move_iterator(roll.experience.begin()), std::make_move_iterator(roll.experience.end()));
            result.notes.insert(result.notes.end(),
                std::make_move_iterator(roll.notes.begin()), std::make_move_iterator(roll.notes.end()));
        }
    } catch (const std::exception& error) {
        result.notes.push_back(std::string("treasure reward context: ") + error.what());
    }
    if (result.notes.empty())
        result.items = split_at_stack_limit(std::move(result.items), definitions);
    return result;
}

} // namespace aoc::items
