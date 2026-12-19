// ============================================================================
//  sc_bunch_parser.h — shared S>C bunch header parser
//
//  Extracted from replay_inspect.cpp (April 2026) so both the offline
//  replay inspector AND the live game_server can agree on what a bunch
//  looks like on the wire.  Previously each had its own parser with
//  subtle drift.
//
//  `parse_sc_bunch` is a thin wrapper over the one bunch-header reader,
//  `aoc::protocol::wire::parse_bunch_header` (protocol/wire/packet_parser.h)
//  -- it no longer walks the header itself. It used to: a 12-bit ChSeq read
//  on every channel but 0 (the client always reads 10,
//  protocol notes) and a ChName skip on a reliable
//  partial continuation (the client has no such exception, :664-669) meant
//  this parser drifted on almost every packet with more than a trivial
//  bunch chain -- see test_sc_bunch_parser.cpp for the fixture-wide count.
//
//  Wire format (see protocol/wire/packet_parser.cpp for the one reader
//  that implements it):
//
//      bControl(1)
//      if bControl:  bCtrlOpen(1) + bClose(1) + [CloseReason(SerializeInt MAX=15)]
//      bIsReplicationPaused(1)
//      bReliable(1)
//      ChIndex(SerializeIntPacked)
//      bHasPackageMapExports(1) / bHasMustBeMappedGUIDs(1) / bPartial(1)
//      if bReliable: ChSequence(10) -- every channel, no exception
//      if bPartial:  bPartialInitial(1) + bPartialCustomExportsFinal(1) + bPartialFinal(1)
//      if bReliable || bCtrlOpen:  ChName = bHardcoded(1) + (SerializeIntPacked | FString)
//                    -- no partial exception; a reliable continuation carries it too
//      BunchDataBits = SerializeInt(bits, MaxPacket*8)
//      <payload>
//
//  This header now depends on protocol/wire/ (packet_parser.h/.cpp,
//  packet_reader.h) -- no longer the zero-dep, caller-provides-ue5::
//  header it used to be. The payload-hashing tail below still reads
//  through ue5::read_bits, which its callers already had in scope.
// ============================================================================
#pragma once

#include "protocol/wire/packet_parser.h"
#include "protocol/wire/packet_reader.h"

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace aoc {

enum class BunchKind : uint8_t {
    Control,
    ActorOpen,
    ActorClose,
    GUIDExport,
    PartialCont,
    ActorReliable,
    ActorUpdate,
};

const char* bunch_kind_name(BunchKind k);

struct BunchSummary {
    uint32_t pkt_index      = 0;
    uint32_t ch_idx         = 0;
    bool     b_control      = false;
    bool     b_open         = false;
    bool     b_close        = false;
    bool     b_reliable     = false;
    bool     b_exports      = false;
    bool     b_guids        = false;
    bool     b_partial      = false;
    bool     b_partial_initial = false;   // only meaningful when b_partial
    bool     b_partial_cef     = false;   // AoC ext: bPartialCustomExportsFinal
    bool     b_partial_final   = false;   // only meaningful when b_partial
    uint16_t ch_seq         = 0;
    uint16_t bunch_data_bits = 0;
    std::string ch_name;                // if carried
    std::vector<uint8_t> payload_bytes; // byte-aligned reproduction of payload
    uint64_t payload_hash   = 0;
    bool     parse_ok       = false;
    BunchKind kind          = BunchKind::ActorUpdate;
};

// Classify a parsed bunch using *only* header flags.  Called at the tail
// of parse_sc_bunch once all fields are populated.
BunchKind classify_bunch(const BunchSummary& b);

// FNV-1a 64-bit over the bit-exact payload (bytes + trailing partial byte).
uint64_t fnv1a64(const uint8_t* p, size_t n);

// Parse one S>C bunch starting at bit offset `b`.  On success, advances
// `b` past the entire bunch (header + data) and fills `out`.  Returns
// true on success, false if the bunch looks malformed (`b` is then left
// wherever the failed read landed -- every caller stops scanning on a
// `false` return, so its exact value doesn't matter).
//
// Call with qualified namespace: aoc::parse_sc_bunch(...).  Requires
// ue5::read_bits to be declared in the including translation unit (used
// only for the payload-hashing tail below; the header itself is read by
// aoc::protocol::wire::parse_bunch_header).
bool parse_sc_bunch(const uint8_t* data, size_t len, size_t eff_bits,
                    size_t& b, BunchSummary& out);

} // namespace aoc
