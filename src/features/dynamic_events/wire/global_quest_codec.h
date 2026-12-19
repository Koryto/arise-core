#pragma once
// GameState custom-delta field 32, `AAoCGameState::ReplicatedGlobalQuestCache` (DESIGN.md 2.1, 2.7; WIRE.md 2.1): the
// live global quests every client is told of, participant or not -- what the map and the minimap draw an event's icon and
// circle from (INFERRED, WIRE.md Q1). An `FGlobalQuestDataArray`, a FastArray of `FGlobalNarrativeInstance`.
//
// The field record is `[SerializeInt(32, 36)][SIP NumBits][payload]`, the bound the GameState's other records use
// (NodeTableCodec::kFieldMax, EstateOwnerCodec::kFieldMax), and the payload the stock FastArray delta
// `[1][u32 ArrayReplicationKey][i32 BaseReplicationKey][u32 nDeleted][u32 nChanged][u32 deleted id]...[changed item]...`
// (EstateOwnerCodec::delta's, NodeTableCodec::write_array_header's order). PROVEN: every field-32 record of the event
// captures parses to its last bit with it (WIRE.md 2.1; the study's gq_dump.py).
//
// A changed item is NOT a flat NetSerialize: it is `[u32 ReplicationID]` and a delta-struct rep layout,
// `[1][SIP handle][value]...[SIP 0]`, the handles absolute and ascending, each the struct's leaf:
//
//   1-4  ParentInstanceGuid A..D  u32 each   zero for an event's root; the root's instance for a stage
//   5-8  InstanceGUID A..D        u32 each   the quest run's instance, the one consumer field 2 and field 4 carry
//   9    RecordId                 u64        the quest record
//   10   GeneralQuestMarker       [1 set][FVector_NetQuantize]: the place's map point + 4000 on z
//   11   ActiveParticipantsCount  i32
//   12   ActivationStartTime      f64        the synchronized clock (ClientSetTime's), the root quest's start
//   13   QuestLocationId          u64
//   14   MapMarkerSize            f32        20000 in every item seen
//
// An add carries all fourteen (a zero parent too: Harbinger Start pkt273, 36 items); a participants change carries 11
// alone (pkt647, pkt113; Goblin event_start pkt190, event_abandoned pkt298); a run's end deletes its id (a stage's:
// event_expired pkt292; a root's is INFERRED -- no capture shows one, WIRE.md Q3). The lead bit is 1 in every item seen;
// what it means is UNKNOWN. The FVector_NetQuantize is QuestCodec's FQuantizedVector (scale 1, header 0x40 | width).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/quest_codec.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::dynamic_events {

/// One FGlobalNarrativeInstance, its fourteen leaves.
struct GlobalQuestItem {
    std::array<uint32_t, 4> parent{};    // handles 1-4
    std::array<uint32_t, 4> instance{};  // handles 5-8
    uint64_t record = 0;                 // 9
    std::optional<protocol::emit::QuestVector> marker;  // 10 (TOptional: unset is the one bit 0)
    int32_t participants = 0;            // 11
    double start = 0;                    // 12
    uint64_t location = 0;               // 13
    float marker_size = 20000.0f;        // 14
    bool operator==(const GlobalQuestItem&) const;
};

/// One changed item of a delta: its ReplicationID, the leaves, and which handles it carries (bit h = handle h).
struct GlobalQuestChange {
    uint32_t id = 0;
    GlobalQuestItem item;
    uint16_t handles = 0;
    bool operator==(const GlobalQuestChange&) const = default;
};

struct GlobalQuestDelta {
    uint32_t array_key = 0;
    int32_t base_key = 0;
    std::vector<uint32_t> deleted;
    std::vector<GlobalQuestChange> changed;
};

class GlobalQuestCodec {
public:
    /// The GameState's ClassNetCache index of ReplicatedGlobalQuestCache, derived as EstateOwnerCodec::kFieldIndex is
    /// (protocol notes: "the same arithmetic gives 25, 28, 29 and 32"), and read as 32 in every capture.
    static constexpr uint32_t kFieldIndex = 32;
    static constexpr uint32_t kFieldMax = 36;
    static constexpr uint32_t kLastHandle = 14;
    /// Every handle (an add, the open's whole list) and the participants alone (a join or a leave).
    static constexpr uint16_t kAllHandles = 0x7ffe;
    static constexpr uint16_t kParticipantsOnly = 1u << 11;
    /// The ArrayReplicationKey a FastArray delta may carry: above 0, at most 0x7fffffff (NodeTableCodec's rule).
    static constexpr uint32_t kLastArrayKey = 0x7fffffffu;

    /// A change that carries `handles` of `item`.
    static GlobalQuestChange change(uint32_t id, const GlobalQuestItem& item, uint16_t handles = kAllHandles) {
        return {id, item, handles};
    }

    /// The field record's payload, `[1][header][deleted ids][items]`: what a FieldRecord
    /// (protocol/emit/actor_content_block.h) takes. The whole list is `delta(key, 0, {}, all)`, the open's (pkt273:
    /// base 0); one change is `delta(base + 1, base, ...)`. Throws std::invalid_argument for an array key of 0 or above
    /// kLastArrayKey, for a handle set with a bit outside 1..14 or none, and for a quantized vector the codec cannot
    /// write.
    static protocol::emit::BunchWriter delta(uint32_t array_key, int32_t base_key, const std::vector<uint32_t>& deleted,
                                             const std::vector<GlobalQuestChange>& changed);
    /// `[SerializeInt(kFieldIndex, kFieldMax)][SIP bits][payload]`: the record as it stands in a block.
    static protocol::emit::BunchWriter record(const protocol::emit::BunchWriter& payload);

    /// A payload read back from bit `position` to `end` (exactly: nothing when a bit is left over, the flag is not 1,
    /// a handle is out of order or unknown, or a value runs past `end`).
    static std::optional<GlobalQuestDelta> read_payload(const uint8_t* data, size_t data_len, size_t position,
                                                        size_t end);
    /// A record read from its SerializeInt at `position`: nothing when it is not field 32 or its payload is not read to
    /// its last bit. `end` may lie past the record (more records can follow); `*record_end` gets where it ends.
    static std::optional<GlobalQuestDelta> read_record(const uint8_t* data, size_t data_len, size_t position, size_t end,
                                                       size_t* record_end = nullptr);

private:
    static void write_item(protocol::emit::BunchWriter& out, const GlobalQuestChange& change);
};

}  // namespace aoc::dynamic_events
