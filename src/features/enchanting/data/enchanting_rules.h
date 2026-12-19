#pragma once
// The decisions of one enchant attempt, from EnchantingCatalog and plain values
// (docs/enchanting.md sections 3-6). The caller owns the items, rolls and effects.
#include "features/enchanting/data/enchanting_catalog.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::enchanting {

/// Why an attempt gets no roll: a row of docs/enchanting.md section 4, or one of its lookup failures.
enum class EnchantRefusal : uint8_t {
    ItemNotEnchantable,  // section 4: unknown record, no item def, not equippable, or quantity not 1
    ItemBlacklisted,     // section 4: the item record is blacklisted
    ScrollInvalid,       // section 4: unknown record or no scroll def
    ScrollBlacklisted,   // section 4: the scroll record is blacklisted
    CharmWithoutDef,     // section 4: a charm was given but has no charm def
    CharmBlacklisted,    // section 4: the charm record is blacklisted
    ScrollGradeTooLow,   // section 4: scroll grade is below item grade
    AtMaxLevel,          // section 4: no next level entry
    CharmGradeTooLow,    // section 4: charm grade is below item grade
    NoCost,              // section 4: no grade multiplier, or a negative cost product
};

/// The caller's item records and instance values (docs/enchanting.md sections 3 and 4).
struct EnchantRequest {
    uint64_t item_id = 0;
    uint32_t item_level = 0;
    uint32_t item_quantity = 1;
    uint64_t scroll_id = 0;
    bool has_charm = false;    // a charm guid absent from the backpack counts as no charm (section 4)
    uint64_t charm_id = 0;
    uint8_t charm_rarity = 0;  // EItemRarity of the charm item, 0 Common through 6 Artifact (section 5)
};

/// The lookup's values for a roll (docs/enchanting.md sections 4 and 5).
struct EnchantLookup {
    uint32_t level = 0;          // current item level, 0..19
    float chance = 0.0f;
    int64_t cost = 0;            // copper
    int32_t level_increase = 1;  // scroll's LevelIncrease
    std::vector<EnchantmentFailureWeight> failure;  // after scroll prevention, in record order
};

/// A refusal leaves lookup without meaning (docs/enchanting.md section 4).
struct EnchantLookupResult {
    std::optional<EnchantRefusal> refusal;
    EnchantLookup lookup;
};

/// The result and item change decided by a roll (docs/enchanting.md section 5).
struct EnchantOutcome {
    EnchantmentResult result = EnchantmentResult::Failure;
    uint32_t new_level = 0;   // FailureBreak retains the old level here
    int32_t gain = 0;         // value sent in 176
    bool item_removed = false;
};

class EnchantingRules {
public:
    static constexpr uint32_t kMaxLevel = 20;

    /// The catalog must outlive these rules.
    explicit EnchantingRules(const EnchantingCatalog& catalog);

    /// The increase to one computed item stat (docs/enchanting.md section 7).
    float stat_bonus(uint64_t item_id, uint32_t level, uint64_t stat_id, float base) const;

    /// Check in the server body's order, then calculate the menu's preview (docs/enchanting.md sections 4 and 5).
    EnchantLookupResult lookup(const EnchantRequest& request) const;

    /// The first 15-bit draw, scaled to [0.0001, 1] (docs/enchanting.md section 5).
    static float roll(uint32_t rand15);

    /// The second 15-bit draw, scaled across the failure weights (docs/enchanting.md section 5).
    static float failure_pick(const EnchantLookup& lookup, uint32_t rand15);

    /// Apply the success draw and, on failure, the weighted pick (docs/enchanting.md section 5).
    static EnchantOutcome resolve(const EnchantLookup& lookup, uint32_t roll_rand15, uint32_t pick_rand15);

private:
    const EnchantingCatalog& catalog_;
};

/// The text key docs/enchanting.md section 4 gives a refusal, or nullptr when it gives none. The 176 every refusal
/// answers is EnchantingService's.
const char* message_key_for(EnchantRefusal refusal);

}  // namespace aoc::enchanting
