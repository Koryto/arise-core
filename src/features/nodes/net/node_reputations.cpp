#include "features/nodes/net/node_reputations.h"

#include "features/nodes/data/node_reputation_ranks.h"

#include <fmt/format.h>

namespace aoc::net {

uint8_t NodeReputations::rank(const std::string& character_id, int64_t node) const {
    return aoc::world::reputation_rank(amount(character_id, node));
}

NodeReputations::Also NodeReputations::grant(const std::string& character_id, int64_t node, float delta) {
    return [this, character_id, node, delta](aoc::storage::pg::Session& session) {
        pending_[{character_id, node}] = add_(session, character_id, node, delta, now_ticks_());
    };
}

void NodeReputations::committed(const std::string& character_id, int64_t node) {
    const auto it = pending_.find({character_id, node});
    if (it == pending_.end()) return;
    adopt_(character_id, node, it->second);
    pending_.erase(it);
}

bool NodeReputations::replicate(NodeReputationReplication& chain, const std::string& character_id,
                                uint64_t owner_info_guid, const SendBlock& send, std::string* description) {
    const auto due = chain.due(of(character_id));
    if (!due) return true;
    if (!send(aoc::protocol::emit::NodeReputationCodec::block(owner_info_guid, due->array_key, due->base_key,
                                                              due->changed)))
        return false;
    chain.sent(*due);
    if (description) {
        for (const auto& entry : due->changed)
            *description += (description->empty() ? "" : ", ") + fmt::format("{:#x} -> {}", static_cast<uint64_t>(entry.node),
                                                                              entry.reputation);
        *description = fmt::format("{} map, key {} against {}: {}", due->whole ? "whole" : "changed", due->array_key,
                                   due->base_key, *description);
    }
    return true;
}

}  // namespace aoc::net
