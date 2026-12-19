#include "features/enchanting/data/enchanting_rules.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace aoc::enchanting {

namespace {

bool prevents(const EnchantmentScrollDef& scroll, EnchantmentResult outcome) {
    return std::find(scroll.prevents.begin(), scroll.prevents.end(), outcome) != scroll.prevents.end();
}

}  // namespace

const char* message_key_for(EnchantRefusal refusal) {
    // docs/enchanting.md section 4: only blacklisting has a text.
    switch (refusal) {
    case EnchantRefusal::ItemBlacklisted:
        return "Economy/EnchantmentTargetDisabled";
    case EnchantRefusal::ScrollBlacklisted:
        return "Economy/EnchantmentConsumableDisabled";
    case EnchantRefusal::CharmBlacklisted:
        return "Economy/EnchantmentCharmDisabled";
    default:
        return nullptr;
    }
}

EnchantingRules::EnchantingRules(const EnchantingCatalog& catalog) : catalog_(catalog) {}

float EnchantingRules::stat_bonus(uint64_t item_id, uint32_t level, uint64_t stat_id, float base) const {
    if (level == 0 || stat_id == catalog_.max_durability_stat()) return 0.0f;
    const auto* row = catalog_.level(level);
    const auto* item = catalog_.item(item_id);
    if (row == nullptr || item == nullptr || item->item_def == 0 ||
        catalog_.item_def(item->item_def) == nullptr || !item->equippable || item->no_stat_bonus) return 0.0f;
    const float increase = row->primary_stat_increase;
    if (catalog_.is_percent_stat(stat_id)) return base * increase;
    const float sign = base > 0.0f ? 1.0f : base < 0.0f ? -1.0f : 0.0f;
    return sign * (std::max)(std::floor(std::fabs(base) * increase), static_cast<float>(level));
}

EnchantLookupResult EnchantingRules::lookup(const EnchantRequest& request) const {
    // docs/enchanting.md sections 3 and 4: item, scroll, charm, then the lookup's grade, level and cost checks.
    const EnchantingItem* item = catalog_.item(request.item_id);
    if (item == nullptr || !item->enchantable() || request.item_quantity != 1)
        return {item != nullptr && item->blacklisted ? EnchantRefusal::ItemBlacklisted
                                                      : EnchantRefusal::ItemNotEnchantable, EnchantLookup{}};
    const EnchantmentItemDef* item_def = catalog_.item_def(item->item_def);
    if (item_def == nullptr) return {EnchantRefusal::ItemNotEnchantable, EnchantLookup{}};

    const EnchantingItem* scroll = catalog_.item(request.scroll_id);
    if (scroll == nullptr || scroll->scroll_def == 0) return {EnchantRefusal::ScrollInvalid, EnchantLookup{}};
    if (scroll->blacklisted) return {EnchantRefusal::ScrollBlacklisted, EnchantLookup{}};
    const EnchantmentScrollDef* scroll_def = catalog_.scroll_def(scroll->scroll_def);
    if (scroll_def == nullptr) return {EnchantRefusal::ScrollInvalid, EnchantLookup{}};

    const EnchantingItem* charm = nullptr;
    const EnchantmentCharmDef* charm_def = nullptr;
    if (request.has_charm) {
        charm = catalog_.item(request.charm_id);
        if (charm == nullptr || charm->charm_def == 0) return {EnchantRefusal::CharmWithoutDef, EnchantLookup{}};
        if (charm->blacklisted) return {EnchantRefusal::CharmBlacklisted, EnchantLookup{}};
        charm_def = catalog_.charm_def(charm->charm_def);
        if (charm_def == nullptr) return {EnchantRefusal::CharmWithoutDef, EnchantLookup{}};
    }

    // docs/enchanting.md section 4, protocol-ref-protocol-ref: this order decides which lookup failure wins.
    if (scroll->grade < item->grade) return {EnchantRefusal::ScrollGradeTooLow, EnchantLookup{}};
    const EnchantmentLevel* level = request.item_level == std::numeric_limits<uint32_t>::max()
        ? nullptr : catalog_.level(request.item_level + 1);
    if (level == nullptr) return {EnchantRefusal::AtMaxLevel, EnchantLookup{}};
    if (charm != nullptr && charm->grade < item->grade)
        return {EnchantRefusal::CharmGradeTooLow, EnchantLookup{}};
    const std::optional<float> multiplier = catalog_.grade_multiplier(item->grade);
    if (!multiplier) return {EnchantRefusal::NoCost, EnchantLookup{}};
    const float share = 1.0f - scroll_def->cost_reduction;
    if (share * *multiplier < 0.0f) return {EnchantRefusal::NoCost, EnchantLookup{}};

    EnchantLookup found;
    found.level = request.item_level;
    found.level_increase = scroll_def->level_increase;
    // protocol-ref-protocol-ref (docs/enchanting.md section 5): float32 multiplication precedes the charm addition.
    // The volatile intermediate keeps the client's separate float32 rounding if the compiler can contract operations.
    volatile float base_chance = (scroll_def->success_chance_bonus + 1.0f) * level->success_chance;
    found.chance = base_chance;
    if (charm_def != nullptr && request.charm_rarity < kCharmRarities)
        found.chance += charm_def->success_chance_bonus[request.charm_rarity];

    // protocol-ref, protocol-ref, protocol-ref and protocol-ref-protocol-ref (docs/enchanting.md
    // sections 5 and 6): GoldCost is int32; the multiplier, share and product are float32. UE's
    // CeilToInt form equals ceil of this float32 product for all 4,800 table combinations.
    const int32_t gold_cost = static_cast<int32_t>(item_def->base_cost * static_cast<int64_t>(level->target));
    const float product = (*multiplier * share) * static_cast<float>(gold_cost);
    found.cost = static_cast<int64_t>(std::ceil(product));

    // protocol-ref-protocol-ref (docs/enchanting.md section 5): fold prevented weights into FAILURE
    // while retaining the order of the other entries. Appending a missing FAILURE is this server's
    // choice; the client data has one in every level.
    float failure_weight = 0.0f;
    for (const EnchantmentFailureWeight& entry : level->failure)
        if (entry.outcome == EnchantmentResult::Failure) {
            failure_weight = entry.weight;
            break;
        }
    for (const EnchantmentFailureWeight& entry : level->failure) {
        if (entry.outcome != EnchantmentResult::Failure && prevents(*scroll_def, entry.outcome))
            failure_weight += entry.weight;
        else
            found.failure.push_back(entry);
    }
    const auto failure = std::find_if(found.failure.begin(), found.failure.end(), [](const EnchantmentFailureWeight& entry) {
        return entry.outcome == EnchantmentResult::Failure;
    });
    if (failure == found.failure.end()) found.failure.push_back({EnchantmentResult::Failure, failure_weight});
    else failure->weight = failure_weight;
    return {std::nullopt, found};
}

float EnchantingRules::roll(uint32_t rand15) {
    // protocol-ref-protocol-ref (docs/enchanting.md section 5): rand() & 0x7fff and float32 constants.
    // The intermediate retains the client's separate multiplication and addition rounding.
    constexpr float kRollScale = 3.05154572e-05f;
    constexpr float kRollFloor = 0.0001f;
    volatile float scaled = static_cast<float>(rand15 & 0x7fffU) * kRollScale;
    return scaled + kRollFloor;
}

float EnchantingRules::failure_pick(const EnchantLookup& lookup, uint32_t rand15) {
    // protocol-ref-protocol-ref (docs/enchanting.md section 5): sum and scale in float32, in record order.
    // Intermediates retain the client's separate multiplication and addition rounding.
    float total = 0.0f;
    for (const EnchantmentFailureWeight& entry : lookup.failure) total += entry.weight;
    constexpr float kPickScale = 3.05185094e-05f;
    const float span = total - 0.0001f;
    volatile float draw_in_span = static_cast<float>(rand15 & 0x7fffU) * span;
    volatile float scaled = draw_in_span * kPickScale;
    return scaled + 0.0001f;
}

EnchantOutcome EnchantingRules::resolve(const EnchantLookup& lookup, uint32_t roll_rand15, uint32_t pick_rand15) {
    EnchantOutcome outcome;
    outcome.new_level = lookup.level;
    // protocol-ref-protocol-ref (docs/enchanting.md section 5): equal rolls succeed; the reported gain
    // is LevelIncrease even when the new level is capped at 20.
    if (lookup.chance >= roll(roll_rand15)) {
        outcome.result = EnchantmentResult::Success;
        const int64_t raised = static_cast<int64_t>(lookup.level) + lookup.level_increase;
        outcome.new_level = static_cast<uint32_t>((std::min)(static_cast<int64_t>(kMaxLevel), raised));
        outcome.gain = lookup.level_increase;
        return outcome;
    }

    // protocol-ref-protocol-ref (docs/enchanting.md section 5): the first cumulative weight
    // reaching the pick wins, and an unreached pick defaults to FAILURE.
    const float pick = failure_pick(lookup, pick_rand15);
    float sum = 0.0f;
    for (const EnchantmentFailureWeight& entry : lookup.failure) {
        sum += entry.weight;
        if (pick <= sum) {
            outcome.result = entry.outcome;
            break;
        }
    }

    // protocol-ref-protocol-ref and protocol-ref-protocol-ref (docs/enchanting.md section 5).
    switch (outcome.result) {
    case EnchantmentResult::FailureBreak:
        outcome.item_removed = true;
        break;
    case EnchantmentResult::FailureLevelLoss:
        outcome.new_level = lookup.level > 1 ? lookup.level - 1 : 0;
        outcome.gain = -1;
        break;
    case EnchantmentResult::FailureLevelLossAll:
        outcome.new_level = 0;
        outcome.gain = -static_cast<int32_t>(lookup.level);
        break;
    default:
        break;
    }
    return outcome;
}

}  // namespace aoc::enchanting
