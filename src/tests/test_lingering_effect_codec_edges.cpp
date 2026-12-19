// The two handles the existing test only ever compared to themselves: the
// bool probe's `bFadingOut` (23) and `ActivationFxCount` (32), pinned by exact
// bytes rather than by identity with the constant under test.
#include "protocol/emit/lingering_effect_codec.h"
#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <iostream>

using aoc::protocol::emit::LingeringEffectCodec;
using aoc::protocol::emit::LingeringEffectState;

namespace {
// The stream back out, independent of the writer that produced it.
struct Bits {
    const uint8_t* data;
    std::size_t bits;
    std::size_t at = 0;
    uint64_t take(int n) {
        uint64_t value = 0;
        for (int i = 0; i < n; ++i, ++at)
            value |= static_cast<uint64_t>((data[at >> 3] >> (at & 7)) & 1) << i;
        return value;
    }
    // The client's SerializeIntPacked: seven bits a byte, low byte first,
    // bit 0 of each byte the continuation flag.
    uint64_t sip() {
        uint64_t value = 0;
        for (int shift = 0;; shift += 7) {
            const uint64_t byte = take(8);
            value |= (byte >> 1) << shift;
            if (!(byte & 1)) return value;
        }
    }
};
}

int main() {
    // ── kFadingOut ──────────────────────────────────────────────────────────
    //
    // The header's own layout walk (lingering_effect_codec.h:59-67) numbers
    // this class's commands off `AActor`'s eighteen and lands them as
    //     23 bFadingOut   24 LingeringEffectId   25 SourceRecordGuid
    // so the probe's handle is 23, one below `LingeringEffectId`. Stated
    // directly so a wrong constant cannot pass by comparing to itself.
    assert(LingeringEffectCodec::kFadingOut == 23);
    // 23 and 24 are adjacent commands on the same layout, so they cannot be
    // the same handle: this catches the constant without pinning its value.
    assert(LingeringEffectCodec::kFadingOut + 1 == LingeringEffectCodec::kLingeringEffectId);

    // fading_out_probe() is one bit of checksum, one packed handle, one bool,
    // one packed terminator: 1 + 8 + 1 + 8. A handle of 23 fits in a single
    // packed byte (23 < 128), so the stream is 18 bits and three bytes.
    const auto probe = LingeringEffectCodec::fading_out_probe();
    assert(probe.bit_pos() == 18);
    assert(probe.byte_size() == 3);

    Bits probe_bits{probe.data(), probe.bit_pos()};
    assert(probe_bits.take(1) == 0);            // no checksum
    assert(probe_bits.at == 1);
    assert(probe_bits.sip() == 23);             // bFadingOut, not a neighbour
    assert(probe_bits.at == 9);
    assert(probe_bits.take(1) == 0);            // the bool: one bit, not fading
    assert(probe_bits.sip() == 0);              // end of the stream
    assert(probe_bits.at == 18);

    // Byte for byte, from write_sip(23) == (23 << 1) == 0x2E landing at bit 1:
    // the packed byte straddles byte 0 (its low seven bits) and byte 1 (its
    // continuation bit, zero), giving 0x5C and then nothing but the bool and
    // the zero terminator.
    assert(probe.data()[0] == 0x5C);
    assert(probe.data()[1] == 0x00);
    assert(probe.data()[2] == 0x00);

    // ── kActivationFxCount ──────────────────────────────────────────────────
    //
    // Same layout walk continued. bPvPForceFlag is 27; LingeringZoneInstGuid
    // is an FGuid and expands into four commands, 28 to 31, which is exactly
    // what the header says it does ("FGuid, four leaves", unlike FRepMovement
    // and FRotator). ActivationFxCount follows them: 32.
    assert(LingeringEffectCodec::kActivationFxCount == 32);
    // bPvPForceFlag is one past 26, LingeringZoneInstGuid takes the four after
    // it, and ActivationFxCount is the next command off.
    assert(LingeringEffectCodec::kSourceRecordType + 1 // 27, bPvPForceFlag
               + 4                                        // the four FGuid leaves
               + 1                                        // this handle
           == LingeringEffectCodec::kActivationFxCount);
    // Distinct from every handle the stream already carries.
    assert(LingeringEffectCodec::kActivationFxCount != LingeringEffectCodec::kSourceRecordType);
    assert(LingeringEffectCodec::kActivationFxCount != LingeringEffectCodec::kFadingOut);

    // playtest's open is retail's (c8fda547): ActivationFxCount is never in
    // the initial state -- retail writes handle 32 in none of twenty zone
    // opens -- and goes as a change a tick later (`activation_fx`), where
    // its RepNotify has a live actor to play on. That delta is checksum 1 +
    // packed 32 (8) + int32 count (32) + terminator (8) = 49 bits.
    const auto eruption = LingeringEffectCodec::activation_fx(1);
    assert(eruption.bit_pos() == 49);
    Bits fx_bits{eruption.data(), eruption.bit_pos()};
    assert(fx_bits.take(1) == 0);
    assert(fx_bits.sip() == LingeringEffectCodec::kActivationFxCount);
    assert(fx_bits.take(32) == 1);              // one eruption
    assert(fx_bits.sip() == 0);
    assert(fx_bits.at == eruption.bit_pos());

    // And the open itself carries no count: walk a bare open to its end.
    LingeringEffectState bare;
    bare.record = 1;
    const auto bare_stream = LingeringEffectCodec::initial_state(bare);
    Bits bare_bits{bare_stream.data(), bare_stream.bit_pos()};
    assert(bare_bits.take(1) == 0);
    for (;;) {
        const auto handle = bare_bits.sip();
        assert(handle != LingeringEffectCodec::kActivationFxCount);
        if (handle == 0) break;
        if (handle == LingeringEffectCodec::kRemoteRole || handle == LingeringEffectCodec::kRole) bare_bits.take(3);
        else if (handle == LingeringEffectCodec::kLingeringEffectId) {
            const auto record = bare_bits.take(64);
            assert(record == 1);
        }
        else bare_bits.take(32);                // the FGuid leaves
    }
    assert(bare_bits.at == bare_stream.bit_pos());

    std::cout << "test_lingering_effect_codec_edges: ok\n";
    return 0;
}
