// Edge test: the class GUID table has exactly eight entries, so an empty class
// name must stay unsupported (no zero GUID), and the optional ranged-weapon
// field must land on RepLayout handle 29, the one after SecondaryClassId 26-28.
#include "protocol/emit/class_identity_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <iostream>
#include <optional>
#include <string_view>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
int main() {
    using aoc::protocol::emit::ClassIdentityCodec;
    // --- Edge 1: an unsupported class name must not resolve to a record GUID.
    // With a 9-slot table the spare std::pair value-initialises to {"", 0},
    // which the lookup loop would match for the empty string_view.
    const std::string_view empty_name{""};
    assert(!ClassIdentityCodec::record_guid(empty_name));
    aoc::world::CharacterIdentity unnamed{"id", "world", "name", "", 0, 1};
    assert(ClassIdentityCodec::component(unnamed, 0x1000016).bit_pos() == 0);
    assert(ClassIdentityCodec::component(unnamed, 0x1000016, std::optional<bool>(true)).bit_pos() == 0);
    // Case and prefix variants are not table keys either.
    assert(!ClassIdentityCodec::record_guid("mage"));
    assert(!ClassIdentityCodec::record_guid("Mage "));
    assert(!ClassIdentityCodec::record_guid("Bardish"));
    // --- Edge 2: handle 29 is the first slot past SecondaryClassId 26-28.
    assert(ClassIdentityCodec::kUsingRangedWeapon == 29);
    aoc::world::CharacterIdentity bard{"id", "world", "name", "Bard", 0, 1};
    for (const bool ranged : {false, true}) {
        const std::optional<bool> using_ranged_weapon{ranged};
        const auto wire = ClassIdentityCodec::component(bard, 0x1000016, using_ranged_weapon);
        size_t pos = 0;
        const size_t size = (wire.bit_pos() + 7) / 8;
        auto bits = [&](int n) { return ue5::read_bits(wire.data(), size, pos, n); };
        auto sip = [&]() { return ue5::read_sip(wire.data(), size, pos); };
        // Block header: [1 rep layout][0 subobject][128-bit Intrepid guid][1 stably named].
        assert(bits(1) == 1 && bits(1) == 0);
        assert(bits(64) == 0x1000016 && bits(32) == 0 && bits(32) == 0 && bits(1) == 1);
        const auto length = sip();
        const auto end = pos + length;
        // Payload: [0 Name-None][sip 23][Guid][sip 24][TypeId][sip 29][bIsUsingRangedWeapon][sip 0].
        assert(bits(1) == 0 && sip() == 23);
        assert(bits(64) == 0x62cec20f5679ULL); // Bard, DefaultClasses entry 2
        assert(sip() == 24 && bits(64) == 0x2b2122875fcee9faULL);
        assert(sip() == 29);                   // <-- the edge under test
        assert(bits(1) == (ranged ? 1u : 0u));
        assert(sip() == 0 && pos == end && pos == wire.bit_pos());
        // 1 + 8 + 64 + 8 + 64 + 8 + 1 + 8 payload bits; the payload length sip
        // needs two bytes once it passes 127.
        assert(length == 162);
        assert(wire.bit_pos() == 309);
    }
    std::cout << "test_class_identity_codec_edges passed\n";
    return 0;
}
