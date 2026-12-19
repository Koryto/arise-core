// Edges the byte-identity test cannot reach: a quantisation level nothing in
// the captures uses (OneDecimal), the discriminant each level carries, the short
// rotator form, and the trailing acceleration bit.
#include "protocol/emit/actor_movement_codec.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>

using namespace aoc::protocol::emit;

namespace {

/// `count` bits of a written stream, LSB-first -- read the way the client
/// reads them, so an offset in these tests is an offset on the wire.
uint64_t bits_at(const BunchWriter& stream, std::size_t offset, int count) {
    return ue5::read_bits_at(stream.data(), stream.byte_size(), offset, count);
}

int bit_at(const BunchWriter& stream, std::size_t offset) {
    return static_cast<int>(bits_at(stream, offset, 1));
}

}  // namespace

int main() {
    // A level is carried on the wire only through what it scales by and how
    // wide the components are, so the discriminants are asserted on their own:
    // the vector levels are 0, 1 and 2 and the rotator's are 0 and 1, and no
    // two of the three vector levels may be the same value -- `scale_of` picks
    // its factor by comparing against the names, so a level renumbered onto
    // another level's value is silently answered with that level's factor.
    assert(static_cast<uint8_t>(VectorQuantization::WholeNumber) == 0);
    assert(static_cast<uint8_t>(VectorQuantization::OneDecimal) == 1);
    assert(static_cast<uint8_t>(VectorQuantization::TwoDecimals) == 2);
    assert(static_cast<uint8_t>(RotatorQuantization::ByteComponents) == 0);
    assert(static_cast<uint8_t>(RotatorQuantization::ShortComponents) == 1);
    assert(VectorQuantization::OneDecimal != VectorQuantization::TwoDecimals);
    assert(VectorQuantization::WholeNumber != VectorQuantization::OneDecimal);
    assert(RotatorQuantization::ByteComponents != RotatorQuantization::ShortComponents);

    {
        // A location at one decimal. The header is the width the client's own
        // writer picks, or'd with 0x40 for "scaled": 1.25 cm is 12.5 tenths,
        // which the module's `FMath::RoundToInt64` (floor(v + 0.5), per the
        // comment on the rounding lambda) makes 13, and 13 needs five bits of
        // magnitude and one of sign -- so 0x45. -0.5 cm is -5, which is 27 in
        // five bits of two's complement. At a hundredth the same movement
        // would be 125, -50, and a width of seven: a tenth of the world.
        ActorMovement movement;
        movement.x = 1.25;
        movement.y = -0.5;
        MovementQuantization quantization;
        quantization.location = VectorQuantization::OneDecimal;
        BunchWriter out;
        ActorMovementCodec::write(out, movement, quantization);
        assert(bits_at(out, 0, 4) == 0);            // four flag bits, none set
        assert(bits_at(out, 4, 7) == 0x45);         // 0x40 scaled, width five
        assert(bits_at(out, 11, 5) == 13);
        assert(bits_at(out, 16, 5) == 27);
        assert(bits_at(out, 21, 5) == 0);           // z
        // 4 flags + 7 + 3*5 + 3 rotation flags + 7 + 3*1 + the acceleration bit.
        assert(out.bit_pos() == 40);
    }

    {
        // The same level on the velocity: 3.5 cm/s is 35 tenths, and 35 needs
        // six bits of magnitude and a sign, so 0x47 in front of it.
        ActorMovement movement;
        movement.vx = 3.5;
        MovementQuantization quantization;
        quantization.velocity = VectorQuantization::OneDecimal;
        BunchWriter out;
        ActorMovementCodec::write(out, movement, quantization);
        assert(bits_at(out, 4, 7) == 0x41);         // a location of nothing
        assert(bit_at(out, 11) == 0 && bit_at(out, 12) == 0 && bit_at(out, 13) == 0);
        assert(bit_at(out, 14) == 0 && bit_at(out, 15) == 0 && bit_at(out, 16) == 0);
        assert(bits_at(out, 17, 7) == 0x47);
        assert(bits_at(out, 24, 7) == 35);
        assert(bits_at(out, 31, 7) == 0);           // vy
        assert(bits_at(out, 38, 7) == 0);           // vz
        assert(bit_at(out, 45) == 0);               // no acceleration
        assert(out.bit_pos() == 46);
    }

    {
        // 45 degrees is a flag bit and then the angle, per axis. The byte form
        // is 45 * 256 / 360 = 32 in eight bits; the short form is the same
        // shape at 45 * 65536 / 360 = 8192 in sixteen, eight bits longer.
        ActorMovement movement;
        movement.yaw = 45;
        BunchWriter bytes;
        ActorMovementCodec::write(bytes, movement);
        assert(bit_at(bytes, 14) == 0);            // pitch: nothing to write
        assert(bit_at(bytes, 15) == 1);            // yaw
        assert(bits_at(bytes, 16, 8) == 32);
        assert(bit_at(bytes, 24) == 0);            // roll
        assert(bytes.bit_pos() == 36);

        MovementQuantization shorts;
        shorts.rotation = RotatorQuantization::ShortComponents;
        BunchWriter wide;
        ActorMovementCodec::write(wide, movement, shorts);
        assert(bit_at(wide, 14) == 0);
        assert(bit_at(wide, 15) == 1);
        assert(bits_at(wide, 16, 16) == 8192);
        assert(bit_at(wide, 32) == 0);             // roll
        assert(wide.bit_pos() == 44);
        // Same degrees, same flag, eight bits more of angle.
        assert(wide.bit_pos() - bytes.bit_pos() == 8);
    }

    {
        // The trailing bit is `bRepAcceleration`, out of the flags since engine
        // net version 0x23, and the vector behind it is the velocity's own
        // quantisation: 1.5 cm/s^2 is 2 at whole centimetres, three bits, or
        // 0x43 in the header. With the bit clear the vector is not written at
        // all, whatever it holds.
        ActorMovement movement;
        movement.ax = 1.5;
        BunchWriter quiet;
        ActorMovementCodec::write(quiet, movement);
        assert(bit_at(quiet, 27) == 0);
        assert(quiet.bit_pos() == 28);

        movement.has_acceleration = true;
        BunchWriter carrying;
        ActorMovementCodec::write(carrying, movement);
        assert(bit_at(carrying, 27) == 1);
        assert(bits_at(carrying, 28, 7) == 0x43);
        assert(bits_at(carrying, 35, 3) == 2);
        assert(bits_at(carrying, 38, 3) == 0);      // ay
        assert(bits_at(carrying, 41, 3) == 0);      // az
        assert(carrying.bit_pos() == 44);
    }

    std::cout << "actor_movement_codec edges: level discriminants, the one-decimal scale, "
                 "the short rotator form and the acceleration bit\n";
    return 0;
}
