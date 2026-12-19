#pragma once
// Which crafting recipe an item teaches: design/recipe-items.json, written by
// design generator from FItemRecordBase::LearnableRecipeIds
// (client type layout). Ids are the
// file's hex strings. Missing file: empty, no item teaches a recipe.
// `requirement_of`: the certification the item's own record asks for,
// RequiredProfessionId (+0xA0) and RequiredCertificationLevelId (+0xD8),
// client type layout (the file's "requirements").
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace aoc::world {

struct RecipeItemRequirement {
    uint64_t profession = 0;      // FCharacterProfessionsId (t49)
    uint64_t certification = 0;   // FCertificationLevelId (t40)
};

class RecipeItemCatalog {
public:
    static constexpr const char* kFile = "recipe-items.json";
    static RecipeItemCatalog load(const std::string& path);
    std::optional<uint64_t> recipe_of(uint64_t item) const;
    std::optional<RecipeItemRequirement> requirement_of(uint64_t item) const;
    size_t size() const { return recipes_.size(); }

private:
    std::unordered_map<uint64_t, uint64_t> recipes_;
    std::unordered_map<uint64_t, RecipeItemRequirement> requirements_;
};

/// What a player is told who cannot learn a recipe item yet: "Requires Journeyman Mining to learn." from the tier's
/// name (design/profession-certifications.json) and the profession's (t49, design/item-activations.json "professions",
/// whose names are run together: "ArcaneEngineering" reads "Arcane Engineering"). Our own words: retail's are in no
/// source (EActionResponse LearnRecipe = 51, client type layout, has no refusal). Either name unknown:
/// the generic line.
std::string learn_refusal(std::string_view certification, std::string_view profession);
/// The same, naming the taught recipe's own certification beside the item's when both are known and they differ:
/// "Requires Apprentice Herbalism or Apprentice Weaponsmithing to learn." (#1831). Otherwise the line above.
std::string learn_refusal(std::string_view certification, std::string_view profession,
                          std::string_view recipe_certification, std::string_view recipe_profession);

/// One side of the learn gate: the tier the character holds in a profession and the tier asked.
struct LearnGate {
    int held = 0;
    int needed = 0;
};

/// Whether a recipe item may be learned (#1831, owner 2026-12-06, "retail or better"): the item record's own
/// certification is met, OR the taught recipe's -- its profession at its certification_tier, the gate a station holds
/// at the craft (station_craft.cpp, Failed_Certification). Everyone the record lets learn still learns, and a crafter at
/// the recipe's tier learns a tool recipe whose record asks the gathering profession (a Weaponsmith's sickle, which asks
/// Herbalism). `recipe` is empty when the recipe or its profession's leveling type is not known.
inline bool may_learn(LearnGate item, std::optional<LearnGate> recipe) {
    return item.held >= item.needed || (recipe && recipe->held >= recipe->needed);
}

}  // namespace aoc::world
