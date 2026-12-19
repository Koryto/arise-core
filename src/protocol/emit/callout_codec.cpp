// Holds the bodies moved out of callout_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/callout_codec.h"

#include <chrono>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter CalloutCodec::added(uint32_t array_key, int32_t base_key, uint32_t item_id, const Callout& callout) {
    if (!array_key || array_key > 0x7fffffff || !item_id)
        throw std::invalid_argument("A callout needs a positive array key and an item id");
    if (callout.type >= (1u << kTypeBits) || callout.node_level >= (1u << kNodeLevelBits))
        throw std::invalid_argument("A callout enum out of range");
    BunchWriter out;
    out.write_bit(1);
    out.write_uint32(array_key);
    out.write_int32(base_key);
    out.write_uint32(0);                 // deleted
    out.write_uint32(1);                 // changed
    out.write_uint32(item_id);
    write_fstring(out, callout.title);   // Title
    write_fstring(out, callout.message); // Message
    if (callout.text) {
        // TextMessage, captured_tax_callout_115_f1725: flags 1, history 1 (NamedFormat); the mayor-message callout's
        // is history 2 (OrderedFormat), whose arguments are a type byte and a text with no name before them
        if (callout.text->base) {
            // A Base-history text, the party's CreateParty (captured_party_callouts_115_pkt285_created_joined, item 4): flags 8, history 0,
            // then namespace, key and source -- the same three strings the format text below wraps, with no arguments after them
            out.write_int32(8);
            out.write_bits(0, 8);
            write_fstring(out, callout.text->ns);
            write_fstring(out, callout.text->key);
            write_fstring(out, callout.text->format);
        } else {
            out.write_int32(1);
            out.write_bits(callout.text->ordered ? 2 : 1, 8);
            out.write_int32(8);              //   format text: flags 8, history 0 (Base)
            out.write_bits(0, 8);
            write_fstring(out, callout.text->ns);
            write_fstring(out, callout.text->key);
            write_fstring(out, callout.text->format);
            out.write_int32(static_cast<int32_t>(callout.text->arguments.size()));
            for (const auto& [name, value] : callout.text->arguments) {
                if (!callout.text->ordered) write_fstring(out, name);
                out.write_bits(4, 8);        //   EFormatArgumentType::Text
                out.write_int32(2);          //   text: flags 2 (culture-invariant), history None (-1),
                out.write_bits(0xff, 8);
                out.write_uint32(1);         //   with its culture-invariant string
                write_fstring(out, value);
            }
        }
    } else {
        out.write_int32(0);              // TextMessage: flags
        out.write_bits(0xff, 8);         //   history None (-1)
        out.write_uint32(0);             //   no culture-invariant string
    }
    write_fstring(out, callout.localized_table);  // LocalizedMessage: StringTableId
    write_fstring(out, callout.localized_key);    //   Key
    out.write_uint16(static_cast<uint16_t>(callout.format_args.size()));  // FormatArgs
    for (const auto& [name, value] : callout.format_args) {
        write_fstring(out, name);
        write_fstring(out, value);
    }
    out.write_uint16(0);                 //   LookupArgs
    write_fstring(out, "");              // FormattedOnScreenMessage
    write_fstring(out, "");              // FromSourcePlayer
    out.write_int32(callout.point_size);
    out.write_bits(callout.type, kTypeBits);
    out.write_bits(callout.chat_category, kChatCategoryBits);
    out.write_bits(callout.node_level, kNodeLevelBits);
    out.write_bit(callout.sent_by_gm ? 1 : 0);  // bIsMessageSentByGM
    write_fstring(out, "");              // ChatEmblems
    out.write_bit(0);                    // ItemAssociated: none
    out.write_uint64(callout.toast_record);  // ToastRecordID
    out.write_uint64(0);                 // ActionResponseID
    for (int i = 0; i < 4; ++i) out.write_uint32(0);  // ContextGuid
    for (int i = 0; i < 3; ++i) out.write_uint64(0);  // ContextLocation
    out.write_uint64(callout.creation_ticks);
    out.write_uint64(0);                 // NodeId
    out.write_uint64(0);                 // PlotId
    out.write_uint64(0);                 // BuildingId
    for (const auto word : callout.key) out.write_uint32(word);
    return out;
}

uint64_t CalloutCodec::ticks_of(std::chrono::system_clock::time_point when) {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(when.time_since_epoch()).count();
    if (ms < 0) throw std::invalid_argument("A callout before 1970");
    return kUnixEpochTicks + static_cast<uint64_t>(ms) * 10000ULL;
}

}  // namespace aoc::protocol::emit
