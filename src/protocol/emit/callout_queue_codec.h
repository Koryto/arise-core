#pragma once
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/item_instance_codec.h"
#include <array>
#include <cstdint>
#include <string>

namespace aoc::protocol::emit {

// AAoCPlayerController.CalloutQueueReplication -- a custom-delta FastMap of
// FFGuidFCalloutQueueInfoMapElement (client type layout-
// 13400), controller field 115. Only the text-message shape (ECalloutType
// General) is built here; the second item pkt 904 also carries -- a
// localized node-XP toast with FormatArgs -- is not implemented
// (docs/gathering-wire.md "Bag full: callout instead of loot").
struct CalloutQueueItem {
    uint32_t replication_id = 0;
    std::string message;
    uint64_t creation_time_ticks = 0;    // .NET ticks, 100ns since 0001-01-01
    std::array<uint32_t, 4> key{};       // FGuid A/B/C/D, random per callout
};

class CalloutQueueCodec {
public:
    // controller_rpc_block's field index (game_server.h ~2621-2633); bound
    // by kControllerFieldMax there.
    static constexpr uint32_t kField = 115;

    // One FFGuidFCalloutQueueInfoMapElement item (Value, then Key), payload-
    // relative bits [129,1724) for pkt 904's item 1
    // (src/protocol/tools/reference wire vector).
    // Every FString here is written with ChatMessageCodec::write_fstring
    // (chat_message_codec.h:102), which -- unlike BunchWriter::write_fstring_ansi
    // -- reproduces UE5's true empty-string wire form (int32 0, no bytes, no
    // NUL): confirmed against every "" field's 32-bit gap in the fixture.
    // Enum widths are CeilLogTwo(max+1) (docs/gm-mode.md:33-41): ECalloutType
    // max 23 -> 5 bits, EChatCategory max 148 -> 8 bits, ENodeLevel max 8 ->
    // 4 bits.
    static void write_item(BunchWriter& out, const CalloutQueueItem& item);

    // The FastMap delta adding one item: legacy flag, ArrayReplicationKey,
    // BaseReplicationKey, NumDeletes, NumChanged, then (per pkt 904) the
    // deleted IDs and the changed items, in that order -- NumDeletes is 0
    // here so nothing precedes the item. Base is the previous
    // ArrayReplicationKey this connection sent for this map, per
    // send_inventory_full_callout -- retail's own delta relationship, but
    // whether retail keys it off the last *sent* or last *acked* key is
    // unverified (docs/gathering-wire.md).
    static BunchWriter add_item(const CalloutQueueItem& item, uint32_t array_key, uint32_t base_key);

    // The FastMap delta deleting one item by ReplicationID (pkt 1100's
    // shape: header, then the deleted IDs).
    static BunchWriter remove_item(uint32_t replication_id, uint32_t array_key, uint32_t base_key);

    // The FastMap delta deleting one item and adding another in the same
    // send: a second full-bag finish while the first callout's deletion is
    // still pending folds into this instead of a second, separate delta, so
    // the first ReplicationID cannot leak (docs/gathering-wire.md).
    static BunchWriter replace_item(uint32_t old_replication_id, const CalloutQueueItem& item,
                                    uint32_t array_key, uint32_t base_key);

private:
    static void write_header(BunchWriter& out, uint32_t array_key, uint32_t base_key,
                             uint32_t num_deletes, uint32_t num_changed);
};

}
