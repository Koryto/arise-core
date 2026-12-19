#pragma once
// What a weapon brings with it (docs/abilities.md).
//
// The basic attack is not a class ability: the item record names it, and the
// same record names the weapon's skill line -- the id the client reads back
// from `UOwnerInfoComponent::WeaponSkillLineId` to know which weapon it is
// holding. `design generator export` reads both out of the
// client's own design data and writes `weapon-attack-abilities.json`; the
// server looks an equipped weapon up here, so no weapon is ever mapped to an
// attack or a skill line by hand.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include <optional>

namespace aoc::abilities {

struct WeaponAttack {
    uint64_t item_id = 0;
    uint64_t ability_id = 0;      // the WeaponCombo_* record the client triggers
    uint64_t skill_line_id = 0;   // the Weapon_* skill line record
    uint64_t skill_line_type = 0; // its design record type
    std::string name;             // the item record's name
    std::string ability_name;     // the ability record's name
    std::string skill_line_name;  // the skill line record's name
    // FItemRecord.GameplayTags (+0x2D0), distinct from ItemTypeTags.
    // Unread and authored-empty remain distinct; docs/tank-fixes.md.
    std::optional<std::vector<std::string>> gameplay_tags;
};

class WeaponAttackCatalog {
public:
    // Reads the export; a missing file leaves the catalog empty, which means
    // no weapon contributes an attack and only class abilities are known.
    static WeaponAttackCatalog load(const std::filesystem::path& path);

    bool empty() const { return attacks_.empty(); }
    size_t size() const { return attacks_.size(); }

    const WeaponAttack* find(uint64_t item_id) const;

private:
    std::vector<WeaponAttack> attacks_;
};

}  // namespace aoc::abilities
