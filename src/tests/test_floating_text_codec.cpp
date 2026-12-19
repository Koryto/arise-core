// The damage number over a target (docs/abilities.md): the parameters of
// ClientDisplayFloatingTextWidget, read back leaf by leaf.
#include "protocol/emit/floating_text_codec.h"
#include "protocol/emit/rpc_parameters.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <cstring>

using namespace aoc::protocol::emit;

int main() {
    FloatingText number;
    number.component = {0x1000104ULL, 60, 0x194ea79fU};
    number.type = FloatingTextType::Health;
    number.text = "9";
    number.source_record = 0x5429e5cb9fb50003ULL;
    number.source_instance = 7;
    number.damage = true;
    number.x_cm = -777462.0; number.y_cm = 616611.0; number.z_cm = 15944.0;
    const auto out = FloatingTextCodec::display(number);

    RpcParameterReader in(out.data(), out.bit_pos(), 0);
    assert(in.present());
    assert(in.leaf(64) == 0x1000104ULL);
    assert(in.leaf(32) == 60);
    assert(in.leaf(32) == 0x194ea79fU);
    // DamageSource: the damage record and the hit's number, not a bare zero.
    assert(in.present());
    assert(in.leaf(32) == 0x9fb50003u);
    assert(in.leaf(32) == 0x5429e5cbu);
    assert(in.leaf(32) == 7u);
    assert(in.leaf(32) == 0u);
    assert(in.present());
    // Four bits, not eight: an enum parameter is CeilLogTwo(values) wide and
    // EFloatingTextType has eleven of them (floating_text_codec.h).
    assert(in.leaf(4) == 1);                   // EFloatingTextType::Health
    assert(in.present());
    assert(static_cast<int32_t>(in.leaf(32)) == 2);   // "9" and its terminator
    assert(in.leaf(8) == '9');
    assert(in.leaf(8) == 0);
    assert(in.boolean());                      // bDamage
    assert(!in.boolean());                     // bCrit
    assert(!in.boolean());                     // bWeaponCombo
    // The impact location is three doubles: FVector's ScriptStruct carries
    // STRUCT_NetSerializeNative, so the command calls FVector::NetSerialize,
    // which is `Ar << X << Y << Z` (floating_text_codec.h).
    assert(in.present());
    for (const double axis : {-777462.0, 616611.0, 15944.0}) {
        const auto raw = in.leaf(64);
        double value = 0.0;
        std::memcpy(&value, &raw, sizeof value);
        assert(value == axis);
    }
    assert(!in.boolean());                     // bUseDamageEvent
    assert(in.position() == out.bit_pos());

    // The reference is what addresses the widget; without one there is
    // nothing to draw over and the codec says so rather than sending zeroes.
    FloatingText nowhere = number;
    nowhere.component = {};
    bool refused = false;
    try { FloatingTextCodec::display(nowhere); } catch (const std::exception&) { refused = true; }
    assert(refused);

    assert(out.bit_pos() == 509);  // 317 + a 192-bit vector
    std::cout << "floating text: " << out.bit_pos() << " parameter bits\n";
    return 0;
}
