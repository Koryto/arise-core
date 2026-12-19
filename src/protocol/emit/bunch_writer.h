// ============================================================================
//  protocol/emit/bunch_writer.h
//
//  Bit-level bunch writer — the producer counterpart to `wire::PacketReader`.
//  Owns an internal std::vector<uint8_t> and accumulates bit-level output.
//
//  This is the single canonical writer. `BunchBuffer` (bunch_builder.h) still
//  exists for code that predates it; the third one, `Writer` in
//  net/ue5_replication.h, was deleted on 2026-09-22 -- a parallel bunch
//  builder that nothing ever included.
//
//  LAYER:  Protocol / emit
//  SESSION: C
// ============================================================================
#pragma once

#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace aoc { namespace protocol { namespace emit {

class BunchWriter {
public:
    explicit BunchWriter(size_t initial_capacity_bytes = 512) {
        buffer_.reserve(initial_capacity_bytes);
    }

    /// Write a single bit (0 or 1).  LSB-first within byte.
    void write_bit(int value) { write_bits(value ? 1u : 0u, 1); }

    /// Write `n_bits` of `value` (LSB-first).
    void write_bits(uint64_t value, int n_bits);

    void write_uint8(uint8_t v)   { write_bits(v, 8); }
    void write_uint16(uint16_t v) { write_bits(v, 16); }
    void write_uint32(uint32_t v) { write_bits(v, 32); }
    void write_uint64(uint64_t v) { write_bits(v, 64); }
    void write_int32(int32_t v)   { write_bits(static_cast<uint32_t>(v), 32); }
    /// An IEEE float or double, its bits as they lie in memory.
    void write_float(float v);
    void write_double(double v);

    /// UE5 SerializeIntPacked — 7-bit-per-byte varint for up to 64-bit values.
    void write_sip(uint64_t value);

    /// UE5 SerializeInt — adaptive-length bounded int.
    void write_serialize_int(uint32_t value, uint32_t max_val);

    /// UE5 FString (FArchive << FString): ASCII as int32 length (including NUL) + bytes + NUL; anything else
    /// (`s` is UTF-8) as the negative length + UTF-16 units + a 16-bit NUL, the client's own wide path
    /// (docs/aoc-wire-format-decoded.md:217, ChatMessageCodec's reader of protocol-ref). A Cyrillic name written
    /// as bytes showed as Latin-1 and C1 controls: invisible in the world (2026-11-21).
    void write_fstring_ansi(const std::string& s);
    /// UTF-8 to UTF-16 (surrogate pairs above U+FFFF).
    static std::u16string utf16(const std::string& utf8);

    /// FName as UPackageMap::StaticSerializeName writes one outside the
    /// hardcoded EName table: [0 not hardcoded][FString][int32 number].
    void write_fname_string(const std::string& name, int32_t number = 0);

    /// Raw byte sequence write.  Each byte emitted LSB-first.
    void write_bytes(const uint8_t* data, size_t n) {
        for (size_t i = 0; i < n; ++i) write_uint8(data[i]);
    }

    /// Write arbitrary bit sequence from a source buffer.
    void write_bit_range(const uint8_t* src, size_t src_bit_off, size_t n_bits);

    /// Overwrite `n_bits` of `value` (LSB-first) at an already-written bit
    /// offset, without moving `bit_pos()` -- patching a few fields of an
    /// otherwise-verbatim captured payload in place (docs/gathering-wire.md
    /// "Hunting carcass"). `bit_off + n_bits` must already lie
    /// within what this writer holds.
    void overwrite_bits(size_t bit_off, uint64_t value, int n_bits) {
        ::ue5::patch_bits(buffer_.data(), buffer_.capacity(), bit_off, value, n_bits);
    }

    /// Current output in bits.
    size_t bit_pos() const { return bit_pos_; }

    /// Current output in bytes (ceiling).
    size_t byte_size() const { return (bit_pos_ + 7) / 8; }

    /// Access the underlying byte buffer.  Note: valid bits are [0..bit_pos()).
    const std::vector<uint8_t>& bytes() const { return buffer_; }
    const uint8_t* data() const { return buffer_.data(); }

    /// Reset to an empty state, reusing the buffer capacity.
    void reset() { bit_pos_ = 0; buffer_.clear(); }

    /// Splice in raw bits from a pre-rendered buffer (byte-aligned).
    /// Convenience for "splice captured bytes into builder output" — used by
    /// player_controller.cpp's 3.7-era builder.  Can be removed when all
    /// bytes are generated from schema.
    void splice_bytes_at_bit(const uint8_t* src, size_t src_bit_off, size_t n_bits) {
        write_bit_range(src, src_bit_off, n_bits);
    }

private:
    std::vector<uint8_t> buffer_;
    size_t bit_pos_ = 0;

    /// Ensure the internal buffer has enough bytes to hold `required_bits`.
    void ensure_capacity(size_t required_bits);

    void update_size() {
        size_t needed_bytes = (bit_pos_ + 7) / 8;
        if (buffer_.size() < needed_bytes) buffer_.resize(needed_bytes, 0);
    }
};

}}} // namespace aoc::protocol::emit
