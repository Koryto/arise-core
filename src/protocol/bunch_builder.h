// ============================================================================
//  protocol/bunch_builder.h
//
//  Low-level bit-stream writer used by actor builders to emit UE5 bunch
//  payload bytes.  Mirrors the semantics of UE5's FBitWriter (LSB-first
//  within each byte, bit-granular append, grows automatically).
//
//  All actor builders (player_controller, characters, npcs, ...) write
//  into a BunchBuffer via this interface.  Higher-level helpers
//  (write_sip, write_fstring, write_compressed_rotator, ...) are thin
//  wrappers around the primitive write_bits() call.
//
//  Design choice: we keep this module standalone — no dependency on
//  game_server.h — so it can be unit-tested in isolation, and so the
//  protocol/ module stays portable (could compile outside the server
//  if needed for tools).
// ============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc { namespace protocol {

/// A bit-granular, append-only write buffer.  Grows automatically as
/// bits are pushed.  When the buffer is done, `bytes()` returns the
/// packed byte representation and `bit_count()` returns the exact
/// number of valid bits (may be non-multiple of 8).
class BunchBuffer {
public:
    BunchBuffer() = default;

    /// Append `n` low-order bits of `value` to the buffer.  Bit 0 of
    /// `value` is emitted first (LSB-first within byte, matching UE5's
    /// FBitWriter).
    void write_bits(uint64_t value, int n);

    /// Append a raw byte array (bit-accurate).  `n_bits` can be less
    /// than `src.size() * 8` if the source tail is partial.
    void write_raw_bits(const uint8_t* src, std::size_t src_byte_count,
                        std::size_t n_bits);

    // ── UE5-specific helpers ───────────────────────────────────────────

    /// SerializeIntPacked (variable length: 7 data bits per byte + 1 continuation).
    void write_sip(uint64_t value);

    /// SerializeInt(Max) — adaptive: writes bits one at a time while
    /// (Value + Mask < Max).  Matches FBitWriter::SerializeInt.
    void write_serialize_int(uint32_t value, uint32_t max_val);

    /// UE5 FString: int32 SaveNum (char count including NUL) + char data.
    /// SaveNum > 0 → ANSI (8 bits per char).  SaveNum < 0 → UTF-16LE.
    /// Empty string emits just the zero count.
    void write_fstring_ansi(const std::string& s);

    /// FRotator::NetSerialize → SerializeCompressedShort layout.
    /// Emits: 1 bit (bPitchNonZero) [+ 16 bits if set] repeated for yaw+roll.
    void write_compressed_rotator(uint16_t pitch, uint16_t yaw, uint16_t roll);

    /// ConditionallySerializeQuantizedVector — 1 bit wasSerialized,
    /// optional 1 bit shouldQuantize, optional vector.  If not serialized
    /// the field defaults client-side (Location→zero, Scale→one, etc.).
    ///
    /// Passing `was_serialized = false` emits just the 1-bit clear flag.
    void write_conditional_vector_stub(bool was_serialized);

    // ── Accessors ──────────────────────────────────────────────────────

    std::size_t bit_count() const { return bit_count_; }
    std::size_t byte_size() const { return (bit_count_ + 7) / 8; }
    const std::vector<uint8_t>& bytes() const { return data_; }
    std::vector<uint8_t>&       bytes()       { return data_; }

    /// Clear the buffer (reuse without reallocation).
    void reset() {
        std::fill(data_.begin(), data_.end(), 0);
        bit_count_ = 0;
    }

private:
    std::vector<uint8_t> data_;
    std::size_t          bit_count_ = 0;
};

}} // namespace aoc::protocol
