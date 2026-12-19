#pragma once
// What gear enchanting reads out of the client's design data: design/enchanting.json, written by
// design generator from CacheDB.dbc (docs/enchanting.md sections 3, 5, 6 and 7). The one
// level table the 19 item defs share, those defs with their base gold cost, the 15 scroll defs and 6 charm defs,
// the gold-cost multiplier of each item grade, the stats that display as a percentage, the maximum durability
// stat, and the items that carry an enchantment def of any of the three kinds. Plain values and lookups: nothing
// here rolls, charges or decides. No network dependency.
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::enchanting {

/// GameSystemsPlugin.EEnchantmentResult (client type layout): the key of a
/// level's failure weights, and the result the client is told (docs/enchanting.md sections 2 and 5).
enum class EnchantmentResult : uint8_t {
    Failure = 0,
    FailureBreak = 1,
    FailureLevelLoss = 2,
    FailureLevelLossAll = 3,
    EnchantmentCanceled = 4,
    Success = 5,
};

/// One failure outcome of a level and its weight.
struct EnchantmentFailureWeight {
    EnchantmentResult outcome = EnchantmentResult::Failure;
    float weight = 0.0f;
};

/// One row of the level table: the same in all 19 item defs, which make_enchanting.py proves instead of assuming
/// (docs/enchanting.md section 6). The values are the float32s the client computes with.
struct EnchantmentLevel {
    uint32_t target = 0;                            // the level the row raises an item to, 1..20
    float success_chance = 0.0f;                    // SuccessChance
    std::vector<EnchantmentFailureWeight> failure;  // FailureChances, in the record's order (the weighted pick walks them in it)
    float primary_stat_increase = 0.0f;             // PrimaryStatIncrease, 0.01 x target: the share of a stat the level adds (section 7)
};

/// One of the 19 EnchantmentItemDefs, one per slot kind (head, Shoulders, ..., Tool).
struct EnchantmentItemDef {
    uint64_t id = 0;
    std::string name;
    int64_t base_cost = 0;  // GoldCost of target 1, in copper; target n costs base x n (docs/enchanting.md sections 5 and 6)
};

/// The gold cost of a level is multiplied by the multiplier of the item's grade (docs/enchanting.md section 5).
struct EnchantmentGrade {
    uint8_t grade = 0;  // EItemGrade: 0 NG, 1 D, 2 C, 3 B, 4 A, 5 S (client type layout)
    std::string name;
    float cost_multiplier = 0.0f;
};

/// One of the 15 EnchantmentScrollDefs.
struct EnchantmentScrollDef {
    uint64_t id = 0;
    std::string name;
    float cost_reduction = 0.0f;              // the share of the gold cost the scroll waives, 0..1
    int32_t level_increase = 1;               // the levels a success adds
    float success_chance_bonus = 0.0f;        // the level's chance is multiplied by 1 + this
    std::vector<EnchantmentResult> prevents;  // the failure outcomes whose weight folds into FAILURE
};

/// The charm bonus is a TMap<EItemRarity, float> with the rarities Common to Legendary
/// (client type layout, 1168-1181; Artifact, 6, has no entry).
inline constexpr std::size_t kCharmRarities = 6;

/// One of the 6 EnchantmentCharmDefs.
struct EnchantmentCharmDef {
    uint64_t id = 0;
    std::string name;
    std::array<float, kCharmRarities> success_chance_bonus{};  // by the charm's own rarity, Common first
};

/// An item record that names an enchantment def of at least one kind.
struct EnchantingItem {
    std::string name;         // the item record's name
    uint8_t grade = 0;        // EItemGrade, as in EnchantmentGrade
    uint64_t item_def = 0;    // EnchantmentDefId: the EnchantmentItemDef; 0 none
    uint64_t scroll_def = 0;  // EnchantmentScrollDefId: the EnchantmentScrollDef; 0 none
    uint64_t charm_def = 0;   // EnchantmentCharmDefId: the EnchantmentCharmDef; 0 none
    bool equippable = false;     // CanEquip or EquipSlots.Num() > 0 (docs/enchanting.md section 3)
    bool blacklisted = false;    // the record's Blacklisted
    bool no_stat_bonus = false;  // it has GatheringToolData or FishingSizeData: a level adds nothing to its stats (section 7)

    /// docs/enchanting.md section 3 less its quantity-is-1 term, which is the item instance's: the record has an
    /// item def, can be equipped and is not blacklisted.
    bool enchantable() const { return item_def != 0 && equippable && !blacklisted; }
};

/// A default-constructed catalog is empty: no item is enchantable, no item is a scroll or a charm, no level exists and
/// no stat gets a bonus; the server runs on one when design/enchanting.json is missing.
class EnchantingCatalog {
public:
    static constexpr const char* kFile = "enchanting.json";

    /// Throws std::runtime_error when the file cannot be opened or the document is not what the generator writes.
    static EnchantingCatalog load(const std::string& path);
    /// The catalog of `path`; none when no file is there (a design directory older than the feature). A file that is
    /// there and is not what the generator writes still throws, like `load`.
    static std::optional<EnchantingCatalog> load_if_present(const std::string& path);
    static EnchantingCatalog from_json(const std::string& text);

    /// The level table, target 1 first. The row for a target outside 1..max_target() is nullptr.
    const std::vector<EnchantmentLevel>& levels() const { return levels_; }
    const EnchantmentLevel* level(uint32_t target) const;
    uint32_t max_target() const { return static_cast<uint32_t>(levels_.size()); }

    /// By record id; nullptr for an id the file does not list.
    const EnchantingItem* item(uint64_t item_id) const;
    const EnchantmentItemDef* item_def(uint64_t def_id) const;
    const EnchantmentScrollDef* scroll_def(uint64_t def_id) const;
    const EnchantmentCharmDef* charm_def(uint64_t def_id) const;

    const std::map<uint64_t, EnchantingItem>& items() const { return items_; }
    const std::map<uint64_t, EnchantmentItemDef>& item_defs() const { return item_defs_; }
    const std::map<uint64_t, EnchantmentScrollDef>& scroll_defs() const { return scroll_defs_; }
    const std::map<uint64_t, EnchantmentCharmDef>& charm_defs() const { return charm_defs_; }

    /// The gold-cost multiplier of an EItemGrade; none for a grade the equation does not list.
    std::optional<float> grade_multiplier(uint8_t grade) const;
    const std::vector<EnchantmentGrade>& grades() const { return grades_; }

    /// Does the stat display as a percentage (StatTypeDef.bDisplayAsPercentage)? A level adds a share of such a stat
    /// (base x PrimaryStatIncrease); any other stat gets at least as many points as the level (docs/enchanting.md section 7).
    bool is_percent_stat(uint64_t stat_id) const { return percent_stats_.count(stat_id) != 0; }
    const std::set<uint64_t>& percent_stats() const { return percent_stats_; }

    /// The stat a level never adds to (docs/enchanting.md section 7); src/items/item_creation_rules.h names the same id.
    uint64_t max_durability_stat() const { return max_durability_stat_; }

private:
    std::vector<EnchantmentLevel> levels_;
    std::map<uint64_t, EnchantmentItemDef> item_defs_;
    std::map<uint64_t, EnchantmentScrollDef> scroll_defs_;
    std::map<uint64_t, EnchantmentCharmDef> charm_defs_;
    std::vector<EnchantmentGrade> grades_;
    std::set<uint64_t> percent_stats_;
    uint64_t max_durability_stat_ = 0;
    std::map<uint64_t, EnchantingItem> items_;
};

}  // namespace aoc::enchanting
