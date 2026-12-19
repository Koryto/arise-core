#pragma once
// ServerSetMayorMessage (888) and the callout retail sends after it (protocol notes, "888 -> 232
// MayorMessage"). The reply to the edit is the client's own 806 -> 232 (it sends the 806 in the same bunch as the 888,
// aoc_cleric_changing_mayors_mess_20260208_200038.pcap frame 3933), whose FAoCNodeSummary now carries the text
// (NodeSummaryCodec); what is new here is the 888 itself and the 115 callout.
#include "protocol/emit/callout_codec.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::protocol::emit {

class MayorMessageCodec {
public:
    // net_function_table.inc kAoCPlayerControllerFunctions :861 -> 117 + 861 - 90 = 888; a reliable server RPC.
    static constexpr uint32_t kSetField = 888;

    // The parameter at `position`, ending at absolute bit `bit_count`: [present bit][FString Message] (the 1057 bits of
    // frame 3933: 1 + 32 + 8 * 128, a 127-character text). A message the client left at its default, the empty string,
    // is not sent at all, one bit 0: it clears the message. nullopt for a truncated or malformed parameter. Never throws
    // (the receive path calls it under client_mu_).
    static std::optional<std::string> read_set(const uint8_t* data, size_t bit_count, size_t position);

    // The callout line every citizen of the node gets: Node/"Mayor Message", "New Mayor Message! Read it in the {0}
    // Summary Window" with the node's name as the one ordered argument, ECalloutType 11, EChatCategory 48 (frame 3943,
    // key and creation time the server's own).
    static Callout set_callout(std::string_view node_name, uint64_t creation_ticks, const std::array<uint32_t, 4>& key);
    static constexpr const char* kCalloutNamespace = "Node";
    static constexpr const char* kCalloutKey = "Mayor Message";
    static constexpr const char* kCalloutFormat = "New Mayor Message! Read it in the {0} Summary Window";
    static constexpr uint8_t kCalloutType = 11, kCalloutChatCategory = 48;
};

}  // namespace aoc::protocol::emit
