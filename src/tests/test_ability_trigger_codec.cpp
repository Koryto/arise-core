// Finding the ability in a ServerTriggerAbility block (docs/abilities.md).
#include "protocol/emit/ability_trigger_codec.h"
#include "protocol/emit/bunch_writer.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <vector>

using aoc::protocol::emit::AbilityTriggerCodec;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::write_intrepid_guid;

namespace {
std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}

void write_double(BunchWriter& bw, double value) {
    uint64_t raw = 0;
    std::memcpy(&raw, &value, sizeof(raw));
    bw.write_uint64(raw);
}

BunchWriter build_trigger(uint64_t ability_id, std::optional<int32_t> instance,
                          std::optional<int32_t> animation, bool write_input_vector,
                          bool pvp_force, bool write_targets,
                          const std::vector<FIntrepidNetworkGUID>& targets,
                          bool write_transform, double tx = 0.0, double ty = 0.0, double tz = 0.0) {
    BunchWriter bw;
    // 20-bit header + 1 written bit for AbilityGuid puts AbilityGuid at kMeasuredGuidOffset (21).
    bw.write_bits(0, 20);
    bw.write_bit(1);
    bw.write_uint64(ability_id);
    if (instance) { bw.write_bit(1); bw.write_int32(*instance); } else bw.write_bit(0);
    if (animation) { bw.write_bit(1); bw.write_int32(*animation); } else bw.write_bit(0);
    if (write_input_vector) {
        bw.write_bit(1);
        write_double(bw, 0.25);
        write_double(bw, -0.5);
    } else {
        bw.write_bit(0);
    }
    bw.write_bit(pvp_force ? 1 : 0);
    if (write_targets) {
        bw.write_bit(1);
        bw.write_uint16(static_cast<uint16_t>(targets.size()));
        for (const auto& g : targets) write_intrepid_guid(bw, g);
    } else {
        bw.write_bit(0);
    }
    if (write_transform) {
        bw.write_bit(1);
        bw.write_uint16(1);
        write_double(bw, 0.0); write_double(bw, 0.0); write_double(bw, 0.0);  // rot
        write_double(bw, tx);  write_double(bw, ty);  write_double(bw, tz);   // trans
        write_double(bw, 1.0); write_double(bw, 1.0); write_double(bw, 1.0);  // scale
    } else {
        bw.write_bit(0);
    }
    bw.write_bit(0);  // ItemData omitted
    return bw;
}
}

int main() {
    // The captured block of 2026-09-11, from the first bit of the subobject
    // content block: object GUID, the stably named bit, the block length and
    // then the field the client addressed.
    const auto block = bytes("7e000001000000000000000000000000"  // 128-bit component GUID
                             "0704bc5b2000c0d9ff74790a1501000000000000e07f00");
    const std::set<uint64_t> bard = {0x5429e5d3ff670000ULL, 0x5429e585b3530000ULL};
    const auto known = [&](uint64_t id) { return bard.count(id) != 0; };

    size_t position = 128;
    assert(ue5::read_bits(block.data(), block.size(), position, 1) == 1); // stably named
    const auto payload_bits = ue5::read_sip(block.data(), block.size(), position);
    assert(payload_bits == 129);

    const auto trigger = AbilityTriggerCodec::decode(block.data(), block.size(), position, payload_bits, known);
    assert(trigger);
    assert(trigger->ability_id == 0x5429e5d3ff670000ULL);
    assert(trigger->guid_offset == AbilityTriggerCodec::kMeasuredGuidOffset);

    // That trigger carries no transform, and none is invented for it.
    assert(!trigger->has_location);

    // A Magma Field trigger does, captured live on 2026-09-14 at 20:12:46:
    // 883 payload bits where Sprint and Blink send 291, because a ground
    // aimed ability writes an FTransform into `TargetTransforms`. The player
    // was aiming at a goblin standing at (-782303.9, 619104.5, 15957.9).
    const auto aimed = bytes("bc972100407fe3ff780a55020000000100000000000000000000000000000018"
                             "0000000000000000000000000000000000000000000000000060a2b79df0ff7d"
                             "12ccf40a30f94a2e128455820bc113ee0c04000000000000ff03000000000000"
                             "ff03000000000000fff3ffffff1f06");
    const std::set<uint64_t> mage = {0x5429e3ff8dfd0000ULL};
    const auto magma = AbilityTriggerCodec::decode(
        aimed.data(), aimed.size(), 0, 883, [&](uint64_t id) { return mage.count(id) != 0; });
    assert(magma);
    assert(magma->ability_id == 0x5429e3ff8dfd0000ULL);
    assert(magma->has_location);
    // The ground under the goblin, not the goblin: thirty centimetres across
    // and a metre and a half below it.
    assert(std::abs(magma->x - -782335.5) < 1.0);
    assert(std::abs(magma->y -  619095.8) < 1.0);
    assert(std::abs(magma->z -   15810.5) < 1.0);

    // And so does Tank_Wall, captured live on 2026-09-19 at 12:30:53 while
    // the player stood at (-784053.8, 476245.9). The client places the wall
    // and then asks to verify a hit on it, so it is not waiting on a
    // placement that never comes -- it sends one, and the server reported
    // none. Structurally this payload is Magma Field's: 883 bits, the same
    // scale triple and tail.
    const auto wall_payload = bytes("bc97610000663d17790ad50000000001000000000000000000000000000000"
                                    "18000000000000000000000000000000000000000000000000"
                                    "00c024f6dd91b87e12dc1245b1171ad11104c83cb715528f0c04"
                                    "000000000000ff03000000000000ff03000000000000fff3ffffff1f06");
    const std::set<uint64_t> tank = {0x5429e45cf5980001ULL};
    const auto wall = AbilityTriggerCodec::decode(
        wall_payload.data(), wall_payload.size(), 0, 883,
        [&](uint64_t id) { return tank.count(id) != 0; });
    assert(wall);
    assert(wall->ability_id == 0x5429e45cf5980001ULL);
    assert(wall->has_location);
    // Two and a half metres in front of where the player stood.
    assert(std::abs(wall->x - -783812.6) < 1.0);
    assert(std::abs(wall->y -  476264.4) < 1.0);
    assert(std::abs(wall->z -   12778.3) < 1.0);

    // A crafted block can claim any length in its outer SIP field: `decode`
    // and `aim_at` scan every offset up to `payload_bits`, so an unclamped
    // claim near 2^64 turns one packet into a scan that never returns
    // (docs/open-defects.md, "A crafted subobject block's claimed length
    // hung the server"). The fix clamps the claim to what is actually left
    // in the bunch in the caller, `log_subobject_rpc`
    // (game_server.h:4360): `payload_bits = min(claimed, end > pos ? end -
    // pos : 0)`. `end` there is the enclosing bunch's own boundary, which
    // this codec has no notion of -- `decode`/`aim_at` only ever see
    // whatever `payload_bits` their caller already decided on -- so the
    // clamp itself is not this file's to test; a case here that derived
    // `end` from `payload_bits` would just be checking that `min(x,
    // payload_bits) == payload_bits`, true for any `x`, regardless of the
    // clamp being present or not.

    // An ability the character does not know is not accepted, and neither is
    // a payload too short to hold a record id.
    const auto stranger = [](uint64_t) { return false; };
    assert(!AbilityTriggerCodec::decode(block.data(), block.size(), position, payload_bits, stranger));
    assert(!AbilityTriggerCodec::decode(block.data(), block.size(), position, 32, known));

    // Existing captures carry no explicit Targets array and do not set bPvPForceFlag.
    assert(trigger->targets.empty());
    assert(!trigger->pvp_force_flag);
    assert(magma->targets.empty());
    assert(wall->targets.empty());

    // #1376: Decode TArray<UPrimitiveComponent*> Targets across 0, 1, and 2 GUIDs,
    // with and without InputVector and TargetTransforms.
    const uint64_t kJest = 0x5429e73230110bbaULL;
    const auto knows_jest = [&](uint64_t id) { return id == kJest; };
    const FIntrepidNetworkGUID target_a{0x0102030405060708ULL, 60u, 0x11223344u};
    const FIntrepidNetworkGUID target_b{0x1112131415161718ULL, 60u, 0x55667788u};

    // 0 targets (omitted and explicit empty array).
    for (const bool write_targets : {false, true}) {
        const auto bw = build_trigger(kJest, 7, std::nullopt, false, false, write_targets, {}, false);
        const auto dec = AbilityTriggerCodec::decode(bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos(), knows_jest);
        assert(dec && dec->ability_id == kJest && dec->client_instance_id == 7 && dec->targets.empty());
        assert(!dec->pvp_force_flag);
        assert(!dec->has_location);
    }

    // 1 target without InputVector or TargetTransforms (raid-frame mouseover shape).
    {
        const auto bw = build_trigger(kJest, 11, 2, false, false, true, {target_a}, false);
        const auto dec = AbilityTriggerCodec::decode(bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos(), knows_jest);
        assert(dec && dec->client_instance_id == 11 && dec->animation_index == 2);
        assert(!dec->pvp_force_flag);
        assert(dec->targets.size() == 1);
        assert(dec->targets[0].ObjectId == target_a.ObjectId
               && dec->targets[0].ServerId == target_a.ServerId
               && dec->targets[0].Randomizer == target_a.Randomizer);
        assert(!dec->has_location);
    }

    // 2 targets with InputVector, bPvPForceFlag=true, AND TargetTransforms.
    {
        const auto bw = build_trigger(kJest, 12, 0, true, true, true, {target_a, target_b},
                                      true, -1234.5, 6789.25, 420.0);
        const auto dec = AbilityTriggerCodec::decode(bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos(), knows_jest);
        assert(dec && dec->client_instance_id == 12 && dec->animation_index == 0);
        assert(dec->pvp_force_flag);
        assert(dec->targets.size() == 2);
        assert(dec->targets[0].ObjectId == target_a.ObjectId
               && dec->targets[0].ServerId == target_a.ServerId
               && dec->targets[0].Randomizer == target_a.Randomizer);
        assert(dec->targets[1].ObjectId == target_b.ObjectId
               && dec->targets[1].ServerId == target_b.ServerId
               && dec->targets[1].Randomizer == target_b.Randomizer);
        assert(dec->has_location);
        assert(std::abs(dec->x - -1234.5) < 1e-6);
        assert(std::abs(dec->y -  6789.25) < 1e-6);
        assert(std::abs(dec->z -   420.0) < 1e-6);
    }

    // Crafted oversized target count must be rejected cleanly without out-of-bounds read.
    {
        BunchWriter bw;
        bw.write_bits(0, 20);
        bw.write_bit(1);
        bw.write_uint64(kJest);
        bw.write_bit(0);  // ClientInstanceId omitted
        bw.write_bit(0);  // AnimationIndex omitted
        bw.write_bit(0);  // InputVector omitted
        bw.write_bit(0);  // bPvPForceFlag
        bw.write_bit(1);  // Targets written
        bw.write_uint16(100);  // claims 100 GUIDs (12800 bits) with 0 bits remaining
        const auto dec = AbilityTriggerCodec::decode(bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos(), knows_jest);
        assert(dec && dec->ability_id == kJest && dec->targets.empty());
    }

    std::cout << "test_ability_trigger_codec: ok\n";
    return 0;
}
