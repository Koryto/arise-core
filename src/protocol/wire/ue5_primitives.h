// ============================================================================
//  protocol/wire/ue5_primitives.h
//
//  Canonical UE5 wire-format primitives.  Consolidates the `write_sip` /
//  `read_sip` / `read_bits` helpers that used to live in three separate
//  places:
//
//      net/game_server.h        (standalone ue5::write_sip)
//      net/ue5_replication.h    (Writer::write_sip, Writer::write_sip64)
//      protocol/bunch_builder.h (BunchBuffer::write_sip)
//
//  All three had identical encoding logic.  This file is now the ONE source
//  of truth.  (The second of them went away entirely on 2026-09-22: that
//  header was never included by anything.)  Downstream code includes this header and calls `ue5::*`.
//
//  This header is header-only and dependency-free beyond <cstdint>, <string>,
//  <cstring>, <sstream>, <iomanip> — so it can be included from anywhere
//  (wire/, protocol/, net/, services/, tools/) without transitive bloat.
//
//  LAYER:  Protocol / wire
//  OWNED BY: The new 4-layer architecture.  See docs/live-server-
//            implementation-plan.md Session A.
// ============================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <limits>

namespace aoc { namespace protocol { namespace wire {} } }

// ─── Compatibility namespace ──────────────────────────────────────────────
// Historical code uses the global `ue5::` namespace.  All symbols here
// are exposed there; new code should prefer `aoc::protocol::wire::` but
// both are identical.
// -----------------------------------------------------------------------------

namespace ue5 {

// ─── Bit-level I/O (LSB-first per byte, matches UE5 FBitReader/FBitWriter) ──

/// How many bits of a field read_bits returns and write_bits takes: the
/// width of their uint64_t value.
inline constexpr int kBitsValueWidth = std::numeric_limits<uint64_t>::digits;

/// Read `count` bits from buffer starting at bit offset, LSB-first per byte.
/// Advances `bit_off` by `count` bits.  Any width is defined: a field wider
/// than kBitsValueWidth returns its low 64 bits and the rest is skipped.
uint64_t read_bits(const uint8_t* data, size_t data_len,
                   size_t& bit_off, int count);

/// Write `count` bits into buffer at bit offset, LSB-first per byte.
/// Advances `bit_off` by `count` bits.  OR'd into the target byte — caller
/// is responsible for zeroing buffer if a fresh write is needed.  Any width
/// is defined: past kBitsValueWidth the field is written as zeros.
void write_bits(uint8_t* data, size_t data_cap,
                size_t& bit_off, uint64_t value, int count);

/// Read `count` bits from buffer at a specific offset WITHOUT advancing.
inline uint64_t read_bits_at(const uint8_t* data, size_t data_len,
                             size_t bit_off, int count) {
    size_t tmp = bit_off;
    return read_bits(data, data_len, tmp, count);
}

/// Patch `count` bits in buffer at bit offset WITHOUT advancing.
/// (Same as write_bits but takes a non-reference offset.)
inline void patch_bits(uint8_t* data, size_t data_cap,
                      size_t bit_off, uint64_t value, int count) {
    size_t tmp = bit_off;
    write_bits(data, data_cap, tmp, value, count);
}

// ─── Termination (UE5 PacketHandler eff_bits marker) ─────────────────────────

/// Strip the UE5 PacketHandler termination bit.  Returns effective bit count
/// (everything BEFORE the trailing '1' + zero-padding).
size_t strip_termination(const uint8_t* data, size_t len);

/// Append the termination '1' bit and pad remaining bits in the last byte
/// to zero.  Returns new byte length, or 0 when the termination bit does not
/// fit in data_cap (the packet was written past its buffer); nothing is
/// written then, and a caller sends nothing.
size_t add_termination(uint8_t* data, size_t data_cap, size_t bit_off);

// ─── Adaptive SerializeInt (UE5 FArchive::SerializeInt) ──────────────────────

/// UE5 SerializeInt — reads `value` in range [0, max_val).  Uses CeilLog2
/// adaptive bit count (stops early if value + current mask exceeds max).
/// Consumes 1..32 bits depending on max_val.
uint32_t read_serialize_int(const uint8_t* data, size_t data_len,
                            size_t& off, uint32_t max_val);

/// Write SerializeInt.  The inverse of read_serialize_int.  Writes the number
/// of bits required to encode `value` within [0, max_val).
void write_serialize_int(uint8_t* data, size_t data_cap, size_t& off,
                         uint32_t value, uint32_t max_val);

/// Number of bits write_serialize_int(value, max_val) emits: one per mask while
/// new_val+mask < max_val. write_serialize_int writes this many of value's own
/// low bits; callers can size a payload that contains a SerializeInt without
/// writing it twice.
size_t serialize_int_bit_count(uint32_t value, uint32_t max_val);

// ─── BunchDataBits (UNetConnection::MaxPacket) ───────────────────────────────

/// The client's UNetConnection::MaxPacket (read live from the connection at
/// +0xC0, docs/bunch-header-data-bits.md). Both directions serialize the bunch
/// header's BunchDataBits as SerializeInt(bits, MaxPacket * 8): with 8224 the
/// field takes 14 bits for bunches under 32 data bits and 13 bits otherwise.
/// It is not the power of two most parsers assume, so every header reader and
/// writer goes through the two helpers below instead of a fixed width.
constexpr uint32_t kMaxPacketBytes = 1028;
constexpr uint32_t kBunchDataBitsMax = kMaxPacketBytes * 8;

inline uint32_t read_bunch_data_bits(const uint8_t* data, size_t data_len, size_t& off) {
    return read_serialize_int(data, data_len, off, kBunchDataBitsMax);
}

inline void write_bunch_data_bits(uint8_t* data, size_t data_cap, size_t& off, uint32_t bits) {
    write_serialize_int(data, data_cap, off, bits, kBunchDataBitsMax);
}

/// Width of the BunchDataBits field for a bunch of `bits` data bits.
inline size_t bunch_data_bits_width(uint32_t bits) {
    return serialize_int_bit_count(bits, kBunchDataBitsMax);
}

// ─── SerializeIntPacked (variable-length byte-based varint) ──────────────────

/// UE5 SerializeIntPacked — write uint64 as 1..10 bytes.
/// Each byte: bit0=continuation, bits 1..7 = 7 data bits (LSB-first chunks).
/// Matches FArchive::SerializeIntPacked for uint32 and uint64 values.
/// Advances `off` by 8 bits per byte written.
void write_sip(uint8_t* buf, size_t cap, size_t& off, uint64_t value);

/// UE5 SerializeIntPacked — read uint64 starting at bit offset `off`.
/// Caps at 10 bytes (64-bit precision limit).
/// Advances `off` by 8 bits per byte read.
uint64_t read_sip(const uint8_t* data, size_t data_len, size_t& off);

// ─── Utility ─────────────────────────────────────────────────────────────────

/// Parse FGuid from 16 LE bytes → 32-char lowercase hex string.
std::string guid_to_hex(const uint8_t* b);

/// Hex dump for logging.  Caps at `max` bytes to avoid log bloat.
std::string hex_dump(const uint8_t* data, size_t len, size_t max = 256);

} // namespace ue5

// ─── Forwarding into aoc::protocol::wire ──
// New-style preferred namespace.  Same functions.
namespace aoc { namespace protocol { namespace wire {
    using ::ue5::read_bits;
    using ::ue5::write_bits;
    using ::ue5::read_bits_at;
    using ::ue5::patch_bits;
    using ::ue5::strip_termination;
    using ::ue5::add_termination;
    using ::ue5::read_serialize_int;
    using ::ue5::write_serialize_int;
    using ::ue5::write_sip;
    using ::ue5::read_sip;
    using ::ue5::guid_to_hex;
    using ::ue5::hex_dump;
}}} // namespace aoc::protocol::wire
