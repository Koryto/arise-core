#pragma once
// ============================================================================
//  features/nodes/net/node_reputation_replication.h -- what one client's OwnerInfo holds of the character's
//  NodeToPlayerReputation, and what it has to be sent next. The key chain of net/character/wallet_replication.h, for
//  a map of {node -> amount, LastDecayTime} (wire/node_reputation_codec.h, protocol notes):
//
//    * a fresh OwnerInfo is sent the whole map against base 0, each node under its own ReplicationID from 1, under
//      ArrayReplicationKey 1 + the number of nodes (retail: 2 for Wildport alone, test_node_reputation_codec; the
//      Kal Torhum map went out under 4, the key counts what changed before it was sent, and a client takes any key
//      that comes against base 0);
//    * every change after is one key on, against the key before, the changed entry written whole under the ID it
//      already has (3 against 2, 4 against 3, 5 against 4 in the five captured deliveries).
//
//  Pure. The server asks `due` every heartbeat and marks what went out with `sent`; the pawn opening again and a new
//  handshake both `reset` it (a new OwnerInfo holds no map). An empty standing is not sent at all: the component
//  starts with an empty map.
// ============================================================================
#include "features/nodes/data/node_reputation.h"
#include "features/nodes/wire/node_reputation_codec.h"

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace aoc::net {

class NodeReputationReplication {
public:
    using Entry = aoc::protocol::emit::NodeReputationCodec::Entry;
    struct Send {
        uint32_t array_key = 0;
        int32_t base_key = 0;
        std::vector<Entry> changed;
        bool whole = false;  // the first map this component is sent
    };

    /// What the client must be sent to hold `standing` (node -> reputation), or nothing when it holds it already.
    std::optional<Send> due(const std::map<int64_t, aoc::world::NodeReputation>& standing) const {
        Send send;
        if (!key_) {
            if (standing.empty()) return std::nullopt;
            send.whole = true;
            uint32_t id = 0;
            for (const auto& [node, held] : standing) send.changed.push_back({++id, node, held.amount, held.last_decay_time});
            send.array_key = 1 + id;
            return send;
        }
        if (key_ >= kLastKey) return std::nullopt;
        uint32_t next = next_id_;
        for (const auto& [node, now] : standing) {
            const auto held = held_.find(node);
            if (held == held_.end()) send.changed.push_back({next++, node, now.amount, now.last_decay_time});
            else if (held->second.value != now) send.changed.push_back({held->second.id, node, now.amount, now.last_decay_time});
        }
        if (send.changed.empty()) return std::nullopt;
        send.array_key = key_ + 1;
        send.base_key = static_cast<int32_t>(key_);
        return send;
    }

    /// `send` reached the client: it now holds those entries under its key.
    void sent(const Send& send) {
        key_ = send.array_key;
        for (const auto& entry : send.changed) {
            held_[entry.node] = {entry.replication_id, {entry.reputation, entry.last_decay_time}};
            if (entry.replication_id >= next_id_) next_id_ = entry.replication_id + 1;
        }
    }

    /// A new OwnerInfo: it holds no map until it is sent the whole of one.
    void reset() {
        key_ = 0;
        next_id_ = 1;
        held_.clear();
    }

private:
    static constexpr uint32_t kLastKey = 0x7ffffffe;  // past this the int32 key would not hold, as the wallet's
    struct Held {
        uint32_t id = 0;
        aoc::world::NodeReputation value;
    };
    uint32_t key_ = 0;
    uint32_t next_id_ = 1;
    std::map<int64_t, Held> held_;
};

}  // namespace aoc::net
