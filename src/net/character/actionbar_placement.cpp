// The bar's free-slot walk and the Drop Crate button's place; the header's file comment explains them.
#include "net/character/actionbar_placement.h"
#include "world/dropped_crates.h"
#include <algorithm>

namespace aoc::net {

int32_t free_bar_slot(const std::vector<aoc::protocol::emit::ActionbarSlot>& bar, int32_t bank, int32_t from) {
    int32_t slot = from;
    while (std::any_of(bar.begin(), bar.end(), [&](const aoc::protocol::emit::ActionbarSlot& held) {
               return held.bank == bank && held.slot == slot; }))
        ++slot;
    return slot;
}

namespace {

bool holds_drop_crate(const std::vector<aoc::protocol::emit::ActionbarSlot>& bar) {
    return std::any_of(bar.begin(), bar.end(), [](const aoc::protocol::emit::ActionbarSlot& held) {
        return held.ability_id == aoc::world::kDropCrateAbility; });
}

} // namespace

bool drop_crate_bar_is_full(const std::vector<aoc::protocol::emit::ActionbarSlot>& bar) {
    return !holds_drop_crate(bar) && free_bar_slot(bar, kDropCrateBank, 0) > kDropCrateLastSlot;
}

std::optional<aoc::protocol::emit::ActionbarSlot> drop_crate_bar_slot(
        const std::vector<aoc::protocol::emit::ActionbarSlot>& bar) {
    if (holds_drop_crate(bar)) return std::nullopt;
    const int32_t slot = free_bar_slot(bar, kDropCrateBank, 0);
    if (slot > kDropCrateLastSlot) return std::nullopt;   // drop_crate_bar_is_full's case, walked once
    aoc::protocol::emit::ActionbarSlot button;
    button.bank = kDropCrateBank;
    button.slot = slot;
    button.use_type = kActionbarUseAbility;
    button.instigator = aoc::protocol::emit::ActionbarCodec::kInstigatorPlayer;
    button.ability_id = aoc::world::kDropCrateAbility;
    return button;
}

} // namespace aoc::net
