// Edge cases, boundaries, refusal paths, and bit decoding for crowd-control shadow replication.
#include "net/connection/crowd_control_shadow.h"
#include "protocol/emit/crowd_control_state_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace aoc::net;
using aoc::protocol::emit::CrowdControlStateCodec;

namespace {

float as_float(uint64_t bits) {
    const auto word = static_cast<uint32_t>(bits);
    float value = 0.0f;
    std::memcpy(&value, &word, sizeof(value));
    return value;
}

}  // namespace

int main() {
    // 1. Partially-populated shadow: status_flags set, snare_value nullopt.
    {
        const CrowdControlShadow shadow{16, std::nullopt};
        // Flags agree, snare_value absent in shadow -> must send SnareValue alone.
        assert((decide_crowd_control_send(shadow, true, 16, 0.5f) == CrowdControlSend::kSnareValueAlone));
        // Flags disagree -> must send Flags and SnareValue even though shadow snare_value is absent.
        assert((decide_crowd_control_send(shadow, true, 0, 0.5f) == CrowdControlSend::kFlagsAndSnareValue));
        // Non-snare-only change always sends full group.
        assert((decide_crowd_control_send(shadow, false, 16, 0.5f) == CrowdControlSend::kFull));
    }

    // 2. Partially-populated shadow: status_flags nullopt, snare_value set.
    {
        const CrowdControlShadow shadow{std::nullopt, 0.5f};
        // Snare value agrees, but flags absent in shadow -> must send Flags and SnareValue.
        assert((decide_crowd_control_send(shadow, true, 16, 0.5f) == CrowdControlSend::kFlagsAndSnareValue));
        // Snare value disagrees, flags absent -> must send Flags and SnareValue.
        assert((decide_crowd_control_send(shadow, true, 16, 0.25f) == CrowdControlSend::kFlagsAndSnareValue));
        // Non-snare-only change always sends full group.
        assert((decide_crowd_control_send(shadow, false, 0, 0.5f) == CrowdControlSend::kFull));
    }

    // 3. Shadow record write on partially-populated states across decisions.
    {
        // kFull on empty shadow sets status_flags but leaves snare_value nullopt.
        const auto full_empty = shadow_after_send(CrowdControlShadow{}, CrowdControlSend::kFull, 7, 0.5f);
        assert(full_empty.status_flags.has_value() && *full_empty.status_flags == 7);
        assert(!full_empty.snare_value.has_value());

        // kFull preserves existing snare_value without overwriting.
        const auto full_snare = shadow_after_send(CrowdControlShadow{std::nullopt, 0.5f}, CrowdControlSend::kFull, 7, 0.25f);
        assert(full_snare.status_flags.has_value() && *full_snare.status_flags == 7);
        assert(full_snare.snare_value.has_value() && *full_snare.snare_value == 0.5f);

        // kNothing on empty shadow preserves empty state.
        const auto nothing_empty = shadow_after_send(CrowdControlShadow{}, CrowdControlSend::kNothing, 16, 0.5f);
        assert(!nothing_empty.status_flags.has_value());
        assert(!nothing_empty.snare_value.has_value());

        // kNothing preserves status_flags only without adopting new snare_value.
        const auto nothing_flags = shadow_after_send(CrowdControlShadow{16, std::nullopt}, CrowdControlSend::kNothing, 0, 0.5f);
        assert(nothing_flags.status_flags.has_value() && *nothing_flags.status_flags == 16);
        assert(!nothing_flags.snare_value.has_value());

        // kNothing preserves snare_value only without adopting new status_flags.
        const auto nothing_snare = shadow_after_send(CrowdControlShadow{std::nullopt, 0.5f}, CrowdControlSend::kNothing, 16, 0.0f);
        assert(!nothing_snare.status_flags.has_value());
        assert(nothing_snare.snare_value.has_value() && *nothing_snare.snare_value == 0.5f);

        // kSnareValueAlone populates both status_flags and snare_value when flags were absent.
        const auto alone_flags = shadow_after_send(CrowdControlShadow{std::nullopt, 0.5f}, CrowdControlSend::kSnareValueAlone, 16, 0.75f);
        assert(alone_flags.status_flags.has_value() && *alone_flags.status_flags == 16);
        assert(alone_flags.snare_value.has_value() && *alone_flags.snare_value == 0.75f);

        // kSnareValueAlone populates snare_value when it was absent.
        const auto alone_snare = shadow_after_send(CrowdControlShadow{16, std::nullopt}, CrowdControlSend::kSnareValueAlone, 16, 0.25f);
        assert(alone_snare.status_flags.has_value() && *alone_snare.status_flags == 16);
        assert(alone_snare.snare_value.has_value() && *alone_snare.snare_value == 0.25f);
    }

    // 4. Strict boundary limits on status_flags (0, 1, 254, 255) and snare_value.
    {
        const CrowdControlShadow shadow_zero{0, 0.0f};
        assert((decide_crowd_control_send(shadow_zero, true, 0, 0.0f) == CrowdControlSend::kNothing));
        // Flag 1 is just inside the non-zero limit.
        assert((decide_crowd_control_send(shadow_zero, true, 1, 0.0f) == CrowdControlSend::kFlagsAndSnareValue));

        const CrowdControlShadow shadow_max{255, 1.0f};
        assert((decide_crowd_control_send(shadow_max, true, 255, 1.0f) == CrowdControlSend::kNothing));
        // Flag 254 is just inside the maximum limit.
        assert((decide_crowd_control_send(shadow_max, true, 254, 1.0f) == CrowdControlSend::kFlagsAndSnareValue));

        // Extreme transitions across the full uint8 range.
        assert((decide_crowd_control_send(shadow_zero, true, 255, 0.0f) == CrowdControlSend::kFlagsAndSnareValue));
        assert((decide_crowd_control_send(shadow_max, true, 0, 1.0f) == CrowdControlSend::kFlagsAndSnareValue));

        // Snare value extremes: 0.0f vs 1.0f.
        const CrowdControlShadow shadow_snare_zero{16, 0.0f};
        assert((decide_crowd_control_send(shadow_snare_zero, true, 16, 1.0f) == CrowdControlSend::kSnareValueAlone));
        const CrowdControlShadow shadow_snare_one{16, 1.0f};
        assert((decide_crowd_control_send(shadow_snare_one, true, 16, 0.0f) == CrowdControlSend::kSnareValueAlone));

        // Epsilon precision: slight float difference triggers SnareValueAlone.
        const CrowdControlShadow shadow_mid{16, 0.5f};
        assert((decide_crowd_control_send(shadow_mid, true, 16, 0.50001f) == CrowdControlSend::kSnareValueAlone));

        // Negative snare value representation.
        const CrowdControlShadow shadow_neg{16, -0.5f};
        assert((decide_crowd_control_send(shadow_neg, true, 16, -0.5f) == CrowdControlSend::kNothing));
        assert((decide_crowd_control_send(shadow_neg, true, 16, 0.5f) == CrowdControlSend::kSnareValueAlone));
    }

    // 5. protocol observations multi-step transitions: Frame 610 -> 615 -> 710 -> 4750.
    {
        // Initial state before frame 610: snare 0.25f standing.
        CrowdControlShadow shadow{16, 0.25f};

        // Frame 610: Status_Stunned lands over snare -> full group sent.
        auto decision = decide_crowd_control_send(shadow, false, 23, 0.25f);
        assert(decision == CrowdControlSend::kFull);
        shadow = shadow_after_send(shadow, decision, 23, 0.25f);
        assert(shadow.status_flags.has_value() && *shadow.status_flags == 23);
        assert(shadow.snare_value.has_value() && *shadow.snare_value == 0.25f);

        // Frame 615: Snare leaves under stun -> flags drop from 23 to 7, snare to 0.0f.
        decision = decide_crowd_control_send(shadow, true, 7, 0.0f);
        assert(decision == CrowdControlSend::kFlagsAndSnareValue);
        shadow = shadow_after_send(shadow, decision, 7, 0.0f);
        assert(shadow.status_flags.has_value() && *shadow.status_flags == 7);
        assert(shadow.snare_value.has_value() && *shadow.snare_value == 0.0f);

        // Frame 710: Snare lands over standing stun -> flags rise from 7 to 23, snare to 0.5f.
        decision = decide_crowd_control_send(shadow, true, 23, 0.5f);
        assert(decision == CrowdControlSend::kFlagsAndSnareValue);
        shadow = shadow_after_send(shadow, decision, 23, 0.5f);
        assert(shadow.status_flags.has_value() && *shadow.status_flags == 23);
        assert(shadow.snare_value.has_value() && *shadow.snare_value == 0.5f);

        // Frame 4750: Snare expires to clear -> flags drop from 23 to 0, snare to 0.0f.
        decision = decide_crowd_control_send(shadow, true, 0, 0.0f);
        assert(decision == CrowdControlSend::kFlagsAndSnareValue);
        shadow = shadow_after_send(shadow, decision, 0, 0.0f);
        assert(shadow.status_flags.has_value() && *shadow.status_flags == 0);
        assert(shadow.snare_value.has_value() && *shadow.snare_value == 0.0f);

        // Subsequent call with identical cleared state sends nothing.
        decision = decide_crowd_control_send(shadow, true, 0, 0.0f);
        assert(decision == CrowdControlSend::kNothing);
    }

    // 6. Field-by-field bit decoding of snare_properties (65 bits) at boundaries.
    {
        // Minimum boundary: status_flags = 0, snare_value = 0.0f.
        const auto prop_zero = CrowdControlStateCodec::snare_properties(0, 0.0f);
        assert(prop_zero.bit_pos() == 65);
        const auto* d0 = prop_zero.data();
        const auto len0 = (prop_zero.bit_pos() + 7) / 8;
        size_t at0 = 0;
        assert(ue5::read_bits(d0, len0, at0, 1) == 0); // checksums disabled
        assert(ue5::read_sip(d0, len0, at0) == CrowdControlStateCodec::kStatusFlags);
        assert(ue5::read_bits(d0, len0, at0, 8) == 0);
        assert(ue5::read_sip(d0, len0, at0) == CrowdControlStateCodec::kSnareValue);
        assert(as_float(ue5::read_bits(d0, len0, at0, 32)) == 0.0f);
        assert(ue5::read_sip(d0, len0, at0) == 0); // property terminator
        assert(at0 == prop_zero.bit_pos());

        // Maximum boundary: status_flags = 255, snare_value = 1.0f.
        const auto prop_max = CrowdControlStateCodec::snare_properties(255, 1.0f);
        assert(prop_max.bit_pos() == 65);
        const auto* d_max = prop_max.data();
        const auto len_max = (prop_max.bit_pos() + 7) / 8;
        size_t at_max = 0;
        assert(ue5::read_bits(d_max, len_max, at_max, 1) == 0);
        assert(ue5::read_sip(d_max, len_max, at_max) == CrowdControlStateCodec::kStatusFlags);
        assert(ue5::read_bits(d_max, len_max, at_max, 8) == 255);
        assert(ue5::read_sip(d_max, len_max, at_max) == CrowdControlStateCodec::kSnareValue);
        assert(as_float(ue5::read_bits(d_max, len_max, at_max, 32)) == 1.0f);
        assert(ue5::read_sip(d_max, len_max, at_max) == 0);
        assert(at_max == prop_max.bit_pos());
    }

    // 7. Field-by-field bit decoding of snare_value_properties (49 bits) at boundaries.
    {
        // Zero boundary: snare_value = 0.0f.
        const auto val_zero = CrowdControlStateCodec::snare_value_properties(0.0f);
        assert(val_zero.bit_pos() == 49);
        const auto* dv0 = val_zero.data();
        const auto lenv0 = (val_zero.bit_pos() + 7) / 8;
        size_t atv0 = 0;
        assert(ue5::read_bits(dv0, lenv0, atv0, 1) == 0);
        assert(ue5::read_sip(dv0, lenv0, atv0) == CrowdControlStateCodec::kSnareValue);
        assert(as_float(ue5::read_bits(dv0, lenv0, atv0, 32)) == 0.0f);
        assert(ue5::read_sip(dv0, lenv0, atv0) == 0);
        assert(atv0 == val_zero.bit_pos());

        // One boundary: snare_value = 1.0f.
        const auto val_one = CrowdControlStateCodec::snare_value_properties(1.0f);
        assert(val_one.bit_pos() == 49);
        const auto* dv1 = val_one.data();
        const auto lenv1 = (val_one.bit_pos() + 7) / 8;
        size_t atv1 = 0;
        assert(ue5::read_bits(dv1, lenv1, atv1, 1) == 0);
        assert(ue5::read_sip(dv1, lenv1, atv1) == CrowdControlStateCodec::kSnareValue);
        assert(as_float(ue5::read_bits(dv1, lenv1, atv1, 32)) == 1.0f);
        assert(ue5::read_sip(dv1, lenv1, atv1) == 0);
        assert(atv1 == val_one.bit_pos());
    }

    // 8. Refusal path and subobject block decoding for component_at_snare.
    {
        // Refusal path: component_guid == 0 throws std::invalid_argument.
        bool threw_snare = false;
        try {
            CrowdControlStateCodec::component_at_snare(0, 42, 100, 16, 0.5f);
        } catch (const std::invalid_argument&) {
            threw_snare = true;
        }
        assert(threw_snare);

        // Just inside limit: component_guid == 1 succeeds and produces 204-bit block.
        const auto block_snare = CrowdControlStateCodec::component_at_snare(1, 42, 100, 16, 0.5f);
        assert(block_snare.bit_pos() == 204);
        const auto* d_bs = block_snare.data();
        const auto len_bs = (block_snare.bit_pos() + 7) / 8;
        size_t at_bs = 0;
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 1) == 1); // rep layout
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 1) == 0); // subobject
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 32) == 1); // obj_lo
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 32) == 0); // obj_hi
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 32) == 42); // server_id
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 32) == 100); // randomizer
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 1) == 1); // stably named
        const auto payload_len_snare = ue5::read_sip(d_bs, len_bs, at_bs);
        assert(payload_len_snare == 65);
        const auto start_snare_payload = at_bs;
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 1) == 0);
        assert(ue5::read_sip(d_bs, len_bs, at_bs) == CrowdControlStateCodec::kStatusFlags);
        assert(ue5::read_bits(d_bs, len_bs, at_bs, 8) == 16);
        assert(ue5::read_sip(d_bs, len_bs, at_bs) == CrowdControlStateCodec::kSnareValue);
        assert(as_float(ue5::read_bits(d_bs, len_bs, at_bs, 32)) == 0.5f);
        assert(ue5::read_sip(d_bs, len_bs, at_bs) == 0);
        assert(at_bs - start_snare_payload == payload_len_snare);
        assert(at_bs == block_snare.bit_pos());
    }

    // 9. Refusal path and subobject block decoding for component_at_snare_value.
    {
        // Refusal path: component_guid == 0 throws std::invalid_argument.
        bool threw_val = false;
        try {
            CrowdControlStateCodec::component_at_snare_value(0, 42, 100, 0.5f);
        } catch (const std::invalid_argument&) {
            threw_val = true;
        }
        assert(threw_val);

        // Just inside limit: component_guid == 1 succeeds and produces 188-bit block.
        const auto block_val = CrowdControlStateCodec::component_at_snare_value(1, 42, 100, 0.5f);
        assert(block_val.bit_pos() == 188);
        const auto* d_bv = block_val.data();
        const auto len_bv = (block_val.bit_pos() + 7) / 8;
        size_t at_bv = 0;
        assert(ue5::read_bits(d_bv, len_bv, at_bv, 1) == 1);
        assert(ue5::read_bits(d_bv, len_bv, at_bv, 1) == 0);
        assert(ue5::read_bits(d_bv, len_bv, at_bv, 32) == 1);
        assert(ue5::read_bits(d_bv, len_bv, at_bv, 32) == 0);
        assert(ue5::read_bits(d_bv, len_bv, at_bv, 32) == 42);
        assert(ue5::read_bits(d_bv, len_bv, at_bv, 32) == 100);
        assert(ue5::read_bits(d_bv, len_bv, at_bv, 1) == 1);
        const auto payload_len_val = ue5::read_sip(d_bv, len_bv, at_bv);
        assert(payload_len_val == 49);
        const auto start_val_payload = at_bv;
        assert(ue5::read_bits(d_bv, len_bv, at_bv, 1) == 0);
        assert(ue5::read_sip(d_bv, len_bv, at_bv) == CrowdControlStateCodec::kSnareValue);
        assert(as_float(ue5::read_bits(d_bv, len_bv, at_bv, 32)) == 0.5f);
        assert(ue5::read_sip(d_bv, len_bv, at_bv) == 0);
        assert(at_bv - start_val_payload == payload_len_val);
        assert(at_bv == block_val.bit_pos());
    }

    // 10. Mathematical invariants: idempotence and convergence to kNothing.
    {
        // Idempotence: applying shadow_after_send twice yields the exact same shadow.
        for (const auto decision : {CrowdControlSend::kFull, CrowdControlSend::kFlagsAndSnareValue,
                                   CrowdControlSend::kSnareValueAlone, CrowdControlSend::kNothing}) {
            const CrowdControlShadow initial{16, 0.5f};
            const auto step1 = shadow_after_send(initial, decision, 23, 0.75f);
            const auto step2 = shadow_after_send(step1, decision, 23, 0.75f);
            assert((step1.status_flags == step2.status_flags));
            assert((step1.snare_value == step2.snare_value));
        }

        // Convergence: applying any snare-only update converges the immediate subsequent decision to kNothing.
        for (const auto& initial : {CrowdControlShadow{}, CrowdControlShadow{16, std::nullopt},
                                   CrowdControlShadow{std::nullopt, 0.5f}, CrowdControlShadow{7, 0.0f}}) {
            const uint8_t flags = 23;
            const float snare = 0.8f;
            const auto decision = decide_crowd_control_send(initial, true, flags, snare);
            const auto updated = shadow_after_send(initial, decision, flags, snare);
            const auto next_decision = decide_crowd_control_send(updated, true, flags, snare);
            assert((next_decision == CrowdControlSend::kNothing));
        }
    }

    std::cout << "test_crowd_control_shadow_edges: ok\n";
    return 0;
}
