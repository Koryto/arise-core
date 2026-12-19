#pragma once
// ============================================================================
//  actor_movement_codec.h — `AActor::ReplicatedMovement`, handle 7.
//
//  What moves an actor the server owns. Written on feature/replicated-movement
//  (9123fca) and brought across unchanged but for the Character preset below.
//  Until then nothing in this server had sent it: a spawned actor stood where
//  it was opened and stayed there, which is why no NPC has ever walked a
//  patrol route or chased the player who hit it, and why another player
//  stands still on the other client (docs/replicated-movement.md,
//  docs/open-defects.md). A creature's open writes it through
//  `NpcEmitter::rep_movement`, and a creature's walk is a stream of
//  `NpcEmitter::movement_update`s, both on top of this.
//
//  `ReplicatedMovement` is an `FRepMovement`, a struct with a native
//  `NetSerialize`, so it is one handle and not expanded into leaves the way
//  `AttachmentReplication` is (9..14). Counting AActor's own properties
//  confirms the number: six properties fill handles 1..6, this is 7,
//  `RemoteRole` is 8, the attachment expands into 9..14, and `Instigator`
//  lands on 18 where the capture puts it.
//
//  Three earlier attempts were refused by the client with
//  `ReceiveProperties_r: Failed to receive property ... ReadHandle=7` and a
//  closed connection. The layout below is not guessed: it is read out of the
//  client's own `FRepMovement::NetSerialize` (protocol-ref in CL439850) and
//  then measured against 10 977 movement updates in seven protocol observations,
//  every one of which lands on the last bit of its property stream.
//
//      flags                4 bits   -- two before engine net version 0x19
//        bit 0  bSimulatedPhysicSleep
//        bit 1  bRepPhysics          -- an angular velocity follows
//        bit 2  a uint32 follows at the end (the client keeps it at +0x7c)
//        bit 3  a second uint32 follows                          (at +0x80)
//      location             quantized vector
//      rotation             a flag and, when set, the angle -- per axis
//      linear velocity      quantized vector
//      [angular velocity]   when bRepPhysics
//      [uint32] [uint32]    when bits 2 and 3 are set
//      bRepAcceleration     1 bit, from engine net version 0x23 on
//      [acceleration]       quantized vector, when that bit is set
//
//  The two bits that cost three live attempts are the fourth flag bit and the
//  trailing acceleration bit. Two flag bits is stock UE; three is what the
//  SDK's `bSimulatedPhysicSleep`/`bRepPhysics`/`bRepAcceleration` suggests;
//  four is what this build reads, because it took `bRepAcceleration` out of
//  the flags, gave it a bit of its own at the end, and put two extra uint32
//  fields in its place.
//
//  The quantisation is NOT a choice. `FRepMovement` carries the levels as
//  class defaults and the client deserialises by them. Read out of the
//  running client's class default objects rather than assumed --
//  `Tomahawk_Projectile_C`, `BP_Tank_Wall_C`, `AoCAbilityLingeringEffect` and
//  `Actor` itself all agree: location and velocity `RoundWholeNumber`,
//  rotation `ByteComponents`.
//
//  A Character does not. Its location is `RoundTwoDecimals`, hundredths of a
//  centimetre, and its velocity stays whole centimetres a second -- which is
//  why this came across from feature/replicated-movement with a
//  `character()` preset beside the defaults. Three independent readings say
//  so: the retail Sickly Goblin's open carries its location at header 92
//  (28 bits) and dividing by 100 gives the spawn position
//  (npc_templates/goblin_languid_goblin.h); a retail guard running at the
//  capture's own arithmetic -- 112.5 cm per 62.5 ms is 1800 cm/s, and
//  |(-1331, -1212)| is 1800 -- sends that velocity as whole numbers
//  (captured_actor_movement.h); and the mount captures there, which were
//  read at whole numbers when this codec was written and sit 1 800 km out
//  that way, are 18 km out -- in the world -- at hundredths. The wrong level
//  is not a refused stream: the width is written in front of every vector,
//  so the bits parse and the client divides by its own factor instead. On
//  feature/replicated-movement that is how a monster walked at tenths "left
//  the world" with no error at all -- drawn at a tenth of its coordinates
//  (docs/replicated-movement.md).
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "protocol/emit/bunch_writer.h"

namespace aoc::protocol::emit {

/// `EVectorQuantization`: how much of a vector survives the wire. The value
/// is the factor a component is multiplied by before it is rounded.
enum class VectorQuantization : uint8_t { WholeNumber = 0, OneDecimal = 1, TwoDecimals = 2 };

/// `ERotatorQuantization`: a byte per axis, or a short.
enum class RotatorQuantization : uint8_t { ByteComponents = 0, ShortComponents = 1 };

/// One `FRepMovement`, in the units the world keeps: centimetres,
/// centimetres per second, degrees.
struct ActorMovement {
    double x = 0, y = 0, z = 0;
    double pitch = 0, yaw = 0, roll = 0;
    double vx = 0, vy = 0, vz = 0;

    /// `bSimulatedPhysicSleep`: the body has come to rest and the client may
    /// stop simulating it.
    bool sleeping = false;
    /// `bRepPhysics`: this is a physics body, and an angular velocity comes
    /// with the linear one.
    bool physics = false;
    double angular_x = 0, angular_y = 0, angular_z = 0;

    /// The acceleration the client may extrapolate with. Sent only when
    /// `has_acceleration`, which in this build is a bit of its own at the
    /// end of the struct rather than one of the flags.
    bool has_acceleration = false;
    double ax = 0, ay = 0, az = 0;
};

/// How the actor's own class asks for its movement to be quantised. The
/// defaults are what every class this server spawns declares; a class that
/// declares otherwise passes its own.
struct MovementQuantization {
    VectorQuantization location = VectorQuantization::WholeNumber;
    VectorQuantization velocity = VectorQuantization::WholeNumber;
    RotatorQuantization rotation = RotatorQuantization::ByteComponents;
    /// From engine net version 0x23 on the client reads a trailing
    /// `bRepAcceleration` bit. Every build this server talks to does; the
    /// switch exists so a capture from an older one can still be written.
    bool acceleration_bit = true;

    /// What an `ACharacter` declares -- every creature, mount and player:
    /// location in hundredths of a centimetre, velocity in whole centimetres
    /// a second, a byte an axis. Pinned against retail in both directions by
    /// test_actor_movement_codec.
    static constexpr MovementQuantization character() {
        MovementQuantization quantization;
        quantization.location = VectorQuantization::TwoDecimals;
        return quantization;
    }
};

class ActorMovementCodec {
public:
    static constexpr uint32_t kReplicatedMovement = 7;
    /// Four since engine net version 0x19, two before it.
    static constexpr int kFlagBits = 4;

    /// The property stream for one movement update: no checksum, handle 7,
    /// the struct, and the terminating zero handle. This is what a content
    /// block carries, and what a capture of retail's own update holds.
    static BunchWriter property_stream(const ActorMovement& movement,
                                       const MovementQuantization& quantization = {}) {
        BunchWriter out;
        out.write_bit(0);                        // no checksum
        out.write_sip(kReplicatedMovement);
        write(out, movement, quantization);
        out.write_sip(0);                        // end of the changed handles
        return out;
    }

    /// That stream wrapped in its content block, ready to be spliced into a
    /// bunch on the actor's own channel.
    static BunchWriter content_block(const ActorMovement& movement,
                                     const MovementQuantization& quantization = {}) {
        const BunchWriter properties = property_stream(movement, quantization);
        BunchWriter out;
        out.write_bit(1);                        // a rep layout stream
        out.write_bit(1);                        // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    /// The struct itself, without the handle around it -- for a caller that
    /// writes `ReplicatedMovement` beside other handles in one stream.
    static void write(BunchWriter& out, const ActorMovement& movement,
                      const MovementQuantization& quantization = {}) {
        // Neither extra uint32 is written: the client keeps them at +0x7c
        // and +0x80 and nothing here knows what they mean. A field whose
        // meaning is unknown is better left off the wire than guessed at,
        // and its flag bit stays clear so the client does not look for it.
        out.write_bits((movement.sleeping ? 1u : 0u) | (movement.physics ? 2u : 0u), kFlagBits);
        write_quantized_vector(out, movement.x, movement.y, movement.z, quantization.location);
        write_rotation(out, movement.pitch, movement.yaw, movement.roll, quantization.rotation);
        write_quantized_vector(out, movement.vx, movement.vy, movement.vz, quantization.velocity);
        if (movement.physics)
            write_quantized_vector(out, movement.angular_x, movement.angular_y,
                                   movement.angular_z, quantization.velocity);
        if (!quantization.acceleration_bit) return;
        out.write_bit(movement.has_acceleration ? 1 : 0);
        if (movement.has_acceleration)
            write_quantized_vector(out, movement.ax, movement.ay, movement.az,
                                   quantization.velocity);
    }

    /// The width the client's own writer picks for a component: enough bits
    /// for the largest magnitude, and one more for the sign. Public because
    /// the byte-identity test asserts on it.
    static int component_width(int64_t max_magnitude) {
        int width = 1;
        while (max_magnitude >= (int64_t(1) << (width - 1))) ++width;
        return width;
    }

private:
    static constexpr double scale_of(VectorQuantization level) {
        return level == VectorQuantization::TwoDecimals  ? 100.0
             : level == VectorQuantization::OneDecimal   ? 10.0
                                                         : 1.0;
    }

    /// UE5's large-world packed vector: seven bits of header whose low six
    /// are the component width and whose 0x40 says the components were
    /// scaled, then three components of that width, two's complement.
    ///
    /// A width of zero is an escape the client also reads -- three raw
    /// doubles -- and is not written here: a component that needs more than
    /// sixty-two bits is not a position in this world, it is a bug upstream,
    /// and clamping says so louder than silently switching encodings.
    static void write_quantized_vector(BunchWriter& out, double x, double y, double z,
                                       VectorQuantization level) {
        const double scale = scale_of(level);
        // Rounded the engine's way, FMath::RoundToInt64 = floor(v + 0.5), not
        // away from zero as llround does: the retail Kal Torhum Emberspring
        // stands at x = -1269199.5 cm and is sent as -1269199 (capture 238
        // f571; feat/embersprings). The two differ only on a negative half.
        const auto round = [](double v) { return static_cast<int64_t>(std::floor(v + 0.5)); };
        const int64_t values[3] = {round(x * scale), round(y * scale), round(z * scale)};
        int64_t largest = 0;
        for (const auto value : values)
            largest = (std::max)(largest, value < 0 ? -value : value);  // parenthesized: windows.h max/min macros
        const int width = (std::min)(component_width(largest), 62);
        // 0x40 marks the components as scaled, which is how the client knows
        // to divide by the class's own factor again. It is set even at scale
        // one, because that is what retail sends and what every other codec
        // here already writes.
        out.write_bits(static_cast<uint64_t>(width) | 0x40u, 7);
        const uint64_t mask = (uint64_t(1) << width) - 1;
        for (const auto value : values) out.write_bits(static_cast<uint64_t>(value) & mask, width);
    }

    /// `FRotator::SerializeCompressed`: a flag bit and then the angle, per
    /// axis, interleaved -- not three flags and then three angles. The short
    /// form is the same shape with sixteen bits, and is a different function
    /// in the client from the one the attachment's rotation offset uses.
    static void write_rotation(BunchWriter& out, double pitch, double yaw, double roll,
                               RotatorQuantization level) {
        const int width = level == RotatorQuantization::ShortComponents ? 16 : 8;
        const uint64_t steps = uint64_t(1) << width;
        for (const double degrees : {pitch, yaw, roll}) {
            const double wrapped = std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0);
            const auto compressed =
                static_cast<uint64_t>(std::llround(wrapped * static_cast<double>(steps) / 360.0))
                & (steps - 1);
            out.write_bit(compressed != 0);
            if (compressed) out.write_bits(compressed, width);
        }
    }
};

}  // namespace aoc::protocol::emit
