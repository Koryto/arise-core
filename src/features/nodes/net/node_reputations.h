#pragma once
// A character's reputation with each node at runtime (protocol notes "NodeToPlayerReputation"): the cache is
// CharacterPersistence's, filled once per login by `restore` next to the wallet and the node roles, so nothing here reads the
// database and nothing polls it. A grant is the companion of the transaction that earns it (`grant`, a statement run after
// the crate's removal and the plot's row, docs/persistence.md "Node writes"); `committed` hands what that statement stored to
// the cache once the commit has happened, and `replicate` sends the connection what its client does not hold. The amounts
// retail grants are the callers': this component only adds.
//
// Threads: every call is made under the server's client_mu_.
#include "features/nodes/data/node_reputation.h"
#include "features/nodes/data/node_reputation_ranks.h"
#include "features/nodes/net/node_reputation_replication.h"
#include "protocol/emit/bunch_writer.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>

namespace aoc::net {

class NodeReputations {
public:
    using Standing = std::map<int64_t, aoc::world::NodeReputation>;
    /// The character's cached standing (CharacterPersistence::node_reputation) and how it takes a committed grant
    /// (CharacterPersistence::adopt_node_reputation).
    using Cache = std::function<const Standing&(const std::string& character_id)>;
    using Adopt = std::function<void(const std::string& character_id, int64_t node, const aoc::world::NodeReputation&)>;
    /// Adds `delta` inside the caller's transaction, returns what is stored (NodeReputationStore::add).
    using Adder = std::function<aoc::world::NodeReputation(aoc::storage::pg::Session&, const std::string& character_id,
                                                           int64_t node, float delta, int64_t now_ticks)>;
    using Also = std::function<void(aoc::storage::pg::Session&)>;
    using Clock = std::function<int64_t()>;  // .NET ticks, the unit of LastDecayTime

    NodeReputations(Cache cache, Adopt adopt, Adder add, Clock now_ticks)
        : cache_(std::move(cache)), adopt_(std::move(adopt)), add_(std::move(add)), now_ticks_(std::move(now_ticks)) {}

    const Standing& of(const std::string& character_id) const { return cache_(character_id); }

    float amount(const std::string& character_id, int64_t node) const {
        const auto& all = of(character_id);
        const auto it = all.find(node);
        return it == all.end() ? 0.0f : it->second.amount;
    }
    /// ENodeReputationRank of the character at `node` (data/node_reputation_ranks.h): 0 Peasant .. 4 Aristocrat.
    uint8_t rank(const std::string& character_id, int64_t node) const;

    /// The grant as work for the caller's transaction. Run in it, the statement stores the sum; call `committed` after
    /// the commit, and never when the transaction rolled back.
    Also grant(const std::string& character_id, int64_t node, float delta);
    /// The transaction of `grant(character_id, node, ...)` committed: memory takes the stored standing.
    void committed(const std::string& character_id, int64_t node);

    using SendBlock = std::function<bool(const aoc::protocol::emit::BunchWriter& block)>;
    /// Sends `chain`'s client what it does not hold of the character's standing, as one block on the OwnerInfo of
    /// `owner_info_guid`. True when nothing was owed or the block went out; false when the send failed (it stays owed).
    /// `description` is filled with what went out, for the log.
    bool replicate(NodeReputationReplication& chain, const std::string& character_id, uint64_t owner_info_guid,
                   const SendBlock& send, std::string* description = nullptr);

private:
    Cache cache_;
    Adopt adopt_;
    Adder add_;
    Clock now_ticks_;
    std::map<std::pair<std::string, int64_t>, aoc::world::NodeReputation> pending_;  // stored by a grant, not yet committed
};

}  // namespace aoc::net
