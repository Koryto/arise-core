#pragma once
// A recipe's `distribution` as both recipe files write it (features/crafting/data/recipe_distribution.h):
//   {"name": ..., "algorithm": "Multinomial", "weights": [1.0, ...], "entries": [[{"item": "0x..", "name": .., "count": 1}], []]}
// One reader for world::CraftingRecipes (design/crafting-station-recipes.json) and CraftingRecipeCatalog
// (design/crafting-recipes.json), so a table the one accepts the other accepts too.
#include "features/crafting/data/recipe_distribution.h"

#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// `row` read as a table; `what` prefixes every refusal ("Metalworking_T1_Crush_Granite: "). Refused: an algorithm
/// other than Multinomial (the roll knows that one alone; design generator refuses the
/// rest too), a weight that is not a finite number of 0 or more, weights that do not weigh each entry, an item that is
/// not a record id ("0x..", not 0), a count below 1.
inline RecipeDistribution recipe_distribution_from_json(const nlohmann::json& row, const std::string& what) {
    const auto id = [&](const nlohmann::json& value) {
        if (!value.is_string()) throw std::runtime_error(what + "a distribution item is a record id");
        const auto text = value.get<std::string>();
        size_t used = 0;
        uint64_t parsed = 0;
        try {
            parsed = std::stoull(text, &used, 0);
        } catch (const std::exception&) {
            used = 0;
        }
        if (text.empty() || used != text.size() || !parsed)
            throw std::runtime_error(what + "a distribution item is a record id, not " + text);
        return parsed;
    };
    if (!row.is_object()) throw std::runtime_error(what + "a distribution is an object");
    RecipeDistribution table;
    table.name = row.value("name", std::string{});
    table.algorithm = row.value("algorithm", std::string{});
    if (table.algorithm != "Multinomial")
        throw std::runtime_error(what + "a distribution is Multinomial, not '" + table.algorithm + "'");
    for (const auto& weight : row.value("weights", nlohmann::json::array())) {
        if (!weight.is_number() || !std::isfinite(weight.get<double>()) || weight.get<double>() < 0)
            throw std::runtime_error(what + "a distribution weight is a number of 0 or more");
        table.weights.push_back(weight.get<double>());
    }
    for (const auto& alternatives : row.value("entries", nlohmann::json::array())) {
        if (!alternatives.is_array()) throw std::runtime_error(what + "a distribution entry is a list of items");
        std::vector<RecipeDistribution::Item> entry;
        for (const auto& item : alternatives) {
            RecipeDistribution::Item parsed{id(item.at("item")), item.value("name", std::string{}), 1};
            if (const auto c = item.find("count"); c != item.end()) {
                if (!c->is_number_unsigned() || c->get<uint64_t>() < 1 || c->get<uint64_t>() > UINT32_MAX)
                    throw std::runtime_error(what + "a distribution item makes at least one");
                parsed.count = c->get<uint32_t>();
            }
            entry.push_back(std::move(parsed));
        }
        table.entries.push_back(std::move(entry));
    }
    if (table.weights.size() != table.entries.size())
        throw std::runtime_error(what + "a distribution weighs each entry");
    return table;
}

}  // namespace aoc::world
