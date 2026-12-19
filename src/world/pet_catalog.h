#pragma once
// Which actor a Summoner's pet effect puts into the world (docs/summoner.md).
//
// `design generator` writes `pet-classes.json`: the three effects
// carrying the `Pet.Summon` tag, each joined to the Blueprint the installed
// client can spawn. A pet is an effect rather than an item -- the summon
// ability's hit applies one of the three and removes the other two, which is
// how the game swaps pets -- so the server watches for one standing on a
// character and makes the world match.
#include "world/monster_definition.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

struct PetClass {
    uint64_t effect_id = 0;  // the Pet.Summon effect that stands while it is out
    std::string name;        // Summoner_Pet_Guardian
    std::string display_name;
    std::string class_path;  // "<package>.<class>", what the client spawns
    // Whether that package is in the installed client. A summon of one that
    // is not spawns nothing there, and this server has already learned what
    // that costs: a player handed an actor that never existed sits on a
    // loading screen with no way out but killing the client
    // (world/mount_catalog.h). So, as there, a file that does not say is not
    // believed.
    bool in_client = false;
    // Its Blueprint's own `CollisionCylinder` CapsuleHalfHeight, or the 96 cm
    // every character is built with where the Blueprint keeps its parent's
    // (the Guardian, the Hunter). The Mystic sets 200: stood at a player's
    // 98 cm it was half under the ground (Summoner pass rounds 36-47).
    double capsule_half_height_cm = kDefaultCapsuleHalfHeightCm;

    /// How high its actor stands over the ground: its capsule, unscaled,
    /// plus the clearance every capsule leaves (world/standing_height.h).
    double standing_height_cm() const { return capsule_half_height_cm + kGroundClearanceCm; }
};

class PetCatalog {
public:
    static PetCatalog load(const std::filesystem::path& path) {
        PetCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("pets", nlohmann::json::array())) {
            PetClass pet;
            const auto id = entry.value("effect_id", std::string{});
            if (id.empty()) continue;
            pet.effect_id = std::stoull(id, nullptr, 0);
            pet.name = entry.value("name", std::string{});
            pet.display_name = entry.value("display_name", std::string{});
            pet.class_path = entry.value("class_path", std::string{});
            pet.in_client = entry.value("in_client", false) && !pet.class_path.empty();
            pet.capsule_half_height_cm = entry.value("capsule_half_height", kDefaultCapsuleHalfHeightCm);
            catalog.pets_.push_back(std::move(pet));
        }
        std::sort(catalog.pets_.begin(), catalog.pets_.end(),
                  [](const auto& left, const auto& right) { return left.effect_id < right.effect_id; });
        return catalog;
    }

    bool empty() const { return pets_.empty(); }
    size_t size() const { return pets_.size(); }
    const std::vector<PetClass>& all() const { return pets_; }

    /// The pet an effect summons, or nothing when the effect is not one.
    const PetClass* find(uint64_t effect_id) const {
        const auto it = std::lower_bound(pets_.begin(), pets_.end(), effect_id,
                                         [](const PetClass& pet, uint64_t id) { return pet.effect_id < id; });
        return it != pets_.end() && it->effect_id == effect_id ? &*it : nullptr;
    }

private:
    std::vector<PetClass> pets_;
};

/// A pet with no quarry (Stay, Goto) stops ticking, so the client keeps
/// playing the run it was last told about: one stop update ends it.
inline bool pet_stop_due(bool told_moving, bool has_quarry) { return told_moving && !has_quarry; }
}
