#pragma once
// The pure half of a gathering harvest's overflow: what goes on the ground
// LootPile when the rolled reward does not fit the harvester's bags, and
// where that pile opens (docs/gathering-wire.md "Ground LootPile").
// `GameServer::grant_gathering_reward` (game_server_gathering.inl) owns the
// grant and the spawn; these two helpers are the decisions in between, kept
// here so they can be tested without a server (src/tests/test_gathering_overflow.cpp).
//
// The rule this enforces (task t_a12ceaa2): a rolled item the bags cannot
// take -- a full bag (grant_up_to's own partial grant), no worn bag that
// accepts it, a full backpack for a non-resource item -- is never simply
// dropped. It goes on a pile owned by the harvester, up for the configured
// AOC_LOOT_PILE_SECONDS (default LootPile::kDefaultExpirySeconds) -- emulator
// policy, since no capture shows retail's rule. A hunting-carcass harvest
// shares this path (finish_gathering). The other grant paths already keep
// what does not fit: mob loot stays on the corpse, a processing roll stays
// on its job, a station craft is refused before anything is taken.
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "world/gathering/gathering.h"
#include "world/loot_pile.h"

namespace aoc::world {

/// Where the overflow pile opens, and whether that spot is the harvester's
/// own (in which case the caller drops it to the feet and says so in its log).
struct GatheringOverflowSpot {
    std::array<double, 3> at{};
    bool at_harvester = false;
};

/// First of: the caller's own resolved spot (the harvested instance or the
/// carcass), the harvester's live position, the harvester's last saved
/// position. A caller-resolved spot needs no harvester position at all --
/// the earlier "gate on position_current regardless" rule dropped the whole
/// remainder for a harvester whose live position was momentarily unknown.
/// `feet_offset_cm` is subtracted from z only for a harvester-derived spot.
/// nullopt only when none of the three is known.
inline std::optional<GatheringOverflowSpot> gathering_overflow_spot(
        const std::optional<std::array<double, 3>>& pile_position,
        const std::optional<std::array<double, 3>>& position_current,
        const std::optional<std::array<double, 3>>& position_last_saved,
        double feet_offset_cm) {
    if (pile_position) return GatheringOverflowSpot{*pile_position, false};
    const auto& harvester = position_current ? position_current : position_last_saved;
    if (!harvester) return std::nullopt;
    auto at = *harvester;
    at[2] -= feet_offset_cm;
    return GatheringOverflowSpot{at, true};
}

/// The pile's slots, in roll order. Two leftovers of the same item and
/// quality are added together first; a zero-quantity leftover is not a slot
/// at all. Each item's total is then cut into slots of at most
/// `max_stack(item_id)` (EquipmentService::max_stack_of, the item's own
/// MaxStackSize; 0 counts as 1): a take grants a slot's whole quantity as
/// one stack (handle_loot_request_element -> grant_item), and grant_item
/// refuses a quantity over the stack limit, so a larger slot could never be
/// taken back. The base limit is the smallest any bag allows (stack bonuses
/// only add, items/stack_size_rule.h). Every slot gets its own fresh
/// instance id from `new_instance_id`.
inline std::map<uint32_t, LootPileItem> gathering_overflow_pile_items(
        const std::vector<RolledItem>& unfit, const std::function<uint32_t(uint64_t)>& max_stack,
        const std::function<std::string()>& new_instance_id) {
    std::vector<RolledItem> totals;
    for (const auto& item : unfit) {
        if (!item.quantity) continue;
        auto same = std::find_if(totals.begin(), totals.end(), [&](const RolledItem& total) {
            return total.item_id == item.item_id && total.quality == item.quality;
        });
        if (same != totals.end())
            same->quantity += item.quantity;
        else
            totals.push_back(item);
    }
    std::map<uint32_t, LootPileItem> items;
    uint32_t next_slot = 0;
    for (const auto& total : totals) {
        const uint32_t limit = std::max<uint32_t>(1, max_stack(total.item_id));
        for (uint32_t left = total.quantity; left;) {
            LootPileItem pile_item;
            pile_item.variant = {total.item_id, 0};
            pile_item.quantity = std::min(left, limit);
            pile_item.quality = total.quality;
            pile_item.instance_id = new_instance_id();
            left -= pile_item.quantity;
            items.emplace(next_slot++, std::move(pile_item));
        }
    }
    return items;
}

}  // namespace aoc::world
