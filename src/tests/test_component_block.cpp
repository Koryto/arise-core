// Component block emission: stably-named and dynamic component blocks, and NewActor opens.
#include "protocol/emit/component_block.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

using namespace aoc::protocol::emit;

namespace {

void test_append_component_block_case(size_t body_bits, bool rep_layout,
                                      uint32_t server_id, uint32_t randomizer,
                                      bool use_defaults) {
    BunchWriter body;
    for (size_t i = 0; i < body_bits; ++i) {
        body.write_bit(static_cast<int>((i * 3 + 1) & 1));
    }
    assert(body.bit_pos() == body_bits);

    const uint64_t guid = 0x1000104ULL + body_bits;
    BunchWriter out;
    if (use_defaults) {
        append_component_block(out, body, guid, rep_layout);
    } else {
        append_component_block(out, body, guid, rep_layout, server_id, randomizer);
    }

    const auto* data = out.data();
    const auto len = out.bytes().size();
    size_t at = 0;

    // Decode flag bits: rep_layout followed by subobject indicator bit (0)
    assert(ue5::read_bits(data, len, at, 1) == (rep_layout ? 1 : 0));
    assert(ue5::read_bits(data, len, at, 1) == 0);

    // Decode 64-bit guid, 32-bit server_id, and 32-bit randomizer
    assert(ue5::read_bits(data, len, at, 64) == guid);
    assert(ue5::read_bits(data, len, at, 32) == (use_defaults ? 0u : server_id));
    assert(ue5::read_bits(data, len, at, 32) == (use_defaults ? 0u : randomizer));

    // Stably-named bit must be 1 for pre-exported subobjects
    assert(ue5::read_bits(data, len, at, 1) == 1);

    // Payload size encoded as UE5 SerializeIntPacked (SIP)
    assert(ue5::read_sip(data, len, at) == body_bits);

    // Payload body bits read back equal the body's bits, bit for bit
    for (size_t i = 0; i < body_bits; ++i) {
        assert(ue5::read_bits(data, len, at, 1) == ue5::read_bits_at(body.data(), body.bytes().size(), i, 1));
    }

    // Read position must exactly match the writer's final bit position
    assert(at == out.bit_pos());

    // SIP varint width is 8 bits below 128 and 16 bits from 128 up (131 header bits before SIP)
    const size_t sip_bits = (body_bits < 128) ? 8 : 16;
    assert(out.bit_pos() == 131 + sip_bits + body_bits);
}

void test_append_dynamic_component_block_case(size_t body_bits, bool rep_layout,
                                              bool use_default_rep_layout) {
    BunchWriter body;
    for (size_t i = 0; i < body_bits; ++i) {
        body.write_bit(static_cast<int>((i * 5 + 2) & 1));
    }
    assert(body.bit_pos() == body_bits);

    const FIntrepidNetworkGUID guid{0x2000204ULL, 12, 0x11223344u};
    const FIntrepidNetworkGUID class_guid{3582454228883901891ULL, 0, 0};

    BunchWriter out;
    if (use_default_rep_layout) {
        append_dynamic_component_block(out, body, guid, class_guid);
    } else {
        append_dynamic_component_block(out, body, guid, class_guid, rep_layout);
    }

    const auto* data = out.data();
    const auto len = out.bytes().size();
    size_t at = 0;

    // Decode flag bits: rep_layout followed by subobject indicator bit (0)
    const bool expected_rep_layout = use_default_rep_layout ? true : rep_layout;
    assert(ue5::read_bits(data, len, at, 1) == (expected_rep_layout ? 1 : 0));
    assert(ue5::read_bits(data, len, at, 1) == 0);

    // Decode subobject NetGUID: 64-bit ObjectId, 32-bit ServerId, 32-bit Randomizer
    assert(ue5::read_bits(data, len, at, 64) == guid.ObjectId);
    assert(ue5::read_bits(data, len, at, 32) == guid.ServerId);
    assert(ue5::read_bits(data, len, at, 32) == guid.Randomizer);

    // bStablyNamed = 0 for dynamic subobjects created by this bunch
    assert(ue5::read_bits(data, len, at, 1) == 0);

    // bDestroyed = 0
    assert(ue5::read_bits(data, len, at, 1) == 0);

    // Decode class NetGUID: 64-bit ObjectId, 32-bit ServerId, 32-bit Randomizer
    assert(ue5::read_bits(data, len, at, 64) == class_guid.ObjectId);
    assert(ue5::read_bits(data, len, at, 32) == class_guid.ServerId);
    assert(ue5::read_bits(data, len, at, 32) == class_guid.Randomizer);

    // Outer bit: 1 indicating the actor is this subobject's outer
    assert(ue5::read_bits(data, len, at, 1) == 1);

    // Payload size encoded as UE5 SerializeIntPacked (SIP)
    assert(ue5::read_sip(data, len, at) == body_bits);

    // Payload body bits read back equal the body's bits, bit for bit
    for (size_t i = 0; i < body_bits; ++i) {
        assert(ue5::read_bits(data, len, at, 1) == ue5::read_bits_at(body.data(), body.bytes().size(), i, 1));
    }

    // Read position must exactly match the writer's final bit position
    assert(at == out.bit_pos());

    // 261 header bits before SIP (docs/gathering-wire.md "Loot piles across all captures")
    const size_t sip_bits = (body_bits < 128) ? 8 : 16;
    assert(out.bit_pos() == 261 + sip_bits + body_bits);
}

} // namespace

int main() {
    // ── append_component_block: body lengths across the SIP varint width boundary ──
    const size_t body_sizes[] = {0, 7, 8, 127, 128, 130};
    for (const size_t sz : body_sizes) {
        // Default server_id and randomizer with rep_layout=true across body lengths 0, 7, 8, 127, 128, 130
        test_append_component_block_case(sz, /*rep_layout=*/true, 0, 0, /*use_defaults=*/true);
    }

    // Explicit non-zero server_id and randomizer round-trip through 128-bit NetGUID layout
    test_append_component_block_case(8, /*rep_layout=*/true, 42, 0xdeadbeefu, /*use_defaults=*/false);

    // Explicit rep_layout=false encodes rep_layout bit as 0 with defaults
    test_append_component_block_case(8, /*rep_layout=*/false, 0, 0, /*use_defaults=*/true);

    // Explicit rep_layout=false with explicit non-zero server_id and randomizer
    test_append_component_block_case(128, /*rep_layout=*/false, 77, 0x12345678u, /*use_defaults=*/false);

    // ── append_dynamic_component_block: default rep_layout and explicit false ──
    // Default rep_layout (true) with non-empty payload across 127/128 SIP boundary
    test_append_dynamic_component_block_case(130, /*rep_layout=*/true, /*use_default_rep_layout=*/true);

    // Explicit rep_layout=false with empty body: 261 header bits + 8 SIP(0) bits = 269 total bits
    // bit-for-bit against captured_lootpile_open_pkt911.meta.txt [2195,2464)
    test_append_dynamic_component_block_case(0, /*rep_layout=*/false, /*use_default_rep_layout=*/false);

    // Explicit rep_layout=true with empty body
    test_append_dynamic_component_block_case(0, /*rep_layout=*/true, /*use_default_rep_layout=*/false);

    // ── new_actor: rotation compression and invariance relationships ──
    const FIntrepidNetworkGUID actor{436838, 29, 420754279u};
    const uint64_t archetype = 0xe3a5fcda1f94b8c7ULL; // Default__LootPile CDO
    const double x = -969837.46, y = 408023.3, z = 15286.6;

    BunchWriter no_rot;
    new_actor(no_rot, actor, archetype, x, y, z, std::nullopt);

    BunchWriter rot_zero;
    new_actor(rot_zero, actor, archetype, x, y, z, std::array<double, 3>{0.0, 0.0, 0.0});

    // Output with no rotation is 3 bits shorter than with rotation {0, 0, 0}
    assert(no_rot.bit_pos() + 3 == rot_zero.bit_pos());

    // Omitting rotation parameter defaults to std::nullopt and matches byte for byte
    BunchWriter rot_default;
    new_actor(rot_default, actor, archetype, x, y, z);
    assert(rot_default.bit_pos() == no_rot.bit_pos());
    assert(std::memcmp(rot_default.data(), no_rot.data(), rot_default.byte_size()) == 0);

    // {90, 0, 0} adds a 16-bit compressed non-zero uint16, making it 16 bits longer than {0, 0, 0}
    BunchWriter rot_90;
    new_actor(rot_90, actor, archetype, x, y, z, std::array<double, 3>{90.0, 0.0, 0.0});
    assert(rot_90.bit_pos() == rot_zero.bit_pos() + 16);

    // {-90, 0, 0} and {270, 0, 0} normalize to identical compressed angle (49152) and byte-identical output
    BunchWriter rot_neg90;
    new_actor(rot_neg90, actor, archetype, x, y, z, std::array<double, 3>{-90.0, 0.0, 0.0});
    BunchWriter rot_270;
    new_actor(rot_270, actor, archetype, x, y, z, std::array<double, 3>{270.0, 0.0, 0.0});
    assert(rot_neg90.bit_pos() == rot_270.bit_pos());
    assert(std::memcmp(rot_neg90.data(), rot_270.data(), rot_neg90.byte_size()) == 0);

    // {360, 0, 0} wraps modulo 360.0 to 0 and produces byte-identical output to {0, 0, 0}
    BunchWriter rot_360;
    new_actor(rot_360, actor, archetype, x, y, z, std::array<double, 3>{360.0, 0.0, 0.0});
    assert(rot_360.bit_pos() == rot_zero.bit_pos());
    assert(std::memcmp(rot_360.data(), rot_zero.data(), rot_360.byte_size()) == 0);

    // The rotation is the end of the block: bHasRotation, then per axis (pitch, yaw, roll) a flag and, when it is set, the angle as a
    // 16-bit fraction of a full turn (90 degrees is 65536 / 4), then bHasScale and bHasVelocity, both clear. Read it back from the
    // end, and check that the parse uses up exactly the bits it was given.
    auto rotation_tail = [](const BunchWriter& w, size_t tail_bits) {
        std::vector<uint64_t> fields;
        size_t at = w.bit_pos() - tail_bits;
        fields.push_back(ue5::read_bits(w.data(), w.byte_size(), at, 1));                  // bHasRotation
        for (int axis = 0; axis < 3; ++axis) {
            const auto flag = ue5::read_bits(w.data(), w.byte_size(), at, 1);
            fields.push_back(flag);
            if (flag) fields.push_back(ue5::read_bits(w.data(), w.byte_size(), at, 16));
        }
        fields.push_back(ue5::read_bits(w.data(), w.byte_size(), at, 1));                  // bHasScale
        fields.push_back(ue5::read_bits(w.data(), w.byte_size(), at, 1));                  // bHasVelocity
        assert(at == w.bit_pos());
        return fields;
    };
    {
        size_t at = no_rot.bit_pos() - 3;                                                    // no rotation: three clear bits
        assert(ue5::read_bits(no_rot.data(), no_rot.byte_size(), at, 3) == 0);
    }
    assert((rotation_tail(rot_zero, 6) == std::vector<uint64_t>{1, 0, 0, 0, 0, 0}));
    assert((rotation_tail(rot_360, 6) == std::vector<uint64_t>{1, 0, 0, 0, 0, 0}));
    assert((rotation_tail(rot_90, 22) == std::vector<uint64_t>{1, 1, 16384, 0, 0, 0, 0}));
    assert((rotation_tail(rot_270, 22) == std::vector<uint64_t>{1, 1, 49152, 0, 0, 0, 0}));
    assert((rotation_tail(rot_neg90, 22) == std::vector<uint64_t>{1, 1, 49152, 0, 0, 0, 0}));
    {
        BunchWriter yaw_only;
        new_actor(yaw_only, actor, archetype, x, y, z, std::array<double, 3>{0.0, 45.0, 0.0});
        assert((rotation_tail(yaw_only, 22) == std::vector<uint64_t>{1, 0, 1, 8192, 0, 0, 0}));
        BunchWriter roll_only;
        new_actor(roll_only, actor, archetype, x, y, z, std::array<double, 3>{0.0, 0.0, 180.0});
        assert((rotation_tail(roll_only, 22) == std::vector<uint64_t>{1, 0, 0, 1, 32768, 0, 0}));
        BunchWriter all_three;
        new_actor(all_three, actor, archetype, x, y, z, std::array<double, 3>{45.0, 90.0, 180.0});
        assert((rotation_tail(all_three, 54) == std::vector<uint64_t>{1, 1, 8192, 1, 16384, 1, 32768, 0, 0}));
    }

    // Determinism: calling new_actor twice with identical arguments produces byte-identical output
    BunchWriter call1;
    new_actor(call1, actor, archetype, x, y, z, std::array<double, 3>{45.0, 90.0, 180.0});
    BunchWriter call2;
    new_actor(call2, actor, archetype, x, y, z, std::array<double, 3>{45.0, 90.0, 180.0});
    assert(call1.bit_pos() == call2.bit_pos());
    assert(std::memcmp(call1.data(), call2.data(), call1.byte_size()) == 0);

    // A different archetype alters the 128-bit NetGUID bytes without changing total bit length
    const uint64_t diff_archetype = 0x123456789abcdef0ULL;
    BunchWriter diff_arch;
    new_actor(diff_arch, actor, diff_archetype, x, y, z, std::nullopt);
    assert(diff_arch.bit_pos() == no_rot.bit_pos());
    assert(std::memcmp(diff_arch.data(), no_rot.data(), diff_arch.byte_size()) != 0);

    std::cout << "component block: stably-named, dynamic, and new_actor verified\n";
    return 0;
}
