#include "net/connection/predicted_use_end.h"

namespace aoc::net {

std::optional<uint64_t> ability_named_by_end(const ClientState& cs, std::optional<int32_t> named) {
    if (!named) return cs.last_trigger_ability ? std::optional<uint64_t>(cs.last_trigger_ability) : std::nullopt;
    for (const auto& [ability, item] : cs.active_ability_items)
        if (static_cast<int32_t>(item) == *named) return ability;
    return std::nullopt;
}

bool ignores_end_for_music(const ClientState& cs, uint64_t ending, bool may_esc_cancel) {
    return ending != 0 && ending == cs.music_ability && !may_esc_cancel;
}

}  // namespace aoc::net
