#include "features/deconstruction/data/deconstruction_catalog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace aoc::world {

namespace {
using Json = nlohmann::json;

// EItemGrade::S, the last grade (client type layout).
constexpr int kLastGrade = 5;

// A design id: "0x" and the number in hex, however many digits it takes (the data does not pad them to 16).
uint64_t id(const std::string& text, const std::string& what) {
    uint64_t out = 0;
    const char* const last = text.data() + text.size();
    if (text.size() > 2 && text.compare(0, 2, "0x") == 0) {
        const auto [end, error] = std::from_chars(text.data() + 2, last, out, 16);
        if (error == std::errc{} && end == last) return out;
    }
    throw std::runtime_error(what + " \"" + text + "\" is not a design id");
}

// One of a kit definition's four numbers. Retail evaluates each as an expression for the character; every
// definition of the data holds a plain number (docs/item-deconstruction.md, "The data in numbers"), so that is
// all this reads. The whole text is one number or the load fails, naming the kit and the field: what an
// expression would give is not guessed (docs/code-conventions.md, "Data": absent, not zero).
double number(const Json& row, const std::string& kit_id, const char* field) {
    const auto found = row.find(field);
    if (found == row.end() || !found->is_string())
        throw std::runtime_error("kit " + kit_id + ": " + field + " is missing or is not text");
    const auto text = found->get<std::string>();
    double value = 0;
    const char* const last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data(), last, value);
    if (error != std::errc{} || end != last || !std::isfinite(value))
        throw std::runtime_error("kit " + kit_id + ": " + field + " \"" + text + "\" is not a plain number");
    return value;
}

// A rate is clamped to [0, 1] (docs/item-deconstruction.md, "What comes back").
double rate(const Json& row, const std::string& kit_id, const char* field) {
    return std::clamp(number(row, kit_id, field), 0.0, 1.0);
}

// A minimum is a whole number cut toward zero, and a negative one counts as 0 (same section). int's top is
// the ceiling, since casting anything above it is undefined and no kit has one near it.
int minimum(const Json& row, const std::string& kit_id, const char* field) {
    return static_cast<int>(std::clamp(std::trunc(number(row, kit_id, field)), 0.0, static_cast<double>(INT_MAX)));
}

// EItemGrade, 0 NG to 5 S (client type layout).
uint8_t grade(const Json& row, const std::string& item_id) {
    const auto found = row.find("grade");
    if (found == row.end() || !found->is_number_integer() || found->get<int64_t>() < 0 || found->get<int64_t>() > kLastGrade)
        throw std::runtime_error("item " + item_id + ": grade is missing or is not 0 to " + std::to_string(kLastGrade));
    return static_cast<uint8_t>(found->get<int64_t>());
}
}  // namespace

DeconstructionCatalog DeconstructionCatalog::from_json(const nlohmann::json& document) {
    DeconstructionCatalog catalog;
    for (const auto& [kit_id, row] : document.at("kits").items()) {
        const auto key = id(kit_id, "kit id");
        DeconstructionKit parsed;
        parsed.primary_rate = rate(row, kit_id, "primary_rate");
        parsed.primary_minimum = minimum(row, kit_id, "primary_minimum");
        parsed.general_rate = rate(row, kit_id, "general_rate");
        parsed.general_minimum = minimum(row, kit_id, "general_minimum");
        if (const auto& table = row.at("bonus_table"); table.is_string())
            parsed.bonus_table = id(table.get<std::string>(), "kit " + kit_id + ": bonus_table");
        catalog.kits_[key] = parsed;
    }
    for (const auto& [item_id, row] : document.at("items").items()) {
        const auto key = id(item_id, "item id");
        DeconstructableItem parsed;
        if (const auto& recipe = row.at("recipe"); recipe.is_string())
            parsed.recipe = id(recipe.get<std::string>(), "item " + item_id + ": recipe");
        parsed.grade = grade(row, item_id);
        parsed.requires_certification = row.at("requires_certification").get<bool>();
        catalog.items_[key] = parsed;
    }
    catalog.tables_ = aoc::items::RewardTableCatalog::from_json(document);
    return catalog;
}

DeconstructionCatalog DeconstructionCatalog::load(const std::string& path) {
    DeconstructionCatalog catalog;
    std::ifstream file(path);
    if (!file) return catalog;
    return from_json(Json::parse(file));
}

const DeconstructionKit* DeconstructionCatalog::kit(uint64_t item) const {
    const auto found = kits_.find(item);
    return found == kits_.end() ? nullptr : &found->second;
}

const DeconstructableItem* DeconstructionCatalog::item(uint64_t item) const {
    const auto found = items_.find(item);
    return found == items_.end() ? nullptr : &found->second;
}

}  // namespace aoc::world
