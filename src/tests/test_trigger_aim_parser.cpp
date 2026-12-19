// Unit tests for aoc::protocol::emit::TriggerAimParser and its integration
// with AbilityTriggerCodec for exact and float-rounded TargetTransforms scales.
#undef NDEBUG
#include "protocol/emit/ability_trigger_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/trigger_aim_parser.h"

#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>

namespace {

using aoc::protocol::emit::AbilityTriggerCodec;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::TriggerAimParser;

constexpr uint64_t kTankAbsorptionField = 0x5429e466163b0000ULL;

void write_double(BunchWriter& bw, double value) {
    uint64_t raw = 0;
    std::memcpy(&raw, &value, sizeof(raw));
    bw.write_uint64(raw);
}

BunchWriter build_ground_trigger(uint64_t ability_id,
                                 double tx, double ty, double tz,
                                 double sx, double sy, double sz) {
    BunchWriter bw;
    bw.write_bits(0, 20);
    bw.write_bit(1);
    bw.write_uint64(ability_id);
    bw.write_bit(1);
    bw.write_int32(92);   // ClientInstanceId
    bw.write_bit(0);      // AnimationIndex = 0
    bw.write_bit(0);      // InputVector omitted
    bw.write_bit(0);      // bPvPForceFlag = false
    bw.write_bit(0);      // Targets omitted
    bw.write_bit(1);      // TargetTransforms written
    bw.write_uint16(1);   // count = 1
    write_double(bw, 0.0); write_double(bw, 0.0); write_double(bw, 0.0);  // rot
    write_double(bw, tx);  write_double(bw, ty);  write_double(bw, tz);   // trans
    write_double(bw, sx);  write_double(bw, sy);  write_double(bw, sz);   // scale
    bw.write_bit(0);      // ItemData omitted
    return bw;
}

}  // namespace

int main() {
    const auto knows_absorption = [](uint64_t id) { return id == kTankAbsorptionField; };

    // 1. Exact unit scale (1.0, 1.0, 1.0) decodes cleanly.
    {
        const auto bw = build_ground_trigger(kTankAbsorptionField,
                                             -1079407.4, 465792.1, 13700.6,
                                             1.0, 1.0, 1.0);
        const auto dec = AbilityTriggerCodec::decode(
            bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos(), knows_absorption);
        assert(dec && dec->has_location);
        assert(std::abs(dec->x - -1079407.4) < 1e-3);
        assert(std::abs(dec->y - 465792.1) < 1e-3);
        assert(std::abs(dec->z - 13700.6) < 1e-3);
    }

    // 2. Float-rounded near-unit scale (0.99999976, 0.99999994, 1.00000036)
    //    now recovers the clicked aim point instead of leaving has_location=false.
    {
        const auto bw = build_ground_trigger(kTankAbsorptionField,
                                             -1275354.25, -426868.5, 7276.0,
                                             0.99999976, 0.99999994, 1.00000036);
        const auto dec = AbilityTriggerCodec::decode(
            bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos(), knows_absorption);
        assert(dec && dec->has_location);
        assert(std::abs(dec->x - -1275354.25) < 1e-3);
        assert(std::abs(dec->y - -426868.5) < 1e-3);
        assert(std::abs(dec->z - 7276.0) < 1e-3);
    }

    // 3. Out-of-tolerance scale is rejected (no false positive).
    {
        const auto bw = build_ground_trigger(kTankAbsorptionField,
                                             1000.0, 2000.0, 300.0,
                                             1.05, 1.0, 1.0);
        const auto dec = AbilityTriggerCodec::decode(
            bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos(), knows_absorption);
        assert(dec && !dec->has_location);
    }

    // 4. Out-of-bounds world coordinates in tolerance pass are rejected.
    {
        const auto bw = build_ground_trigger(kTankAbsorptionField,
                                             2e7, 2000.0, 300.0,
                                             0.9999998, 1.0, 1.0);
        const auto point = TriggerAimParser::parse(bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos());
        assert(!point.has_value());
    }

    // 5. All-zero translation is rejected.
    {
        const auto bw = build_ground_trigger(kTankAbsorptionField,
                                             0.0, 0.0, 0.0,
                                             0.9999999, 1.0, 1.0);
        const auto point = TriggerAimParser::parse(bw.data(), (bw.bit_pos() + 7) / 8, 0, bw.bit_pos());
        assert(!point.has_value());
    }

    std::cout << "test_trigger_aim_parser: all cases passed\n";
    return 0;
}
