#pragma once
// ServerGiveItemToPlayer, the request the client's own GM item database sends
// (docs/gm-mode.md).
//
// `UGMItemDatabase` is a widget the client already carries: a browsable item
// list with a quality and a quantity selector. Picking an item there fires
//
//     ServerGiveItemToPlayer(FString PlayerName, FString ItemName,
//                            int32 StackCount, int32 DefaultQuality,
//                            FString VariationName)
//
// on the PlayerController channel (field 540 of the class net cache), which
// carries everything a grant needs. Nothing about the client has to be patched
// for it — the window is gated on MemberStatus = GM like the rest of GM mode.
//
// The parameters are written in declaration order with no leading "sent" bit:
// an RPC's payload is its parameter list, unlike a replicated property.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/chat_message_codec.h"

#include <cstdint>
#include <string>

namespace aoc::protocol::emit {

struct GiveItemRequest {
    std::string player_name;   // who should receive it; empty means the sender
    std::string item_name;     // the record name, or what the client shows
    uint32_t stack_count = 0;  // how many; zero is read as one
    uint32_t quality = 0;      // zero means the item's own default quality
    std::string variation_name;// an item variation, not modeled yet
};

class GmGiveItemCodec {
public:
    // Reads the request from an RPC payload. `end` is the absolute bit at
    // which the payload stops, as ChatMessageCodec::decode is also given.
    static GiveItemRequest decode(const uint8_t* data, size_t end, size_t& pos);

    // The same request as the client writes it. Only the tests need this —
    // the server never sends this RPC — but a decoder without an encoder is a
    // decoder nobody can check.
    static std::vector<uint8_t> encode(const GiveItemRequest& request, size_t* bit_count = nullptr);

private:
    static uint32_t read_uint32(const uint8_t* data, size_t end, size_t& pos);
};
}
