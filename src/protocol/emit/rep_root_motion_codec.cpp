// The bodies of rep_root_motion_codec.h; its file comment is the explanation.
#include "protocol/emit/rep_root_motion_codec.h"

#include "protocol/emit/actor_movement_codec.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace aoc::protocol::emit {

namespace {

// RepRootMotion's handles, ACharacter's (client type layout; the numbers
// are the client's registration records', design generator).
constexpr uint32_t kAnimationHandle = 40, kActiveHandle = 41, kPositionHandle = 44, kLocationHandle = 45,
                   kRotationHandle = 46, kLinearVelocityHandle = 51;

// FVector_NetQuantize100 and FVector_NetQuantize10: h45 is 7 + 3 x 27 = 88 bits for a location of ~646 km
// (rm03_s2c_rabid_pursuit_step.bits [233, 329)), h51 is 7 + 3 x 15 = 52 bits for 873.8 cm/s (the same file,
// [356, 416)).
constexpr double kLocationScale = 100.0, kVelocityScale = 10.0;

// Far beyond any coordinate or speed of the world, and what keeps `value * scale` inside an int64.
constexpr double kMaxMagnitude = 1e12;

void require_in_range(double value) {
    if (!std::isfinite(value) || std::abs(value) >= kMaxMagnitude)
        throw std::invalid_argument("RepRootMotion needs finite values inside the world");
}

}  // namespace

void write_net_quantized_vector(BunchWriter& out, double x, double y, double z, double scale) {
    const auto round = [](double v) { return static_cast<int64_t>(std::floor(v + 0.5)); };
    const int64_t values[3] = {round(x * scale), round(y * scale), round(z * scale)};
    int64_t largest = 0;
    for (const auto value : values) largest = (std::max)(largest, value < 0 ? -value : value);
    const int width = (std::min)(ActorMovementCodec::component_width(largest), 62);
    out.write_bits(static_cast<uint64_t>(width) | 0x40u, 7);
    const uint64_t mask = (uint64_t(1) << width) - 1;
    for (const auto value : values) out.write_bits(static_cast<uint64_t>(value) & mask, width);
}

uint16_t compress_short_angle(double degrees) {
    return static_cast<uint16_t>(
        std::llround(std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0) * 65536.0 / 360.0) & 0xffff);
}

void write_short_rotation(BunchWriter& out, double pitch, double yaw, double roll) {
    for (const double degrees : {pitch, yaw, roll}) {
        const auto value = compress_short_angle(degrees);
        out.write_bit(value != 0);
        if (value) out.write_bits(value, 16);
    }
}

void write_rep_root_motion(BunchWriter& properties, const RepRootMotion& block) {
    for (const double value : {block.x, block.y, block.z, block.yaw_deg, block.vx, block.vy, block.vz})
        require_in_range(value);
    if (!std::isfinite(block.position)) throw std::invalid_argument("RepRootMotion needs a finite Position");
    if (block.animation) {
        properties.write_sip(kAnimationHandle);
        write_intrepid_guid(properties, *block.animation);
        properties.write_sip(kActiveHandle);
        properties.write_bit(block.active);
    }
    properties.write_sip(kPositionHandle);
    properties.write_float(block.position);
    properties.write_sip(kLocationHandle);
    write_net_quantized_vector(properties, block.x, block.y, block.z, kLocationScale);
    properties.write_sip(kRotationHandle);
    write_short_rotation(properties, 0.0, block.yaw_deg, 0.0);
    properties.write_sip(kLinearVelocityHandle);
    write_net_quantized_vector(properties, block.vx, block.vy, block.vz, kVelocityScale);
}

}  // namespace aoc::protocol::emit
