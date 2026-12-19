// Holds the bodies moved out of callout_queue_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/callout_queue_codec.h"

namespace aoc::protocol::emit {

void CalloutQueueCodec::write_item(BunchWriter& out, const CalloutQueueItem& item) {
        out.write_uint32(item.replication_id);
        ChatMessageCodec::write_fstring(out, "");              // Title
        ChatMessageCodec::write_fstring(out, item.message);    // Message
        out.write_uint32(0);                   // FText flags
        out.write_uint8(0xFF);                 // HistoryType: none
        out.write_uint32(0);                   // bHasCultureInvariantString
        ChatMessageCodec::write_fstring(out, ""); // StringTableId
        ChatMessageCodec::write_fstring(out, ""); // Key
        out.write_uint16(0);                   // FormatArgs count
        out.write_uint16(0);                   // LookupArgs count
        ChatMessageCodec::write_fstring(out, ""); // FormattedOnScreenMessage
        ChatMessageCodec::write_fstring(out, ""); // FromSourcePlayer
        out.write_uint32(32);                  // PointSize
        out.write_bits(1, 5);                  // SetCalloutType: General (1)
        out.write_bits(2, 8);                  // ChatCategory: DEFAULT (2)
        out.write_bits(0, 4);                  // NodeLevel
        out.write_bit(0);                      // bIsMessageSentByGM
        ChatMessageCodec::write_fstring(out, ""); // ChatEmblems
        const auto empty_item = ItemInstanceCodec::empty(); // ItemAssociated: none (item_instance_codec.h:28)
        out.write_bit_range(empty_item.data(), 0, empty_item.bit_pos());
        out.write_uint64(0);                   // ToastRecordID
        out.write_uint64(0);                   // ActionResponseId
        out.write_uint64(0); out.write_uint64(0); // ContextGuid (128 bits)
        out.write_uint64(0); out.write_uint64(0); out.write_uint64(0); // ContextLocation, 3 x f64
        out.write_uint64(item.creation_time_ticks); // CreationTime
        out.write_uint64(0);                   // NodeId
        out.write_uint64(0);                   // PlotId
        out.write_uint64(0);                   // BuildingId
        for (auto word : item.key) out.write_uint32(word); // FGuid Key A/B/C/D
}

BunchWriter CalloutQueueCodec::add_item(const CalloutQueueItem& item, uint32_t array_key, uint32_t base_key) {
        BunchWriter out;
        write_header(out, array_key, base_key, 0, 1);
        write_item(out, item);
        return out;
}

BunchWriter CalloutQueueCodec::remove_item(uint32_t replication_id, uint32_t array_key, uint32_t base_key) {
        BunchWriter out;
        write_header(out, array_key, base_key, 1, 0);
        out.write_uint32(replication_id);
        return out;
}

BunchWriter CalloutQueueCodec::replace_item(uint32_t old_replication_id, const CalloutQueueItem& item,
                                            uint32_t array_key, uint32_t base_key) {
        BunchWriter out;
        write_header(out, array_key, base_key, 1, 1);
        out.write_uint32(old_replication_id);
        write_item(out, item);
        return out;
}

void CalloutQueueCodec::write_header(BunchWriter& out, uint32_t array_key, uint32_t base_key,
                                     uint32_t num_deletes, uint32_t num_changed) {
        out.write_bit(1); // legacy flag: retail's own value here (docs/open-defects.md "the FastArray bit before ArrayReplicationKey")
        out.write_uint32(array_key);
        out.write_uint32(base_key);
        out.write_uint32(num_deletes);
        out.write_uint32(num_changed);
}

}  // namespace aoc::protocol::emit
