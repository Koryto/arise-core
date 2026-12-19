#include "features/actionbar/net/actionbar_updates.h"
#include <algorithm>

namespace aoc::net {

ActionbarUpdates plan_actionbar_updates(
        const std::vector<aoc::protocol::emit::ActionbarSlot>& bar,
        std::span<const aoc::protocol::emit::ActionbarSlot> updates) {
    ActionbarUpdates result;
    result.bar = bar;
    for (const auto& slot : updates) {
        // A negative index names no place. The storage also rejects a
        // negative slot (schema.h, character_actionbar_slot_check).
        if (slot.bank < 0 || slot.slot < 0) {
            ++result.refused;
            continue;
        }
        const auto at = std::find_if(result.bar.begin(), result.bar.end(),
                                    [&](const auto& held) { return held.same_place(slot); });
        if (slot.empty()) {
            if (at != result.bar.end()) result.bar.erase(at);
        } else if (at != result.bar.end()) {
            *at = slot;
        } else if (result.bar.size() >= aoc::protocol::emit::ActionbarCodec::kMaxSlots) {
            ++result.refused;
            continue;
        } else {
            result.bar.push_back(slot);
        }
        const auto accepted = std::find_if(result.accepted.begin(), result.accepted.end(),
                                          [&](const auto& held) { return held.same_place(slot); });
        if (accepted == result.accepted.end()) result.accepted.push_back(slot);
        else *accepted = slot;
    }
    return result;
}

} // namespace aoc::net
