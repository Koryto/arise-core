// A mob's movement against retail (protocol/emit/npc_movement_codec.h).
//
// Three consecutive updates of one Kaelan mob in
// aoc_rogue_skill_sleep_dart_20260204_072227, channel 26: standing, starting
// to walk (the update that carries handle 67), and walking.
#include "protocol/emit/npc_movement_codec.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::NpcMovement;
using aoc::protocol::emit::NpcMovementCodec;

static bool same(const BunchWriter& writer, size_t bits, const std::vector<uint8_t>& retail) {
    if (writer.bit_pos() != bits || retail.size() * 8 < bits) return false;
    for (size_t bit = 0; bit < bits; ++bit) {
        const bool ours = (writer.data()[bit / 8] >> (bit % 8)) & 1;
        const bool theirs = (retail[bit / 8] >> (bit % 8)) & 1;
        if (ours != theirs) {
            std::cerr << "differs at bit " << bit << "\n";
            return false;
        }
    }
    return true;
}

int main() {
    // 23:22:31.680, standing: velocity is three 1-bit zeros.
    NpcMovement standing;
    standing.x_cm = -1039228.36; standing.y_cm = 469791.03; standing.z_cm = 15276.44;
    standing.yaw_deg = 292.5;
    standing.server_seconds = 328560.59375f;
    assert(same(NpcMovementCodec::payload(standing), 174,
        {0x1c, 0x80, 0xcb, 0x36, 0xe4, 0x9c, 0x1f, 0xd8, 0xcc, 0xc2, 0xf5, 0x74, 0x01, 0x42,
         0x0b, 0x82, 0xcf, 0x84, 0x1b, 0x28, 0x12, 0x00}));

    // 23:22:31.746, the first step: handle 67 goes to 1.
    NpcMovement starting;
    starting.x_cm = -1039227.59; starting.y_cm = 469789.19; starting.z_cm = 15276.43;
    starting.yaw_deg = 292.5;
    starting.vx_cm_s = 25; starting.vy_cm_s = -59;
    starting.server_seconds = 328560.6875f;
    starting.gait = 1;
    assert(same(NpcMovementCodec::payload(starting), 204,
        {0x1c, 0x80, 0x9b, 0x3b, 0xe4, 0x9c, 0x67, 0xd7, 0xcc, 0xb2, 0xf5, 0x74, 0x01, 0x42,
         0x3b, 0x66, 0x8a, 0x00, 0x3e, 0x16, 0x6e, 0xa0, 0x48, 0x86, 0x01, 0x00}));

    // 23:22:31.879, walking at (113, -271): ten bits a velocity component.
    NpcMovement walking;
    walking.x_cm = -1039217.13; walking.y_cm = 469764.09; walking.z_cm = 15276.22;
    walking.yaw_deg = 292.5;
    walking.vx_cm_s = 113; walking.vy_cm_s = -271;
    walking.server_seconds = 328560.8125f;
    assert(same(NpcMovementCodec::payload(walking), 201,
        {0x1c, 0x80, 0xfb, 0x7c, 0xe4, 0x9c, 0x99, 0xcd, 0xcc, 0x62, 0xf4, 0x74, 0x01, 0x42,
         0x53, 0xc6, 0x11, 0x2f, 0x00, 0x7c, 0x34, 0xdc, 0x40, 0x91, 0x00, 0x00}));

    // The yaw byte: 208 is 292.5 degrees, and a turn wraps.
    assert(NpcMovementCodec::yaw_byte(292.5) == 208);
    assert(NpcMovementCodec::yaw_byte(-67.5) == 208);
    assert(NpcMovementCodec::yaw_byte(0) == 0 && NpcMovementCodec::yaw_byte(360) == 0);

    // Widths: zero takes one bit, and a sign needs its own.
    assert(NpcMovementCodec::bits_for(0) == 1 && NpcMovementCodec::bits_for(-1) == 1);
    assert(NpcMovementCodec::bits_for(113) == 8 && NpcMovementCodec::bits_for(-271) == 10);
    assert(NpcMovementCodec::bits_for(-103922836) == 28);

    // The block: two flag bits, the payload length, the payload.
    const auto block = NpcMovementCodec::block(walking);
    assert(block.bit_pos() == 2 + 16 + 201);

    bool threw = false;
    try { NpcMovement bad; bad.gait = 16; NpcMovementCodec::payload(bad); } catch (const std::invalid_argument&) { threw = true; }
    assert(threw);

    std::cout << "npc movement: three captured updates rebuilt\n";
    return 0;
}
