// NodeReputations (features/nodes/net/node_reputations.h) and NodeReputationReplication, without a database: a committed
// grant takes the cache, and the connection's chain sends what retail sends -- the whole map against base 0 under
// 1 + the number of nodes on a fresh OwnerInfo (Wildport's 1500, aoc_tank_dying pkt 3097: key 2), then each change one key on
// under the entry's own ReplicationID (deliver_mining pkt 792 -> 1537: 73980 -> 74646, key 3 against 2 -> 4 against 3).
// (The rows are CharacterPersistence::restore's, read once per login; test_character_persistence holds that.)
// The statement a grant runs in the delivery's transaction is test_node_writes' and test_node_reputation_store's.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/nodes/net/node_reputations.h"

#include <cassert>
#include <iostream>
#include <map>
#include <stdexcept>
#include <vector>

using aoc::net::NodeReputationReplication;
using aoc::net::NodeReputations;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::NodeReputationCodec;
using aoc::world::NodeReputation;

namespace {
constexpr int64_t kKalTorhum = 0x5429e82cbafb002bLL, kWildport = 0x5429e7f7f7100000LL;
constexpr int64_t kTicks = 639049613377020000LL;
constexpr size_t kHeaderBits = 147;  // the OwnerInfo block's own bits before the field (the wallet's, 457 - 310)

std::optional<NodeReputationCodec::Delta> read(const BunchWriter& block) {
    return NodeReputationCodec::read_field(block.data(), (block.bit_pos() + 7) / 8, kHeaderBits, block.bit_pos());
}
}  // namespace

int main() {
    std::map<std::string, NodeReputations::Standing> cache{{"tank", {{kWildport, {1500.0f, kTicks}}}}};
    NodeReputations reputations(
        [&](const std::string& id) -> const NodeReputations::Standing& { return cache[id]; },
        [&](const std::string& id, int64_t node, const NodeReputation& value) { cache[id][node] = value; },
        [](aoc::storage::pg::Session&, const std::string&, int64_t, float, int64_t) { return NodeReputation{}; },
        [] { return kTicks; });

    assert(reputations.amount("tank", kWildport) == 1500.0f && reputations.amount("tank", kKalTorhum) == 0.0f);
    assert(reputations.rank("tank", kWildport) == 0 && reputations.of("anna").empty());
    std::cout << "  [ok] amounts and ranks come from the cache\n";

    // The client's chain: nothing for an empty map, the whole map first, then one change at a time.
    NodeReputationReplication chain;
    std::vector<BunchWriter> sent;
    const auto send = [&](const BunchWriter& block) {
        sent.push_back(block);
        return true;
    };
    assert(reputations.replicate(chain, "anna", 0x1234, send) && sent.empty());
    assert(reputations.replicate(chain, "tank", 0x1234, send) && sent.size() == 1);
    {
        const auto delta = read(sent.back());
        assert(delta && delta->array_key == 2 && delta->base_key == 0);
        assert((delta->changed == std::vector<NodeReputationCodec::Entry>{{1, kWildport, 1500.0f, kTicks}}));
    }
    assert(reputations.replicate(chain, "tank", 0x1234, send) && sent.size() == 1);  // held: nothing owed
    std::cout << "  [ok] the whole map on a fresh OwnerInfo, nothing twice\n";

    // A grant that committed: 666 more at Kal Torhum (a node the client does not hold yet, then the same node again).
    cache["tank"][kKalTorhum] = NodeReputation{73980.0f, kTicks + 7};
    assert(reputations.rank("tank", kKalTorhum) == 3);  // 73980 is a Noble's
    assert(reputations.replicate(chain, "tank", 0x1234, send) && sent.size() == 2);
    {
        const auto delta = read(sent.back());
        assert(delta && delta->array_key == 3 && delta->base_key == 2);
        assert((delta->changed == std::vector<NodeReputationCodec::Entry>{{2, kKalTorhum, 73980.0f, kTicks + 7}}));
    }
    cache["tank"][kKalTorhum] = NodeReputation{74646.0f, kTicks + 7};
    assert(reputations.replicate(chain, "tank", 0x1234, send) && sent.size() == 3);
    {
        const auto delta = read(sent.back());
        assert(delta && delta->array_key == 4 && delta->base_key == 3);
        assert((delta->changed == std::vector<NodeReputationCodec::Entry>{{2, kKalTorhum, 74646.0f, kTicks + 7}}));
    }
    std::cout << "  [ok] a change is one key on, under the entry's own id\n";

    // A failed send stays owed and leaves the chain where it was; a new OwnerInfo is sent the whole map again.
    cache["tank"][kWildport] = NodeReputation{1666.0f, kTicks};
    assert(!reputations.replicate(chain, "tank", 0x1234, [](const BunchWriter&) { return false; }) && sent.size() == 3);
    assert(reputations.replicate(chain, "tank", 0x1234, send) && sent.size() == 4);
    assert(read(sent.back())->array_key == 5 && read(sent.back())->changed.size() == 1);
    chain.reset();
    assert(reputations.replicate(chain, "tank", 0x1234, send) && sent.size() == 5);
    {
        const auto delta = read(sent.back());
        assert(delta && delta->array_key == 3 && delta->base_key == 0 && delta->changed.size() == 2);
        assert(delta->changed[0].node == kWildport && delta->changed[0].replication_id == 1);  // by node, ids from 1
    }
    std::cout << "  [ok] a failed send is owed, a new OwnerInfo is sent the whole map\n";

    // A grant that committed reaches the cache only through `committed`, with what the transaction stored.
    {
        NodeReputations::Standing none;
        std::map<std::string, NodeReputations::Standing> held;
        NodeReputations grants([&](const std::string& id) -> const NodeReputations::Standing& { return held[id]; },
                               [&](const std::string& id, int64_t node, const NodeReputation& value) { held[id][node] = value; },
                               [](aoc::storage::pg::Session&, const std::string&, int64_t, float delta, int64_t ticks) {
                                   return NodeReputation{delta, ticks};
                               },
                               [] { return kTicks; });
        const auto also = grants.grant("bert", kKalTorhum, 666.0f);
        assert(also && grants.amount("bert", kKalTorhum) == 0.0f);
        grants.committed("bert", kKalTorhum);  // nothing was stored (the statement never ran): nothing adopted
        assert(grants.amount("bert", kKalTorhum) == 0.0f);
    }
    std::cout << "  [ok] a grant that did not run changes nothing\n";
    return 0;
}
