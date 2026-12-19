// The actor-open state of a pool of lava (docs/abilities.md).
#include "protocol/emit/lingering_effect_codec.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <string>

using aoc::protocol::emit::LingeringEffectCodec;
using aoc::protocol::emit::LingeringEffectState;

namespace {
// The stream back out, so the test reads what the client will.
struct Reader {
    const uint8_t* data; size_t bits; size_t at = 0;
    uint64_t take(int n) {
        uint64_t value = 0;
        for (int i = 0; i < n; ++i, ++at)
            value |= static_cast<uint64_t>((data[at >> 3] >> (at & 7)) & 1) << i;
        return value;
    }
    // The client's SerializeIntPacked: seven bits a byte, low byte first.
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
    // Mage_MagmaField_LingeringField, left by Mage_MagmaField.
    LingeringEffectState state;
    state.record = 0x5429e3ff8fdc0003ULL;
    state.source_record = 0x5429e3ff8dfd0000ULL;
    state.source_type = 0x198cb7f1dd552cb7ULL;

    // Handles ascend, which the client's layout walk requires: it counts
    // commands forward and never goes back.
    assert(LingeringEffectCodec::kLingeringEffectId < LingeringEffectCodec::kSourceRecordGuid);
    assert(LingeringEffectCodec::kSourceRecordGuid < LingeringEffectCodec::kSourceRecordType);
    assert(LingeringEffectCodec::kSourceRecordType < LingeringEffectCodec::kActivationFxCount);
    assert(LingeringEffectCodec::kRemoteRole < LingeringEffectCodec::kRole);
    assert(LingeringEffectCodec::kRole < LingeringEffectCodec::kInstigator);
    assert(LingeringEffectCodec::kInstigator < LingeringEffectCodec::kLingeringEffectGuid);
    assert(LingeringEffectCodec::kSourceRecordType < LingeringEffectCodec::kLingeringZoneInstGuid);

    state.instigator = {0x1001200, 60, 0x72094D14};
    state.effect_guid = {11u, 12u, 13u, 14u};
    state.zone_inst_guid = {21u, 22u, 23u, 24u};
    const auto stream = LingeringEffectCodec::initial_state(state);
    Reader read{stream.data(), stream.bit_pos()};
    assert(read.take(1) == 0);                                   // no checksum
    assert(read.sip() == LingeringEffectCodec::kRemoteRole);
    assert(read.take(3) == 1);                                   // ROLE_SimulatedProxy
    assert(read.sip() == LingeringEffectCodec::kRole);
    assert(read.take(3) == 4);                                   // ROLE_Authority
    assert(read.sip() == LingeringEffectCodec::kInstigator);
    read.take(64); read.take(32); read.take(32);                 // the casting pawn
    for (uint32_t leaf = 0; leaf < 4; ++leaf) {
        assert(read.sip() == LingeringEffectCodec::kLingeringEffectGuid + leaf);
        assert(read.take(32) == state.effect_guid[leaf]);
    }
    assert(read.sip() == LingeringEffectCodec::kLingeringEffectId);
    assert(read.take(64) == state.record);
    assert(read.sip() == LingeringEffectCodec::kSourceRecordGuid);
    assert(read.take(64) == state.source_record);
    assert(read.sip() == LingeringEffectCodec::kSourceRecordType);
    assert(read.take(64) == state.source_type);
    for (uint32_t leaf = 0; leaf < 4; ++leaf) {
        assert(read.sip() == LingeringEffectCodec::kLingeringZoneInstGuid + leaf);
        assert(read.take(32) == state.zone_inst_guid[leaf]);
    }
    assert(read.sip() == 0);                                     // and the end
    assert(read.at == stream.bit_pos());

    // The handles the client named: it resolved handle 25 to SourceRecordGuid
    // and reported Parent=16 and Cmd=24 alongside, which fixes the whole
    // block and agrees with every earlier refusal.
    assert(LingeringEffectCodec::kLingeringEffectId == 24);
    assert(LingeringEffectCodec::kSourceRecordGuid == 25);
    assert(LingeringEffectCodec::kSourceRecordType == 26);

    // Whose field it is (Bard round 11): a dance's field anchors its particle
    // effect on its instigator, and the client played nothing without one.
    // AActor's `Instigator`, handle 18, before the class's own handles, as an
    // Intrepid NetGUID: ObjectId low and high words, ServerId, Randomizer.
    {
        LingeringEffectState dance;
        dance.record = 0x5429e58d9ff0034fULL;         // Bard_Dance_Maddening
        dance.source_record = 0x5429e585b3530000ULL;
        dance.source_type = 0x198cb7f1dd552cb7ULL;
        dance.instigator = aoc::protocol::emit::FIntrepidNetworkGUID{0x1af0902ULL, 60, 0x7e662eb3};
        assert(LingeringEffectCodec::kInstigator == 18);
        assert(LingeringEffectCodec::kInstigator < LingeringEffectCodec::kLingeringEffectId);
        // The full retail open (playtest c8fda547/d9476a60/bde5fec7): the two
        // roles come first, then the instigator, then the effect FGuid.
        const auto with = LingeringEffectCodec::initial_state(dance);
        Reader in{with.data(), with.bit_pos()};
        assert(in.take(1) == 0);
        assert(in.sip() == LingeringEffectCodec::kRemoteRole);
        in.take(3);
        assert(in.sip() == LingeringEffectCodec::kRole);
        in.take(3);
        assert(in.sip() == LingeringEffectCodec::kInstigator);
        assert(in.take(32) == 0x1af0902ULL);
        assert(in.take(32) == 0);
        assert(in.take(32) == 60);
        assert(in.take(32) == 0x7e662eb3);
        assert(in.sip() == LingeringEffectCodec::kLingeringEffectGuid);
        // Without one, no handle 18: the roles go straight to the FGuid.
        dance.instigator.reset();
        const auto without = LingeringEffectCodec::initial_state(dance);
        Reader bare{without.data(), without.bit_pos()};
        assert(bare.take(1) == 0);
        assert(bare.sip() == LingeringEffectCodec::kRemoteRole);
        bare.take(3);
        assert(bare.sip() == LingeringEffectCodec::kRole);
        bare.take(3);
        assert(bare.sip() == LingeringEffectCodec::kLingeringEffectGuid);
    }

    // A field with no record is nothing to say, not a stream of zeros.
    assert(LingeringEffectCodec::initial_state({}).bit_pos() == 0);

    // The class path is what the design string pool spells, exactly.
    assert(std::string(LingeringEffectCodec::kClassPath)
           == "/Script/GameSystemsPlugin.AoCAbilityLingeringEffect");
    std::cout << "test_lingering_effect_codec: ok\n";
    return 0;
}
