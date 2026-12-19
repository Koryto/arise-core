#include "features/crafting/data/recipe_items.h"

#include <nlohmann/json.hpp>

#include <cctype>
#include <fstream>

namespace aoc::world {

RecipeItemCatalog RecipeItemCatalog::load(const std::string& path) {
    RecipeItemCatalog catalog;
    std::ifstream file(path);
    if (!file) return catalog;
    const auto document = nlohmann::json::parse(file);
    for (const auto& [item, recipe] : document.at("items").items())
        catalog.recipes_[std::stoull(item, nullptr, 16)] = std::stoull(recipe.get<std::string>(), nullptr, 16);
    if (const auto found = document.find("requirements"); found != document.end())
        for (const auto& [item, need] : found->items())
            catalog.requirements_[std::stoull(item, nullptr, 16)] = {
                std::stoull(need.at("profession").get<std::string>(), nullptr, 16),
                std::stoull(need.at("certification").get<std::string>(), nullptr, 16)};
    return catalog;
}

std::optional<uint64_t> RecipeItemCatalog::recipe_of(uint64_t item) const {
    const auto found = recipes_.find(item);
    if (found == recipes_.end()) return std::nullopt;
    return found->second;
}

std::optional<RecipeItemRequirement> RecipeItemCatalog::requirement_of(uint64_t item) const {
    const auto found = requirements_.find(item);
    if (found == requirements_.end()) return std::nullopt;
    return found->second;
}

namespace {

/// "Journeyman ArcaneEngineering" -> "Journeyman Arcane Engineering".
std::string tier_words(std::string_view certification, std::string_view profession) {
    std::string words(certification);
    words.push_back(' ');
    for (size_t i = 0; i < profession.size(); ++i) {
        if (i && std::isupper(static_cast<unsigned char>(profession[i])) && std::islower(static_cast<unsigned char>(profession[i - 1])))
            words.push_back(' ');
        words.push_back(profession[i]);
    }
    return words;
}

}  // namespace

std::string learn_refusal(std::string_view certification, std::string_view profession) {
    if (certification.empty() || profession.empty()) return "Your certification is too low for that recipe.";
    return "Requires " + tier_words(certification, profession) + " to learn.";
}

std::string learn_refusal(std::string_view certification, std::string_view profession,
                          std::string_view recipe_certification, std::string_view recipe_profession) {
    if (certification.empty() || profession.empty() || recipe_certification.empty() || recipe_profession.empty() ||
        (certification == recipe_certification && profession == recipe_profession))
        return learn_refusal(certification, profession);
    return "Requires " + tier_words(certification, profession) + " or " +
           tier_words(recipe_certification, recipe_profession) + " to learn.";
}

}  // namespace aoc::world
