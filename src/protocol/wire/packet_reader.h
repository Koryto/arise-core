// ============================================================================
//  protocol/wire/packet_reader.h
//
//  Bit-level packet reader — the C++ port of Python's BR class from
//  phase1_parser.py.  Wraps a raw UDP payload buffer and exposes position-
//  tracking reads: read_bits, read_serialize_int, read_sip (SIP), etc.
//
//  Design notes:
//    * LSB-first per-byte (matches UE5 FBitReader convention).
//    * Read operations advance an internal position cursor.
//    * `peek_*` operations read without advancing.
//    * Out-of-range reads return 0 rather than throw — callers check
//      `overflowed()` after a read batch.
//    * Snapshot/restore pattern via `save()`/`restore()` for lookahead.
//
//  This class is the bit-reader foundation; packet_parser / bunch_parser
//  sit on top of it.
//
//  LAYER:  Protocol / wire
//  SESSION: A (the parser)
// ============================================================================
#pragma once

#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>

namespace aoc { namespace protocol { namespace wire {

class PacketReader {
public:
    /// Construct from a raw UDP payload buffer.  The reader does NOT copy —
    /// `data` must outlive the reader.  `effective_bits` is the number of
    /// valid bits (usually from strip_termination); defaults to `byte_len * 8`.
    PacketReader(const uint8_t* data, size_t byte_len);

    PacketReader(const uint8_t* data, size_t byte_len, size_t effective_bits);

    /// Read `n_bits` bits (max 64).  Advances position.  Returns 0 if overflow.
    uint64_t read_bits(int n_bits);

    /// Read a single bit (0 or 1).
    int read_bit() {
        return static_cast<int>(read_bits(1));
    }

    /// Read a little-endian unsigned integer of width `n_bytes` bytes.
    uint64_t read_uint(int n_bytes);

    uint8_t  read_uint8()  { return static_cast<uint8_t >(read_bits(8)); }
    uint16_t read_uint16() { return static_cast<uint16_t>(read_bits(16)); }
    uint32_t read_uint32() { return static_cast<uint32_t>(read_bits(32)); }
    uint64_t read_uint64() { return read_bits(64); }

    /// UE5 SerializeInt — adaptive-length read in range [0, max_val).
    uint32_t read_serialize_int(uint32_t max_val);

    /// UE5 SerializeIntPacked — variable-length 7-bit-per-byte uint64.
    /// Returns std::nullopt if the read would overflow.
    std::optional<uint64_t> read_sip();

    /// Read a UE5 FString.  Format:
    ///   int32 save_num
    ///     if save_num > 0  → save_num bytes of ASCII (includes NUL terminator)
    ///     if save_num < 0  → -save_num UCS-2 chars (includes NUL)
    ///     if save_num == 0 → empty string
    /// Returns std::nullopt on malformed/overflow.
    std::optional<std::string> read_fstring(int max_chars = 1024);

    /// Current position in bits.
    size_t pos() const { return pos_; }
    void set_pos(size_t p) { pos_ = p; }

    /// Effective end of data in bits.
    size_t effective_bits() const { return effective_bits_; }

    /// Bits remaining to read.
    size_t remaining_bits() const {
        return pos_ < effective_bits_ ? effective_bits_ - pos_ : 0;
    }

    /// True if any previous read attempted to go past the end.
    bool overflowed() const { return overflowed_; }
    void clear_overflow() { overflowed_ = false; }

    /// Direct access to underlying buffer (for interop with older code).
    const uint8_t* data() const { return data_; }
    size_t byte_len() const { return byte_len_; }

    /// Snapshot the current position for later restore.
    struct Snapshot { size_t pos; bool overflowed; };
    Snapshot save() const { return {pos_, overflowed_}; }
    void restore(Snapshot s) { pos_ = s.pos; overflowed_ = s.overflowed; }

private:
    const uint8_t* data_;
    size_t byte_len_;
    size_t effective_bits_;
    size_t pos_;
    bool overflowed_ = false;
};

}}} // namespace aoc::protocol::wire
