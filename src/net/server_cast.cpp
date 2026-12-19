#include "net/server_cast.h"

namespace aoc::net {

protocol::emit::ActiveAbility ServerCasts::started(protocol::emit::ActiveAbility confirmation,
                                                   const protocol::emit::ObjectReference& montage) {
    confirmation.montage = montage;
    confirmation.branch_predicted = false;
    confirmation.montage_position = 0.0f;
    confirmation.may_jump = false;
    return confirmation;
}

protocol::emit::ActiveAbility ServerCasts::ended(protocol::emit::ActiveAbility last, int32_t counter) {
    last.montage = {};
    last.animation_counter = counter;
    return last;
}

void ServerCasts::remember(uint64_t ability_id, uint32_t item_id, const protocol::emit::ActiveAbility& sent) {
    running_[ability_id] = {item_id, sent};
}

std::optional<ServerCasts::Ending> ServerCasts::take(uint64_t ability_id) {
    const auto it = running_.find(ability_id);
    if (it == running_.end()) return std::nullopt;
    auto out = it->second;
    running_.erase(it);
    return out;
}

}  // namespace aoc::net
