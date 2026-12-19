#pragma once
// ============================================================================
//  features/nodes/wire/node_reputation_codec.h
//
//  UOwnerInfoComponent::NodeToPlayerReputation (handle 62, client type layout, protocol notes
//  "UOwnerInfoComponent"): an FFMapint64FNTPREntry (client type layout), an Intrepid fast map of
//  {FNTPREntry Value {int64 NodeGuid; float Reputation; int64 LastDecayTime}; int64 Key} (structs.hpp:43394-43410),
//  replicated to the owner as the component's custom-delta field 13 -- the 12th of UOwnerInfoComponent's 31 net properties
//  after UActorComponent's two (bReplicates, bIsActive), the way Currencies is 27 (protocol/emit/wallet_codec.h; the five
//  bits of SerializeInt(13, 33) read 1,0,1,1,0 in every capture below). The field, bit for bit against seven retail
//  fields (test_node_reputation_codec; extract_node_reputation_fixtures.py cuts them from the UDP payloads, 406 bits each):
//
//    [SerializeInt(13, 33), 5 bits][SIP payload bits (385 for one entry)]
//    [1][u32 ArrayReplicationKey][i32 BaseReplicationKey][u32 0 deleted][u32 n changed]
//    n x ( [u32 ReplicationID][i64 NodeGuid][f32 Reputation][i64 LastDecayTime][i64 Key = NodeGuid] )
//
//  * The Key repeats the NodeGuid in all seven (a node is the map's identity); the item is NodeGuid, Reputation,
//    LastDecayTime in the struct's own order, with the 4 padding bytes after Reputation not on the wire.
//  * The nodes are city-node design ids (design/city-nodes.json: 0x5429e82cbafb002b Kal Torhum's, 0x5429e7f7f7100000
//    Wildport's).
//  * Reputation is an IEEE float: 1500.0 (aoc_tank_dying pkt 3097, Wildport), 72620.0 (metalworking_construction_crates
//    pkt 4042, Kal Torhum) and 100000.0 (aoc_tank_caravans pkt 8829) in the whole maps; 73980 -> 74646 (deliver_mining
//    pkt 792, 1537) and 73286 -> 73952 -> 74618 (metalworking pkt 24681, 25454, 26041) in the deltas: each construction
//    crate delivered adds 666 and nothing else in the entry changes (LastDecayTime is the same in all three metalworking
//    fields, and in both mining ones).
//  * A change is the entry written whole, under its own ReplicationID (1 in all five deltas) with the array key one on
//    against the key before (3 against 2, 4 against 3, 5 against 4); a whole map is sent against base 0 on a fresh
//    OwnerInfo. The same chain as the wallet's (net/character/wallet_replication.h), which NodeReputationReplication keeps.
//  * LastDecayTime is .NET ticks of UTC (100 ns since 0001-01-01: 639049613377020000 is 2026-01-25 18:08:57.702).
//
//  The delivery frames carry this field on the pawn's OwnerInfo block ahead of the wallet's field 27 (the Node_Currency
//  +11 of the same reward); this server sends them as two blocks.
// ============================================================================
#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

class NodeReputationCodec {
public:
    // The field's index and the class's field count (as WalletCodec: 31 properties + 2 of UActorComponent, no functions).
    static constexpr uint32_t kField = 13, kFieldMax = 33;

    /// One item of the fast map.
    struct Entry {
        uint32_t replication_id = 0;
        int64_t node = 0;              // NodeGuid, and the Key
        float reputation = 0;          // Value.Reputation
        int64_t last_decay_time = 0;   // Value.LastDecayTime, .NET ticks
        bool operator==(const Entry&) const = default;
    };

    /// The field: its index, its size, and the fast map delta taking the client from `base_key` to `array_key`.
    static BunchWriter field(uint32_t array_key, int32_t base_key, const std::vector<Entry>& changed);

    /// The whole block on the pawn's OwnerInfo sub-object (the guid is this server's own, its object id alone).
    static BunchWriter block(uint64_t owner_info_guid, uint32_t array_key, int32_t base_key,
                             const std::vector<Entry>& changed);

    struct Delta {
        uint32_t array_key = 0;
        int32_t base_key = 0;
        std::vector<Entry> changed;
    };
    /// A field read back from bit `position` (its SerializeInt) to `end`, for the tests and a log: nothing when it is
    /// not field 13, deletes anything, or does not end where its size says.
    static std::optional<Delta> read_field(const uint8_t* data, size_t data_len, size_t position, size_t end);
};

}  // namespace aoc::protocol::emit
