// The edges of the damage-number codec: the enum's own numbering, the default
// bDamage bit, the Empty framing, a non-Measured vector shape, and the
// quantizer's width loop at its boundaries.
#include "protocol/emit/floating_text_codec.h"
#include "protocol/emit/rpc_parameters.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>

using namespace aoc::protocol::emit;

namespace {

// One number over one target, with every field off its default so the wire
// walk below can tell the fields apart.
FloatingText sample() {
    FloatingText number;
    number.component = {0x1000104ULL, 60, 0x194ea79fu};
    number.source_record = 0x5429e5cb9fb50003ULL;
    number.source_instance = 7;
    number.type = FloatingTextType::Effect;
    number.text = "12";
    number.damage = false;
    number.critical = true;
    number.weapon_combo = false;
    number.x_cm = 100.5;
    number.y_cm = -200.25;
    number.z_cm = 0.0;
    return number;
}

// The first four parameters of any shape but Empty and ShortObjectRef, so a
// walk can reach the leaves it cares about.
void skip_reference_and_source(RpcParameterReader& in) {
    assert(in.present());                    // TargetFloatingText
    in.leaf(64);
    in.leaf(32);
    in.leaf(32);
    assert(in.present());                    // DamageSource
    in.leaf(32);
    in.leaf(32);
    in.leaf(32);
    in.leaf(32);
    assert(in.present());                    // TextType
}

// Consumes the OutString parameter and returns the FString length the
// writer put there, which counts the NUL terminator as well as the chars.
int32_t skip_string(RpcParameterReader& in) {
    assert(in.present());                    // OutString
    return static_cast<int32_t>(in.leaf(32));
}

}  // namespace

int main() {
    // EFloatingTextType's own numbering, read off the declaration in
    // floating_text_codec.h: the values are what `write_bits(text.type, 4)`
    // puts on the wire, so a renumbering is a renumbering of the protocol.
    assert(static_cast<uint8_t>(FloatingTextType::PlainText) == 0);
    assert(static_cast<uint8_t>(FloatingTextType::Health) == 1);
    assert(static_cast<uint8_t>(FloatingTextType::Mana) == 2);
    assert(static_cast<uint8_t>(FloatingTextType::Focus) == 3);
    assert(static_cast<uint8_t>(FloatingTextType::Combo) == 4);
    assert(static_cast<uint8_t>(FloatingTextType::Stamina) == 5);
    assert(static_cast<uint8_t>(FloatingTextType::Armor) == 6);
    assert(static_cast<uint8_t>(FloatingTextType::Experience) == 7);
    assert(static_cast<uint8_t>(FloatingTextType::Effect) == 8);
    // And the two of them that the four-bit field carries, on the wire, where
    // the number is the enumerator's own value and nothing else.
    {
        FloatingText mana = sample();
        mana.type = FloatingTextType::Mana;
        const auto mout = FloatingTextCodec::display(mana);
        RpcParameterReader mana_in(mout.data(), mout.bit_pos(), 0);
        skip_reference_and_source(mana_in);
        assert(mana_in.leaf(FloatingTextCodec::kTextTypeBits) == 2);

        FloatingText armor = sample();
        armor.type = FloatingTextType::Armor;
        const auto aout = FloatingTextCodec::display(armor);
        RpcParameterReader ain(aout.data(), aout.bit_pos(), 0);
        skip_reference_and_source(ain);
        assert(ain.leaf(FloatingTextCodec::kTextTypeBits) == 6);
    }

    // `bool damage = true` -- a hit rather than a heal -- is the default the
    // widget keys on, so an unbuilt FloatingText is a hit and says so.
    FloatingText unbuilt;
    unbuilt.component = {0x2000204ULL, 3, 0u};
    assert(unbuilt.damage == true);
    assert(unbuilt.critical == false);
    assert(unbuilt.weapon_combo == false);
    const auto dut = FloatingTextCodec::display(unbuilt);
    // [1][128 ref][1][128 source][1][4 enum][1][32 empty FString][3 bools]
    // [1 + 192 vector][1] = 493
    assert(dut.bit_pos() == 493);
    {
        RpcParameterReader in(dut.data(), dut.bit_pos(), 0);
        skip_reference_and_source(in);
        assert(in.leaf(4) == 1);                 // EFloatingTextType::Health
        skip_string(in);
        assert(in.boolean());                    // bDamage: the default hit
        assert(!in.boolean());                   // bCrit
        assert(!in.boolean());                   // bWeaponCombo
        assert(in.present());                    // ImpactLocation
        for (int axis = 0; axis < 3; ++axis) {
            const auto raw = in.leaf(64);
            double value = 1.0;
            std::memcpy(&value, &raw, sizeof value);
            assert(value == 0.0);
        }
        assert(!in.boolean());                   // bUseDamageEvent
        assert(in.position() == dut.bit_pos());
    }

    // Shape::Empty is the framing alone: five "not written" bits for the
    // five non-bool parameters and one value bit per bool, four of them.
    const auto eout = FloatingTextCodec::display(unbuilt, FloatingTextCodec::Shape::Empty);
    assert(eout.bit_pos() == 9);
    {
        RpcParameterReader in(eout.data(), eout.bit_pos(), 0);
        for (int parameter = 0; parameter < 5; ++parameter) assert(!in.present());
        for (int flag = 0; flag < 4; ++flag) assert(!in.boolean());
        assert(in.position() == 9);
    }

    // Shape::VectorDoubles is neither Measured nor VectorFloats, so it is
    // the only shape that says the vector is three doubles without being the
    // measured one: the same 192 bits as Measured, 317 before them.
    {
        FloatingText number = sample();
        const auto out = FloatingTextCodec::display(number, FloatingTextCodec::Shape::VectorDoubles);
        assert(out.bit_pos() == 517);            // 324 + a 192-bit vector
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        skip_reference_and_source(in);
        assert(in.leaf(4) == 8);                 // EFloatingTextType::Effect
        assert(skip_string(in) == 3);        // "12" and its terminator
        assert(in.leaf(8) == '1');
        assert(in.leaf(8) == '2');
        assert(in.leaf(8) == 0);
        assert(!in.boolean());                   // bDamage
        assert(in.boolean());                    // bCrit
        assert(!in.boolean());                   // bWeaponCombo
        assert(in.present());
        for (const double axis : {100.5, -200.25, 0.0}) {
            const auto raw = in.leaf(64);
            double value = 0.0;
            std::memcpy(&value, &raw, sizeof value);
            assert(value == axis);
        }
        assert(!in.boolean());                   // bUseDamageEvent
        assert(in.position() == out.bit_pos());
    }

    // write_quantized_vector: the width loop starts at one bit and grows
    // until every component fits a signed `bits`-wide two's complement, so a
    // value of 2^(bits-1) is one bit too wide for `bits` and a value of 0 is
    // exactly one bit wide.

    {   // (0, 0, 0): 0 < -1 is false and 0 >= 1 is false, so one bit holds it.
        BunchWriter out;
        FloatingTextCodec::write_quantized_vector(out, 0.0, 0.0, 0.0);
        assert(out.bit_pos() == 10);            // [7 header][3 one-bit components]
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        assert(in.leaf(7) == 0x41);              // width 1 with bit 6 set
        assert(in.leaf(1) == 0);
        assert(in.leaf(1) == 0);
        assert(in.leaf(1) == 0);
        assert(in.position() == 10);
    }
    {   // (1, 3, -1): 1 >= 1 grows the width to two, 3 >= 2 to three, and
        // the components are then masked to the width: 1, 3, and -1 as 111.
        BunchWriter out;
        FloatingTextCodec::write_quantized_vector(out, 1.0, 3.0, -1.0);
        assert(out.bit_pos() == 16);            // [7 header][3 three-bit components]
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        assert(in.leaf(7) == 0x43);              // width 3 with bit 6 set
        assert(in.leaf(3) == 1);
        assert(in.leaf(3) == 3);
        assert(in.leaf(3) == 7);
        assert(in.position() == 16);
    }
    {   // (1, 0, 0): one bit is not enough, two are, and the component
        // carries its low bit -- 1, not the top bit.
        BunchWriter out;
        FloatingTextCodec::write_quantized_vector(out, 1.0, 0.0, 0.0);
        assert(out.bit_pos() == 13);            // [7 header][3 two-bit components]
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        assert(in.leaf(7) == 0x42);              // width 2 with bit 6 set
        assert(in.leaf(2) == 1);
        assert(in.leaf(2) == 0);
        assert(in.leaf(2) == 0);
        assert(in.position() == 13);
    }
    {   // (2, 0, 0): 2 is not below -1 but it is not below 2 either, so two
        // bits are still too few; three hold 2 as 010.
        BunchWriter out;
        FloatingTextCodec::write_quantized_vector(out, 2.0, 0.0, 0.0);
        assert(out.bit_pos() == 16);
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        assert(in.leaf(7) == 0x43);
        assert(in.leaf(3) == 2);
        assert(in.leaf(3) == 0);
        assert(in.leaf(3) == 0);
        assert(in.position() == 16);
    }

    std::cout << "floating text edges: enum, default damage, empty framing, "
                 "vector shape, quantizer widths\n";
    return 0;
}
