// Byte-identity test: given the values a retail movement update carries, the
// codec must reproduce that update's bits exactly.
//
// This is the only thing standing between "the fields are in the right order"
// and "the bytes are right". Three earlier attempts at `FRepMovement` were
// refused by the client, each time after a live session and a lost
// connection; the layout is settled here instead, against captures, where a
// flag bit too few shifts everything after it and cannot survive the
// comparison. Checked by doing exactly that: writing three flag bits instead
// of four fails, and so does leaving off the trailing acceleration bit.
//
// Written on feature/replicated-movement (9123fca, where it lived in
// src/tools/) and brought across with the codec. What changed on the way is
// the reading, not the bits: the two mount captures are now written at a
// Character's own quantisation, hundredths of a centimetre, and the retail
// guard's run is held to it as well -- the one capture of a server moving a
// monster, and what a creature's walk here is built on.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/captured_actor_movement.h"
#include "protocol/wire/ue5_primitives.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <iostream>

using namespace aoc::protocol::emit;

namespace {

int bit_at(const uint8_t* data, size_t position) {
    return (data[position >> 3] >> (position & 7)) & 1;
}

/// Compares `count` bits and, when they differ, says where -- an offset is
/// far more useful here than "not equal", because a wrong field width shows
/// up as the first bit of the field after it. `offset` is where in
/// `captured` the comparison starts.
void same_bits(const char* what, const BunchWriter& produced, const uint8_t* captured,
               size_t count, size_t offset = 0) {
    assert(produced.bit_pos() >= count && "the codec wrote fewer bits than the capture holds");
    for (size_t index = 0; index < count; ++index) {
        if (bit_at(produced.data(), index) == bit_at(captured, offset + index)) continue;
        std::printf("%s: bit %zu of %zu differs (wrote %d, retail sent %d)\n", what, index,
                    count, bit_at(produced.data(), index), bit_at(captured, offset + index));
        assert(false && "the codec does not reproduce the captured movement");
    }
    std::cout << what << ": " << count << " bits identical to the capture\n";
}

bool identical(const BunchWriter& produced, const uint8_t* captured, size_t count, size_t offset) {
    if (produced.bit_pos() != count) return false;
    for (size_t index = 0; index < count; ++index)
        if (bit_at(produced.data(), index) != bit_at(captured, offset + index)) return false;
    return true;
}

/// A guard update's values in the units the world keeps.
ActorMovement guard_movement(const CapturedCreatureUpdate& update) {
    ActorMovement movement;
    movement.x = static_cast<double>(update.location[0]) / 100.0;
    movement.y = static_cast<double>(update.location[1]) / 100.0;
    movement.z = static_cast<double>(update.location[2]) / 100.0;
    movement.yaw = update.yaw * 360.0 / 256.0;
    movement.vx = update.velocity[0];
    movement.vy = update.velocity[1];
    movement.vz = update.velocity[2];
    return movement;
}

/// Where FRepMovement starts in a guard block: the two header bits, the
/// stream's packed length, the checksum bit and handle 7.
size_t movement_offset(const CapturedCreatureUpdate& update) {
    const auto* data = update.block.data();
    const auto size = update.block.size();
    size_t at = 2;
    const auto stream = ue5::read_sip(data, size, at);
    assert(at + stream == update.block_bits && "one block, and nothing after it");
    assert(bit_at(data, at) == 0);
    ++at;
    assert(ue5::read_sip(data, size, at) == ActorMovementCodec::kReplicatedMovement);
    return at;
}

}  // namespace

int main() {
    // The width of a component is the client's own rule: enough bits for the
    // magnitude and one for the sign. Both captures depend on it -- 29 bits
    // for a location 18 km out in hundredths, 8 for a velocity of 107 cm/s,
    // and 1 for a velocity of nothing at all.
    assert(ActorMovementCodec::component_width(0) == 1);
    assert(ActorMovementCodec::component_width(107) == 8);
    assert(ActorMovementCodec::component_width(127) == 8);
    assert(ActorMovementCodec::component_width(128) == 9);
    assert(ActorMovementCodec::component_width(179567662) == 29);

    constexpr auto character = MovementQuantization::character();
    static_assert(character.location == VectorQuantization::TwoDecimals);
    static_assert(character.velocity == VectorQuantization::WholeNumber);
    static_assert(character.rotation == RotatorQuantization::ByteComponents);

    {
        // An actor at rest. Its stream is the whole property stream, so the
        // terminating zero handle is compared too.
        ActorMovement movement;
        movement.x = -1795676.62;
        movement.y = 821563.34;
        movement.z = 11303.75;
        movement.yaw = 144.84375;
        const BunchWriter stream = ActorMovementCodec::property_stream(movement, character);
        assert(stream.bit_pos() == kCapturedRestingMovementBits);
        same_bits("An actor at rest", stream, kCapturedRestingMovement.data(),
                  kCapturedRestingMovementBits);
        // The same bits, read the way 9123fca first read them: whole
        // centimetres, 1 800 km out. Nothing in the bits can tell the two
        // apart -- only the class's own quantisation can -- which is why a
        // wrong level is drawn somewhere else rather than refused.
        ActorMovement as_whole = movement;
        as_whole.x = -179567662;
        as_whole.y = 82156334;
        as_whole.z = 1130375;
        assert(identical(ActorMovementCodec::property_stream(as_whole), kCapturedRestingMovement.data(),
                         kCapturedRestingMovementBits, 0));
    }

    {
        // A mount in motion. A second property follows the movement in that
        // stream, so the comparison stops where the movement does -- which
        // is also the assertion that the movement is exactly 141 bits long.
        ActorMovement movement;
        movement.x = -1770927.80;
        movement.y = 793734.45;
        movement.z = 11238.97;
        movement.yaw = 237.65625;
        movement.vx = -67;
        movement.vy = -107;
        const BunchWriter stream = ActorMovementCodec::property_stream(movement, character);
        assert(stream.bit_pos() == kCapturedMovingMovementBits + 8 &&
               "the checksum bit, handle 7, the struct and a terminator");
        same_bits("A mount in motion", stream, kCapturedMovingMovement.data(),
                  kCapturedMovingMovementBits);
    }

    {
        // The retail guard: at the start of its run, at full tilt, standing,
        // walking home and turning. Every FRepMovement in the capture's
        // guard updates that the build plan names is reproduced from its
        // values alone at the Character quantisation.
        for (const auto& update : kCapturedGuardUpdates) {
            const size_t offset = movement_offset(update);
            BunchWriter movement;
            ActorMovementCodec::write(movement, guard_movement(update), character);
            assert(movement.bit_pos() == update.movement_bits);
            char label[64];
            std::snprintf(label, sizeof label, "Retail guard, packet %d", update.packet);
            same_bits(label, movement, update.block.data(), update.movement_bits, offset);
        }
        // And what feature/replicated-movement's `movement_block` did with
        // them: one quantisation for both vectors. At hundredths that is a
        // velocity a hundred times too fast, and it does not reproduce the
        // run; the capture says velocity is whole centimetres a second.
        const auto& running = kCapturedGuardUpdates[1];
        assert(running.packet == 234);
        MovementQuantization single = character;
        single.velocity = VectorQuantization::TwoDecimals;
        BunchWriter parked;
        ActorMovementCodec::write(parked, guard_movement(running), single);
        assert(!identical(parked, running.block.data(), running.movement_bits, movement_offset(running)));
        std::cout << "The parked branch's single quantisation does not reproduce the run\n";
    }

    {
        // The optional parts are not in either capture, so what is asserted
        // is their cost in bits, which is what a reader's alignment depends
        // on: an angular velocity when bRepPhysics, and the acceleration
        // behind the trailing bit.
        ActorMovement resting;
        resting.x = -179567662;
        resting.y = 82156334;
        resting.z = 1130375;
        resting.yaw = 144.84375;
        const size_t plain = ActorMovementCodec::property_stream(resting).bit_pos();

        ActorMovement physics = resting;
        physics.physics = true;
        physics.angular_z = 90;
        // Seven bits of header and three components of eight.
        assert(ActorMovementCodec::property_stream(physics).bit_pos() == plain + 7 + 3 * 8);

        ActorMovement accelerating = resting;
        accelerating.has_acceleration = true;
        accelerating.ax = 980;
        assert(ActorMovementCodec::property_stream(accelerating).bit_pos()
               == plain + 7 + 3 * 11);

        MovementQuantization old_build;
        old_build.acceleration_bit = false;
        assert(ActorMovementCodec::property_stream(resting, old_build).bit_pos() == plain - 1);
        std::cout << "Optional fields cost what the client reads\n";
    }

    {
        // A content block is the stream with its two header bits and its
        // length in front, and nothing else: the length has to be the
        // stream's own, or the client reads the next block out of the
        // middle of this one.
        ActorMovement movement;
        movement.x = 100;
        movement.y = -200;
        movement.z = 300;
        movement.yaw = 45;
        const BunchWriter block = ActorMovementCodec::content_block(movement);
        const BunchWriter stream = ActorMovementCodec::property_stream(movement);
        assert(bit_at(block.data(), 0) == 1 && bit_at(block.data(), 1) == 1);
        // The length is a packed int; for these sizes it is one byte.
        const size_t length = (block.data()[0] >> 2) | (block.data()[1] << 6);
        assert((length & 1) == 0 && "one byte of SerializeIntPacked, no continuation");
        assert(((length >> 1) & 0x7F) == stream.bit_pos());
        assert(block.bit_pos() == 2 + 8 + stream.bit_pos());
        std::cout << "The content block carries the stream's own length\n";
    }

    std::cout << "ReplicatedMovement: two mount and six guard captures reproduced bit for bit\n";
    return 0;
}
