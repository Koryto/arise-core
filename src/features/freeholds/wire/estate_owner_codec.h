#pragma once
// ============================================================================
//  features/freeholds/wire/estate_owner_codec.h
//
//  AAoCGameStateBase.EstateIDToOwnerGuid (client type layout, an `FFMapint64FGuid`,
//  client type layout; protocol notes:36, the leaf-handle row): who owns which freehold estate, a
//  custom-delta FastArray sent as a field record on the GameState channel, the way the node tables are
//  (features/nodes/wire/node_table_codec.h). The field, bit for bit against the captured field record
//  (src/protocol/tools/reference wire vector, 54814 bits, which design generator
//  cuts out of the GameState actor-open: channel 6, packet 28 of fixtures/reference trace):
//
//    [SerializeInt(25, 36), 5 bits][SIP NumPayloadBits = 54785, 24 bits]
//    [1][u32 ArrayReplicationKey = 10736][i32 BaseReplicationKey = 0][u32 NumDeletes = 0][u32 NumChanged = 244]
//    244 x ( [u32 ReplicationID][i64 Key][u32 Owner.A][u32 Owner.B][u32 Owner.C][u32 Owner.D] )      224 bits each
//
//    54785 = 1 + 128 + 244 * 224;  54814 = 5 + 24 + 54785.
//
//  * An item is `Fint64FGuidMapElement` (client type layout): the FastArray item's
//    ReplicationID, then the map's Key and Value. The Key is the estate's design record id (an FFreeholdEstateRecord
//    of Verra_World_Master; design/freehold-estates.json lists the 244 with the ReplicationID each travelled under),
//    the Value an FGuid written as its four u32 leaves.
//  * The ReplicationIDs are 1..244 in an order that is neither the design data's nor sorted by id: the capture
//    fixes which estate is which ReplicationID, and design/freehold-estates.json keeps that order as data.
//  * The Owner is the zero FGuid in all 244 items: nobody owns an estate in the capture. What the guid names is not in
//    it either -- FFreeholdEstateRuntime (client type layout) holds an OwningAccountGuid and
//    an OwningCharacterGuid -- so the codec carries the four leaves as they are.
//  * No capture holds an estate changing hands. A change written here has the shape the node table's changes take
//    (NodeLevels::change_records): one item written whole under its own ReplicationID, the array key one on against
//    the key before, `delta({item}, base + 1, base)`. That is this server's choice, not a read of retail.
// ============================================================================
#include "features/nodes/wire/node_table_codec.h"
#include "protocol/emit/bunch_writer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

/// One item of the map: `Fint64FGuidMapElement`'s ReplicationID, Key and Value (the FGuid in its four leaves).
struct EstateOwner {
    uint32_t replication_id = 0;
    int64_t key = 0;  // the FFreeholdEstateRecord's id
    uint32_t owner_a = 0, owner_b = 0, owner_c = 0, owner_d = 0;
    bool operator==(const EstateOwner&) const = default;
};

class EstateOwnerCodec {
public:
    // ClassNetCache field index, derived as NodeTableCodec::kFieldIndex is: base 18 (13 AActor + 5 AGameStateBase `Net`
    // properties) + 7, EstateIDToOwnerGuid's 0-indexed declaration position in AAoCGameStateBase (protocol notes:149,
    // in the declaration order of :146-152; the doc derives 26 for NodeIDToClientNodeData as 18 + 8 and says "the same
    // arithmetic gives 25, 28, 29 and 32 for the row's other four properties", :153-155). The first SerializeInt of the
    // fixture reads 25 and the walked record has idx 25 = EstateIDToOwnerGuid (:122); the replay's field chain puts 25 ahead of
    // 26 (:122-123).
    static constexpr uint32_t kFieldIndex = 25;
    // The GameState's SerializeInt bound: every field record on this channel is written against the one the node
    // tables use (NodeTableCodec::kFieldMax documents why 36 and what the capture does and does not pin).
    static constexpr uint32_t kFieldMax = NodeTableCodec::kFieldMax;
    // `Fint64FGuidMapElement` on the wire: 32 (ReplicationID) + 64 (Key) + 4 * 32 (the FGuid's leaves).
    static constexpr size_t kItemBits = 224;

    /// The custom-delta field record's payload, `[flag][FastArray delta (header + items)]`: what follows
    /// `[SerializeInt(kFieldIndex, kFieldMax)][SIP NumPayloadBits]` in the record, the part a `FieldRecord`
    /// (protocol/emit/actor_content_block.h) takes as its payload. Flag = 1 as in every GameState field record of the
    /// replay (protocol notes is the client reader that consumes it before the array header).
    /// The whole map is `delta(all, key, 0)` (the capture: key 10736, base 0, 244 items); one change is
    /// `delta({item}, base + 1, base)`. Throws std::invalid_argument for an array key of 0 or above 0x7fffffff, as
    /// NodeTableCodec does (the header is NodeTableCodec::write_array_header). This map never deletes in the capture,
    /// so there is no deleted-ID list.
    static BunchWriter delta(const std::vector<EstateOwner>& items, uint32_t array_key, int32_t base_key);

    struct Delta {
        uint32_t array_key = 0;
        int32_t base_key = 0;
        std::vector<EstateOwner> changed;
    };
    /// A field read back from bit `position` (its SerializeInt) to `end`, for the tests and a log: nothing when it is
    /// not field 25, has a flag other than 1, deletes anything, carries no whole number of items, or does not end where
    /// its size says. `end` may lie past the field's own end (more fields can follow in the block); it may not lie past
    /// the data.
    static std::optional<Delta> read_field(const uint8_t* data, size_t data_len, size_t position, size_t end);

private:
    static void write_item(BunchWriter& out, const EstateOwner& item);
};

}  // namespace aoc::protocol::emit
