#pragma once
// ============================================================================
//  outgoing_chseq_scan.h — reading our own outgoing packets back, bunch by
//  bunch, to know what channel sequence the client now expects next.
//
//  `send_partial_open_chain` and `send_bunch_packet_locked`
//  (net/game_server/game_server_send.inl) both hand a packet they just built
//  to this scanner immediately after sending it, because a spliced captured
//  bunch's chSeq is not a number this server chose -- the only way to know
//  what the client's InReliable[channel] now holds is to parse the bytes
//  that just went out and see what channel sequence rode them.
//
//  The header this file walks is the one every bunch writer in this codebase
//  agrees on, and it is also what the client's own reader expects
//  (client_routine) and what the capture-decoding tooling parses
//  (src/protocol/tools/phase1_parser.py:253-330, `parse_bunch_header`):
//
//    bControl(1)
//      [bOpen(1), bClose(1) [+ CloseReason, SerializeInt(15)]]   -- if bControl
//    bIsReplicationPaused(1)
//    bReliable(1)
//    ChIndex(SIP)
//    bHasPackageMapExports(1)
//    bHasMustBeMappedGUIDs(1)
//    bPartial(1)
//      ChSequence(SerializeInt(1024), 10 bits)                  -- if bReliable
//      [bPartialInitial(1), bPartialCustomExportsFinal(1), bPartialFinal(1)] -- if bPartial
//      [ChName: bIsHardcoded(1) + SIP | FString + Number]        -- if bReliable || bOpen
//    BunchDataBits(SerializeInt(kBunchDataBitsMax))
//    <BunchDataBits bits of payload>
//
//  Confirmed field-for-field against every writer that builds this header:
//    net/game_server/game_server_send.inl:157-215  send_partial_open_chain
//    net/game_server/game_server.h:2223-2229       send_export_bunch
//    protocol/emit/reliable_actor_fragments.h:20-31 ReliableActorFragments::encode
//    net/npc/npc_emitter.cpp:1084-1136              NpcEmitter::write_close_header
//    net/npc/npc_emitter.cpp:1144-1179              NpcEmitter::write_fragment_header
//
//  Before this file, the scanner living in game_server_send.inl read bPartial
//  but never the three sub-flags that follow ChSequence when it is set, and
//  never read ChName at all even when bReliable||bOpen guaranteed one was
//  there. Either miss reads the next bunch's header bits as this bunch's
//  BunchDataBits and payload, and the walk continues into whatever bytes
//  follow as if they were further bunches -- observed live as channels like
//  11481 and 4495 with implausible chSeq/bit counts, and once as ch=3's
//  tracker jumping from 997 to 0 mid-packet (docs/wire-format.md §18).
// ============================================================================

#include "net/npc/population_channels.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace aoc::net {

// ClientState::CUSTOM_FIELD_BITS (net/connection/client_state.h), repeated
// here rather than including that header: ClientState pulls in most of the
// server's domain types (abilities, character position, population
// delivery...) that its own header does not include, relying on whatever
// TU brings them in first -- exactly the kind of weight this file exists to
// stay independent of. 6 bytes, the same on both directions of the wire
// (client_state.h's own comment on the constant).
constexpr int kCustomFieldBits = 48;

// One bunch header parsed back out of a packet this server sent (or spliced
// from a capture -- send_captured_packet runs its bytes through the same
// scanner, so this has to tolerate a ChName that takes the non-hardcoded
// FString branch, which none of our own writers use but a captured bunch
// might).
struct OutgoingBunch {
    uint32_t channel = 0;
    bool     reliable = false;
    bool     open = false;
    bool     close = false;
    bool     partial = false;
    uint16_t ch_seq = 0;              // meaningful only if `reliable`
    uint32_t bunch_data_bits = 0;
    size_t   header_start_bit = 0;    // bunch's first bit, for callers that log the raw header
};

// The channel range this server ever addresses on any connection: legacy
// NPC/GM/lingering allocators stay below `kPopulationFirstChannel`, and the
// population range itself never reaches 32768 (net/npc/population_channels.h).
// A parsed channel index outside that range cannot be one of ours -- the
// walk has already lost bit alignment and is reading whatever bit pattern
// happens to follow as a channel index.
inline constexpr uint32_t kMaxValidOutgoingChannel =
    aoc::net::kPopulationFirstChannel + aoc::net::kPopulationChannelCapacity - 1;  // 32767

// Walks every bunch header starting at `payload_start_bit` (the first bit
// after PacketInfo) up to `eff_bits` (the packet's content length with the
// PacketHandler termination bit and its zero padding already stripped --
// `ue5::strip_termination`). Stops -- keeping what parsed cleanly so far --
// the moment a field would run past `eff_bits`, a channel index falls
// outside `kMaxValidOutgoingChannel`, or a bunch made no progress: reading
// on past any of those is how a phantom bunch got into the tracker before.
std::vector<OutgoingBunch> parse_outgoing_bunches(
        const uint8_t* buf, size_t pkt_len, size_t eff_bits, size_t payload_start_bit);

// Skips the outer packet framing (magic/session/client id, PacketNotify,
// the AoC custom field, PacketInfo) the same way `write_sc_packet_prefix`
// writes it (net/connection/sc_packet_prefix.h) and every S>C send in
// game_server_send.inl follows it with, then walks the bunches.
// `pkt_len` must be at least 8 bytes; returns empty on anything shorter or
// on a framing field that would run past the packet's content bits.
std::vector<OutgoingBunch> scan_outgoing_packet(const uint8_t* buf, size_t pkt_len);

// Advances `tracker[channel]` from every reliable bunch in `bunches`, in
// order -- the same rule `scan_outgoing_packet_chseq` used before this file
// existed: `cur==0` means "not yet seen" (real chSeq values for ch>=3 start
// at the captured PC chain's 954; ch=0 does not use this tracker, see
// `send_ch0_reliable_payload`), and a diff whose 10-bit modular distance
// from `cur` lands in (0, 512) is an advance -- half the window, so a
// wrapped sequence is never mistaken for one behind.
void apply_outgoing_chseq(std::unordered_map<uint32_t, uint16_t>& tracker,
                          const std::vector<OutgoingBunch>& bunches);

}  // namespace aoc::net
