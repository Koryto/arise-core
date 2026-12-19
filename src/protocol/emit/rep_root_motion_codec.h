#pragma once
// ACharacter::RepRootMotion on the wire: the block a creature's movement update carries while a
// root-motion montage plays, and the two encoders it is built from.
//
// What the block is. Retail sends it on a creature's channel, beside ReplicatedMovement (handle 7),
// while the creature plays a montage whose travel is root motion: Rabid_RabidPursuit in the capture
// the fixtures below were cut from, an ability with no travel notify of its own
// (design generator). FRepRootMotionMontage is
// client type layout and ACharacter::RepRootMotion is
// client type layout The handles are the client's registration
// records' (design generator), the widths and values what the retail stream proves:
//
//   40 Animation          128-bit reference (u64 ObjectId, u32 ServerId, u32 Randomizer)
//   41 bIsActive          1 bit
//   44 Position           f32, the montage's seconds
//   45 Location           FVector_NetQuantize100: a 7-bit header 0x40|width, three two's-complement components
//   46 Rotation           FRotator::SerializeCompressedShort: per axis a flag bit, 16 bits when not zero
//   51 LinearVelocity     FVector_NetQuantize10, as 45
//
// (42, 43, 47, 48, 49 and 50 are the block's other members; this codec does not write them.) The
// retail frames are design generator, indexed in index.json:
// rm02_s2c_rabid_pursuit_start is a montage's first update (h40, h41, h45, h46, h47, h51),
// rm03_s2c_rabid_pursuit_step a step (h44, h45, h46, h51), and src/tests/test_rep_root_motion_wire.cpp
// holds every part to those bits.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

/// One update's RepRootMotion block, in the units the world speaks (centimetres, degrees, cm/s).
struct RepRootMotion {
    /// The montage's reference (h40). Set: the block opens with it and h41 follows -- the first update of
    /// a swing, per watcher. Unset: neither is written.
    std::optional<FIntrepidNetworkGUID> animation;
    /// bIsActive (h41), written only with `animation`.
    bool active = true;
    /// Position (h44): the montage's seconds. Always written, the first update's included (a start's is 0).
    float position = 0.0f;
    /// Location (h45), centimetres; Rotation (h46) is the yaw, degrees, pitch and roll zero;
    /// LinearVelocity (h51), cm/s.
    double x = 0.0, y = 0.0, z = 0.0;
    double yaw_deg = 0.0;
    double vx = 0.0, vy = 0.0, vz = 0.0;
};

/// Writes h40?, h41?, h44, h45, h46, h51 -- ascending, each a [SIP handle][value] -- into a property
/// stream (the caller's own [0 no checksum] ... [SIP 0] frame). Throws std::invalid_argument for a
/// value that is not finite or whose magnitude reaches 10^12 (cm, degrees, cm/s).
void write_rep_root_motion(BunchWriter& properties, const RepRootMotion& block);

/// UE5's quantized vector (FVector_NetQuantize10/100, WriteQuantizedVector): a 7-bit header -- the
/// component width, bit 6 set -- then three two's-complement components of `value * scale` rounded
/// half up, at that width: the narrowest that holds the largest magnitude, as
/// ActorMovementCodec::component_width has it and the retail frames prove: h45 is 7 + 3 x 27 = 88
/// bits and h51 7 + 3 x 14 = 49 (rm02), 7 + 3 x 15 = 52 (rm03), 7 + 3 x 1 = 10 at rest (rm06).
void write_net_quantized_vector(BunchWriter& out, double x, double y, double z, double scale);

/// FRotator::CompressAxisToShort: the angle in 65536ths of a turn, 0..65535.
uint16_t compress_short_angle(double degrees);

/// FRotator::SerializeCompressedShort: per axis (pitch, yaw, roll) a flag bit, then the 16 bits when
/// the axis is not zero. A yaw alone is 19 bits.
void write_short_rotation(BunchWriter& out, double pitch, double yaw, double roll);

}  // namespace aoc::protocol::emit
