#pragma once
// Extracts the ground aim translation from a `ServerTriggerAbility` payload's
// `TargetTransforms` array.
//
// Most ground-clicked triggers carry an exact unit scale `(1.0, 1.0, 1.0)`
// (`0x3FF0000000000000`), which Pass 1 matches directly. When a client
// transform passes through single-precision `float` before serialization (as
// observed on `Deploy_Vehicle` triggers in `docs/boats.md`), the scale doubles
// sit within ~1e-3 of 1.0 rather than bit-exact `1.0`. Pass 2 recovers those
// near-unit transforms with strict finite world-coordinate bounds so ground-
// clicked projectile skills like `Tank_AbsorptionField` never lose their aim
// point and never overwrite `UAbilityInst.TargetTransforms` with an empty
// array on confirmation.

#include <cstddef>
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

/// Stateless parser locating the world-space translation inside a
/// `ServerTriggerAbility` `TargetTransforms` entry.
class TriggerAimParser {
public:
    struct AimPoint {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
    };

    /// Maximum absolute coordinate (cm) accepted by the float-tolerance pass.
    static constexpr double kMaxWorldCoordCm = 1e7;
    /// Maximum deviation from 1.0 accepted per scale axis in the tolerance pass.
    static constexpr double kScaleTolerance = 1e-3;

    /// Scans `[payload_start, payload_start + payload_bits)` for a valid
    /// `FTransform` translation preceding a unit (or near-unit) scale triple.
    static std::optional<AimPoint> parse(const uint8_t* data,
                                         size_t data_len,
                                         size_t payload_start,
                                         size_t payload_bits);

private:
    static double read_double(const uint8_t* data, size_t data_len, size_t& position);
    static bool is_near_one(double value);
    static bool is_valid_world_point(double x, double y, double z, bool check_bounds);
};

}  // namespace aoc::protocol::emit
