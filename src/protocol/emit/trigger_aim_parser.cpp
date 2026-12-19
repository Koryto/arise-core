#include "protocol/emit/trigger_aim_parser.h"
#include "protocol/wire/ue5_primitives.h"

#include <cmath>
#include <cstring>

namespace aoc::protocol::emit {

std::optional<TriggerAimParser::AimPoint> TriggerAimParser::parse(const uint8_t* data,
                                                                  size_t data_len,
                                                                  size_t payload_start,
                                                                  size_t payload_bits) {
    constexpr uint64_t kExactOne = 0x3FF0000000000000ULL;  // 1.0 as IEEE-754 double
    constexpr size_t kTripleBits = 192;                    // three 64-bit doubles
    if (!data || payload_bits < kTripleBits * 2) return std::nullopt;

    // Pass 1: exact IEEE-754 (1.0, 1.0, 1.0) scale fast path.
    for (size_t at = kTripleBits; at + kTripleBits <= payload_bits; ++at) {
        size_t read = payload_start + at;
        if (ue5::read_bits(data, data_len, read, 64) != kExactOne) continue;
        if (ue5::read_bits(data, data_len, read, 64) != kExactOne) continue;
        if (ue5::read_bits(data, data_len, read, 64) != kExactOne) continue;
        size_t translation = payload_start + at - kTripleBits;
        const double x = read_double(data, data_len, translation);
        const double y = read_double(data, data_len, translation);
        const double z = read_double(data, data_len, translation);
        if (!is_valid_world_point(x, y, z, /*check_bounds=*/false)) continue;
        return AimPoint{x, y, z};
    }

    // Pass 2: float-rounded near-unit scale fallback with bounded world coords.
    for (size_t at = kTripleBits; at + kTripleBits <= payload_bits; ++at) {
        size_t read = payload_start + at;
        const double sx = read_double(data, data_len, read);
        if (!is_near_one(sx)) continue;
        const double sy = read_double(data, data_len, read);
        if (!is_near_one(sy)) continue;
        const double sz = read_double(data, data_len, read);
        if (!is_near_one(sz)) continue;
        size_t translation = payload_start + at - kTripleBits;
        const double x = read_double(data, data_len, translation);
        const double y = read_double(data, data_len, translation);
        const double z = read_double(data, data_len, translation);
        if (!is_valid_world_point(x, y, z, /*check_bounds=*/true)) continue;
        return AimPoint{x, y, z};
    }

    return std::nullopt;
}

double TriggerAimParser::read_double(const uint8_t* data, size_t data_len, size_t& position) {
    const uint64_t raw = ue5::read_bits(data, data_len, position, 64);
    double value = 0.0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

bool TriggerAimParser::is_near_one(double value) {
    return std::isfinite(value) && std::abs(value - 1.0) < kScaleTolerance;
}

bool TriggerAimParser::is_valid_world_point(double x, double y, double z, bool check_bounds) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
    if (x == 0.0 && y == 0.0 && z == 0.0) return false;
    if (check_bounds) {
        if (std::abs(x) >= kMaxWorldCoordCm || std::abs(y) >= kMaxWorldCoordCm ||
            std::abs(z) >= kMaxWorldCoordCm)
            return false;
    }
    return true;
}

}  // namespace aoc::protocol::emit
