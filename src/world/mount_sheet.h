#pragma once
// A mount class's stat sheet, computed from the design data the way the
// stat component computes any character's (stats/stat_sheet.h), and the file
// that says what to compute it from (config/mount-stats.json, written by
// tools/mount_stats.py; docs/mounts.md, "Health").
//
// Per class the file names its Blueprint level, its stat lists in the
// StatsComponent's order (CombatStats, then Mount_Base and the kind's own
// list in the class's slots) and its DeathLifespan. The sheet is those lists
// at that level: MaxHealth, HealthRegeneration in and out of combat, the
// mitigations and the rest of what a creature's blow reads of its target.
// A class the file does not name keeps the one sheet every mount had before
// (`MountSheet{}`, the Raptor's 1179 at level 10).
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"
#include "world/mount_vitals.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// One class's entry of config/mount-stats.json.
struct MountStats {
    uint32_t level = 1;
    std::vector<std::string> stat_lists;
    double death_lifespan = 5.0;
    /// The class's AoCCharacterMovement MaxRunSpeed in cm/s, before any MoveSpeedMult; 0 when the file names none. The ride judge holds a
    /// mount on the ground to it (docs/mounts.md "Speeds by class").
    double run_cm_s = 0.0;
    /// MaxSwimSpeed and MaxFlySpeed the same way: what it is held to swimming; a class with no fly speed is no flyer (MountCanFly is set on
    /// Mount_Flying_Base alone, which sets MaxFlySpeed 800), so the ride judge corrects a flight of it (docs/mounts.md "Speeds by class").
    double swim_cm_s = 0.0;
    double fly_cm_s = 0.0;
};

class MountStatsCatalog {
public:
    /// A missing or unreadable file is an empty catalog (`read()` false);
    /// `std::exception`s from a malformed one are the caller's to report.
    static MountStatsCatalog load(const std::filesystem::path& path) {
        MountStatsCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        catalog.read_ = true;
        const auto switches = document.value("switches", nlohmann::json::object());
        catalog.switches_.area_hits = switches.value("area_hits", catalog.switches_.area_hits);
        catalog.switches_.target_standing_mounts =
            switches.value("target_standing_mounts", catalog.switches_.target_standing_mounts);
        catalog.switches_.item_lock = switches.value("item_lock", catalog.switches_.item_lock);
        catalog.switches_.falls = switches.value("falls", catalog.switches_.falls);
        catalog.switches_.combat_with_owner = switches.value("combat_with_owner", catalog.switches_.combat_with_owner);
        catalog.switches_.applicable_types = switches.value("applicable_types", catalog.switches_.applicable_types);
        // Held: items() names the object it walks, and a temporary would be gone by the first step.
        const auto classes = document.value("classes", nlohmann::json::object());
        for (const auto& [path_key, entry] : classes.items()) {
            MountStats stats;
            stats.level = entry.value("level", 1u);
            stats.stat_lists = entry.value("stat_lists", std::vector<std::string>{});
            stats.death_lifespan = entry.value("death_lifespan", 5.0);
            stats.run_cm_s = entry.value("run_cm_s", 0.0);
            stats.swim_cm_s = entry.value("swim_cm_s", 0.0);
            stats.fly_cm_s = entry.value("fly_cm_s", 0.0);
            catalog.classes_.emplace(path_key, std::move(stats));
        }
        // This server's own rule (docs/mounts.md "Speed by rarity"): the speed factor of the summoned item's rarity,
        // entry i for rarity i. A missing key or entry, or one that is no positive number, is 1.0.
        for (const auto& value : document.value("rarity_speed", nlohmann::json::array()))
            catalog.rarity_speed_.push_back(value.is_number() && value.get<double>() > 0.0 ? value.get<double>() : 1.0);
        // The hits a mount is out of reach of, by their ApplicableTypes (tools/mount_hit_types.py): by hit id.
        const auto typed = document.value("typed_hits", nlohmann::json::object());
        for (const auto& [name, entry] : typed.items()) {
            const auto id = std::stoull(entry.at("hit_id").get<std::string>(), nullptr, 16);
            catalog.hit_types_[id] = static_cast<uint8_t>(entry.at("applicable_types").get<unsigned>());
        }
        return catalog;
    }
    bool read() const { return read_; }
    size_t size() const { return classes_.size(); }
    const MountStats* find(const std::string& class_path) const {
        const auto it = classes_.find(class_path);
        return it == classes_.end() ? nullptr : &it->second;
    }
    const MountSwitches& switches() const { return switches_; }
    /// The speed factor of an item of `rarity` (0 Common .. 5 Legendary): the file's entry, 1.0 for one it has none for.
    double rarity_speed(uint8_t rarity) const { return rarity < rarity_speed_.size() ? rarity_speed_[rarity] : 1.0; }
    const std::map<std::string, MountStats>& all() const { return classes_; }
    /// A hit's ApplicableTypes as the file names it; 0 (anyone) for a hit it does not.
    uint8_t applicable_types(uint64_t hit_id) const {
        const auto it = hit_types_.find(hit_id);
        return it == hit_types_.end() ? uint8_t{0} : it->second;
    }
    size_t typed_hits() const { return hit_types_.size(); }

private:
    bool read_ = false;
    std::map<std::string, MountStats> classes_;
    MountSwitches switches_;
    std::map<uint64_t, uint8_t> hit_types_;
    std::vector<double> rarity_speed_;
};

/// The stats a creature's blow reads of whom it strikes (abilities/npc_damage.cpp
/// `npc_target_stats`), kept on the sheet whatever list names them.
inline constexpr const char* kMountDefenceStats[] = {
    "PhysicalMitigation", "MagicalMitigation", "PhysicalEvasion", "MagicalEvasion",
    "PhysicalCriticalAvoidance", "MagicalCriticalAvoidance", "PhysicalCriticalMitigation",
    "MagicalCriticalMitigation", "PhysicalBlockChance", "MagicalBlockChance", "PhysicalBlockMitigation",
    "MagicalBlockMitigation", "Mitigation", "HealthRegeneration", "HealthRegenerationRating", "MitigationRating",
};

/// The class's sheet: its lists at its level, as the stat component reads
/// them. GetOwner and GetInstigator are the mount itself here (a sheet knows
/// one character), which is what CombatStats' StealthLevel and Mount_Base's
/// `GetCharacterLevel(GetOwner())` read in retail's opens -- the mount's own
/// level, not its rider's (movement_mounts pkts 1724, 2235, 2986).
inline MountSheet mount_sheet(const aoc::stats::StatDesignData& data, const MountStats& stats) {
    MountSheet sheet;
    sheet.from_data = true;
    sheet.level = stats.level;
    sheet.death_lifespan = stats.death_lifespan;
    sheet.stat_lists = stats.stat_lists;
    aoc::stats::StatSheetInput input;
    input.level = stats.level;
    input.lists = stats.stat_lists;
    input.in_combat = false;
    aoc::stats::StatSheet out_of_combat(data, input);
    input.in_combat = true;
    aoc::stats::StatSheet in_combat(data, input);
    sheet.max_health = out_of_combat.value("MaxHealth");
    sheet.regen_out_of_combat = out_of_combat.value("HealthRegeneration");
    sheet.regen_in_combat = in_combat.value("HealthRegeneration");
    sheet.physical_mitigation = out_of_combat.value("PhysicalMitigation");
    sheet.magical_mitigation = out_of_combat.value("MagicalMitigation");
    sheet.stealth_level = out_of_combat.value("StealthLevel");
    sheet.character_type = out_of_combat.value("CharacterType");
    sheet.values = out_of_combat.all();
    for (const auto* name : kMountDefenceStats)
        if (const auto* definition = data.definition_named(name))
            sheet.values[definition->id] = out_of_combat.value(definition->id);
    sheet.errors = out_of_combat.errors();
    for (const auto& error : in_combat.errors()) sheet.errors.push_back("(in combat) " + error);
    return sheet;
}

/// The input `mount_sheet` evaluated the sheet's out-of-combat values from: the mount's own level and lists, nothing
/// standing on it. What a formula whose owner is the mount evaluates on -- its FallDamage, which ApplyFallDamage
/// (protocol-ref) evaluates with the mount as owner, instigator and target (protocol-ref-protocol-ref), so
/// `GetStat(GetOwner(), MaxHealth)` is the mount's MaxHealth and `GetEffectCount(GetOwner(), Fall_Damage_Immune)` the
/// mount's effects, not its rider's.
inline aoc::stats::StatSheetInput mount_sheet_input(const MountSheet& sheet) {
    aoc::stats::StatSheetInput input;
    input.level = sheet.level;
    input.lists = sheet.stat_lists;
    input.in_combat = false;
    return input;
}

}  // namespace aoc::world
