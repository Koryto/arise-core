#pragma once
// The layout change a client's single-slot or multi-slot request makes.
// docs/abilities.md, "The action bar".
#include "protocol/emit/actionbar_codec.h"
#include <cstddef>
#include <span>
#include <vector>

namespace aoc::net {

struct ActionbarUpdates {
    std::vector<aoc::protocol::emit::ActionbarSlot> bar;
    // The final accepted value of each place, for the skill-to-ability reply.
    std::vector<aoc::protocol::emit::ActionbarSlot> accepted;
    size_t refused = 0;
};

// The requests run in order against a copy. A bad place or a new place past
// the codec's capacity is skipped; later clears/replacements can still fit.
ActionbarUpdates plan_actionbar_updates(
    const std::vector<aoc::protocol::emit::ActionbarSlot>& bar,
    std::span<const aoc::protocol::emit::ActionbarSlot> updates);

} // namespace aoc::net
