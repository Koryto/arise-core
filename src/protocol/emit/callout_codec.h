#pragma once
// A line of text in the middle of the screen: the controller's callout queue
// (docs/embersprings.md, "What retail sends when a player discovers one").
//
// Retail announces a discovered Emberspring twice, and the first is not an
// RPC. Capture 237 ("aoc character Emberspring Discover", pcap_zip_all.zip)
// frame 141, 16:52:32.259, carries on the controller's channel 3, unreliably
// and with no request before it, a content block `[0][1][SIP 1838]` whose
// field is 115 and whose 1812 bits hold "You have discovered the Flame and
// Formula Emberspring." at bit 219. Field 115 is in the controller band the
// generated function table does not cover, and counting the band out of the
// client's class registrations with every `CPF_Net` property in it -- the
// `RepSkip` ones included, `AActor::bReplicates` and `AttachmentReplication`
// and `APlayerController::SpawnLocation`, which is what puts
// `ServerUpdateLevelVisibility` on the 92 every capture shows -- makes
// 98-116 `AAoCPlayerController`'s nineteen replicated properties, ahead of
// its functions at 117. Field 115 is the eighteenth:
// `CalloutQueueReplication`, an `FFMapFGuidFCalloutQueueInfo`. A fast map
// is a custom delta property, and a custom delta travels as a field the way
// an RPC does, which is why it looked like one.
//
// The 1812 bits are one fast array delta, and every bit is accounted for:
//
//   0          1    delta struct support: 1, as retail writes it in its
//                   HeldItems deltas too; this map still writes its item
//                   whole
//   1-32       32   ArrayReplicationKey  2
//   33-64      32   BaseReplicationKey   0
//   65-96      32   deleted              0
//   97-128     32   changed              1
//   129-160    32   the item's ReplicationID 1
//              --   FCalloutQueueInfo, member by member (SDK
//                   client type layout 13365), then the key:
//   161-192    32   Title                     FString, empty
//   193-664   472   Message                   FString, 55 with the NUL: the text
//   665-736    72   TextMessage               FText: flags 0, history -1 (none),
//                                             no culture-invariant string (32 bits)
//   737-832    96   LocalizedMessage          empty: two empty FStrings and two
//                                             16-bit array counts
//   833-864    32   FormattedOnScreenMessage  FString, empty
//   865-896    32   FromSourcePlayer          FString, empty
//   897-928    32   PointSize                 32
//   929-933     5   SetCalloutType            1, ECalloutType::General
//   934-941     8   ChatCategory              2, EChatCategory::DEFAULT
//   942-945     4   NodeLevel                 0, ENodeLevel::Wilderness
//   946         1   bIsMessageSentByGM        0 in capture 237; Callout::sent_by_gm sets it (the server's GM notices)
//   947-978    32   ChatEmblems               FString, empty
//   979         1   ItemAssociated            no item (FItemInstance's valid bit)
//   980-1043   64   ToastRecordID             0
//   1044-1107  64   ActionResponseID          0
//   1108-1235 128   ContextGuid               0
//   1236-1427 192   ContextLocation           three doubles, 0
//   1428-1491  64   CreationTime              FDateTime ticks 639057343523340000,
//                                             2026-02-03 16:52:32.334 UTC
//   1492-1683 192   NodeId, PlotId, BuildingId 0 each
//   1684-1811 128   Key                       FGuid aff2496d 9ad846c3 b0ed5fd7 7b349ecd
//
// Enum widths are CeilLogTwo(the _MAX value + 1): ECalloutType_MAX 23 takes
// five bits, EChatCategory_MAX 148 eight, ENodeLevel_MAX 8 four. The text is
// a plain FString the server formatted, not a localized FText: TextMessage
// and LocalizedMessage are both empty. The client's own format for it is
// `APlayerCharacter::AttunementMessageFormat`, "You have discovered the
// {ShrineName} Emberspring" (namespace UI, key Attunement_NowAttuned,
// protocol notes), which retail's server ends with a
// full stop.
//
// The second announcement, 35 ms later at frame 143, is an ordinary chat
// line: ClientReceiveChatMessages (219), reliable, the same text from nobody
// in EChatCategory::SYSBROADCAST (124), 563 parameter bits
// (protocol/emit/chat_message_codec.h).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/chat_message_codec.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

/// A localized callout line: an FText NamedFormat -- a base-history format
/// text (namespace, key, source with `{name}` holes) and its culture-invariant
/// text arguments. Retail's NODE/TaxRatesUpdated callout is one
/// (src/protocol/tools/captured_tax_callout_115_f1725.json, docs/node-taxes.md).
struct CalloutFormatText {
    std::string ns, key, format;
    std::vector<std::pair<std::string, std::string>> arguments;  // name, value
    /// An OrderedFormat history (ETextHistoryType 2) instead of a NamedFormat one: `{0}` holes, and the arguments
    /// carry no name on the wire. Retail's Node/"Mayor Message" callout is one
    /// (aoc_cleric_changing_mayors_mess_20260208_200038.pcap frame 3943, protocol notes).
    bool ordered = false;
    /// A Base history (ETextHistoryType 0) instead of a format one: flags 8, history 0, namespace, key, source, no arguments; `ordered` and
    /// `arguments` are ignored. Retail's CreateParty callout is one (src/protocol/tools/captured_party_callouts_115_pkt285_created_joined.json
    /// item 4, which design generator callout_items() reads as history 0).
    bool base = false;
};

/// One entry of the queue: what retail's discovery set, an optional TextMessage
/// (above), and -- for a quest's toast (docs/crafting.md C5b) -- a title, a
/// LocalizedMessage and the ToastRecordID. Retail's quest toasts (rottenrogues
/// pkt202 "Quest_Toast_Started", the fighter's pkt575 "_Completed",
/// treasuremap pkt152 "_Abandoned") are ECalloutType 15, EChatCategory 6, the
/// quest's title, NCS/<key> with no arguments; its node-XP line (pkt532) is
/// Node/PlayerNodeExperience with NodeName and ExpAmount, type 0, chat 48.
struct Callout {
    std::string message;
    std::optional<CalloutFormatText> text;  // TextMessage; empty (history None) when unset
    uint8_t type = 1;            // ECalloutType::General
    uint8_t chat_category = 2;   // EChatCategory::DEFAULT
    int32_t point_size = 32;
    uint8_t node_level = 0;      // ENodeLevel::Wilderness
    bool sent_by_gm = false;     // bIsMessageSentByGM (client type layout); how the client draws it is not seen
    uint64_t creation_ticks = 0; // FDateTime: 100 ns ticks since 0001-01-01, UTC
    std::array<uint32_t, 4> key{};  // the map's key, an FGuid
    std::string title;
    std::string localized_table, localized_key;  // LocalizedMessage: StringTableId, Key
    std::vector<std::pair<std::string, std::string>> format_args;  // FormatArgs: (name, value)
    uint64_t toast_record = 0;   // ToastRecordID
};

class CalloutCodec {
public:
    /// `AAoCPlayerController::CalloutQueueReplication` in the controller's
    /// class net cache.
    static constexpr uint32_t kCalloutQueueReplicationField = 115;
    static constexpr int kTypeBits = 5, kChatCategoryBits = 8, kNodeLevelBits = 4;

    /// The field's payload: `callout` added to the queue under `item_id`, as
    /// a delta from `base_key` to `array_key`.
    static BunchWriter added(uint32_t array_key, int32_t base_key, uint32_t item_id, const Callout& callout);

    /// FDateTime's ticks at 1970-01-01: 0001-01-01 to the Unix epoch in 100 ns ticks.
    static constexpr uint64_t kUnixEpochTicks = 621355968000000000ULL;

    /// FDateTime's ticks for a wall-clock time, to the millisecond as
    /// retail's are (…334 0000 in capture 237).
    static uint64_t ticks_of(std::chrono::system_clock::time_point when);

private:
    // An FString the way the engine writes one: the length with its NUL,
    // the characters and the NUL; an empty one is the length 0 alone; UTF-16
    // with a negative length for anything that is not ASCII.
    static void write_fstring(BunchWriter& out, const std::string& text) {
        ChatMessageCodec::write_fstring(out, text);
    }
};

}  // namespace aoc::protocol::emit
