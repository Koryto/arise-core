#pragma once
// Where a monster is and where it is going, as the client's simulated proxy
// reads it.
//
// Retail moves a mob with one actor property block on the mob's own channel,
// sent unreliably about every 66 ms while it moves and a few times more after
// it stops. Decoded out of the rogue captures (a Kaelan mob walking past in
// `aoc_rogue_skill_sleep_dart`), and every bit accounted for:
//
//     [0]                          the leading bit every property block carries
//     [SIP 7]  ReplicatedMovement  (AActor's seventh replicated property)
//              [4]   flags: sleep, physics, server frame, server handle -- 0
//              loc   UE::Net::WriteQuantizedVector at 0.01 cm
//              rot   FRotator::SerializeCompressed: per axis a bit, and the
//                    byte only when the axis is non-zero
//              vel   WriteQuantizedVector at 1 cm/s
//              [1]   bRepAcceleration -- 0
//     [SIP 31] a float: the server's clock in seconds, one per update
//     [SIP 67] 4 bits, only when it changes: 1 as a walk starts, 0 as it stops
//     [SIP 0]
//
// A quantized vector is a 7-bit header -- bit 6 set, the low six the width --
// then three two's-complement components of that width, the width being the
// fewest bits that hold all three. A mob standing at (-1039217.13, 469764.09,
// 15276.22) walking at (113, -271, 0) is 28 bits a component for where and 10
// for how fast; standing still, the velocity is 1 bit of nothing apiece.
// `test_npc_movement_codec` rebuilds two captured updates from this, bit for
// bit.
//
// The yaw byte is the direction the mob faces, a turn in 256ths: 208 is
// 292.5 degrees, which is where (+7.07, -16.96) per update points.
#include "protocol/emit/bunch_writer.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>

namespace aoc::protocol::emit {

struct NpcMovement {
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
    double vx_cm_s = 0, vy_cm_s = 0, vz_cm_s = 0;
    float server_seconds = 0;
    // Handle 67, sent as a walk starts (1) and as it stops (0); nothing in
    // between. Retail also sends 2, 5, 6, 9 and 10 around turns, which this
    // server does not model.
    std::optional<uint8_t> gait;
};

class NpcMovementCodec {
public:
    static constexpr uint32_t kReplicatedMovement = 7;
    static constexpr uint32_t kServerSeconds = 31;
    static constexpr uint32_t kGait = 67;

    static BunchWriter payload(const NpcMovement& move) {
        if (!std::isfinite(move.x_cm) || !std::isfinite(move.y_cm) || !std::isfinite(move.z_cm) ||
            !std::isfinite(move.vx_cm_s) || !std::isfinite(move.vy_cm_s) || !std::isfinite(move.vz_cm_s) ||
            !std::isfinite(move.yaw_deg))
            throw std::invalid_argument("NPC movement must be finite");
        if (move.gait && *move.gait > 15) throw std::invalid_argument("NPC gait is four bits");
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kReplicatedMovement);
        out.write_bits(0, 4);
        write_vector(out, std::llround(move.x_cm * 100.0), std::llround(move.y_cm * 100.0),
                     std::llround(move.z_cm * 100.0));
        out.write_bit(0);                                  // pitch
        const auto yaw = yaw_byte(move.yaw_deg);
        out.write_bit(yaw != 0);
        if (yaw) out.write_uint8(yaw);
        out.write_bit(0);                                  // roll
        write_vector(out, std::llround(move.vx_cm_s), std::llround(move.vy_cm_s),
                     std::llround(move.vz_cm_s));
        out.write_bit(0);                                  // bRepAcceleration
        out.write_sip(kServerSeconds);
        out.write_uint32(std::bit_cast<uint32_t>(move.server_seconds));
        if (move.gait) {
            out.write_sip(kGait);
            out.write_bits(*move.gait, 4);
        }
        out.write_sip(0);
        return out;
    }

    // The content block for the mob's channel: [hasRepLayout=1][isActor=1]
    // [SIP payload bits][payload].
    static BunchWriter block(const NpcMovement& move) {
        const auto body = payload(move);
        BunchWriter out;
        out.write_bit(1);
        out.write_bit(1);
        out.write_sip(body.bit_pos());
        out.write_bit_range(body.data(), 0, body.bit_pos());
        return out;
    }

    // FRotator::CompressAxisToByte.
    static uint8_t yaw_byte(double degrees) {
        return static_cast<uint8_t>(std::llround(degrees * 256.0 / 360.0) & 0xFF);
    }

    // The fewest two's-complement bits that hold `value`, one for zero --
    // what the client's reader was written against.
    static int bits_for(int64_t value) {
        const auto folded = static_cast<uint64_t>(value ^ (value >> 63));
        return 65 - std::countl_zero(folded);
    }

private:
    static void write_vector(BunchWriter& out, int64_t x, int64_t y, int64_t z) {
        const int width = std::max({bits_for(x), bits_for(y), bits_for(z)});
        if (width > 62) throw std::invalid_argument("NPC movement vector out of range");
        out.write_bits(static_cast<uint64_t>(width) | 0x40u, 7);
        const uint64_t mask = (uint64_t(1) << width) - 1;
        for (const auto value : {x, y, z}) out.write_bits(static_cast<uint64_t>(value) & mask, width);
    }
};

} // namespace aoc::protocol::emit
