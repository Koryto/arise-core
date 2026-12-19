#include "world/pet_command_wire.h"

#include <cassert>
#include <cstddef>
#include <iterator>
#include <vector>

// Writes `value` LSB first at bit `at` of `bytes`.
static void put(std::vector<uint8_t>& bytes, size_t at, uint64_t value, size_t width) {
    for (size_t i = 0; i < width; ++i)
        if ((value >> i) & 1u) bytes[(at + i) >> 3] |= static_cast<uint8_t>(1u << ((at + i) & 7));
}

int main() {
    constexpr uint64_t kSicCommand = 0x5429e835a1c60000ULL, kSicAbility = 0x5429e8383ef90004ULL;
    // The shape the captured bunches have: a header bit, the 64-bit PetCommandId, a bit and the
    // 64-bit target, its server id and randomizer, and the 64-bit AbilityId in the last 64 bits.
    std::vector<uint8_t> payload(64, 0);
    put(payload, 0, 1, 1);
    put(payload, 1, kSicCommand, 64);
    put(payload, 65, 1, 1);
    put(payload, 66, 0x1234567890abcdefULL, 64);
    put(payload, 130, 0xeffca9510000003cULL, 64);
    put(payload, 387, 1, 1);
    put(payload, 388, kSicAbility, 64);
    const auto in = aoc::world::pet_command_in(payload.data(), 0, 452);
    assert(in.command == kSicCommand);
    assert(in.ability == kSicAbility);
    assert(in.is_command);
    assert(!in.ability_only);

    // A payload too short to hold a field leaves it zero, and reads from an unaligned bunch start.
    assert(aoc::world::pet_command_in(payload.data(), 0, 64).command == 0);
    assert(aoc::world::pet_command_in(payload.data(), 0, 64).ability == 0);
    std::vector<uint8_t> shifted(64, 0);
    put(shifted, 5 + aoc::world::kPetCommandHeaderBits, kSicCommand, 64);
    put(shifted, 5 + 388, kSicAbility, 64);
    const auto moved = aoc::world::pet_command_in(shifted.data(), 5, 452);
    assert(moved.command == kSicCommand);
    assert(moved.ability == kSicAbility);

    // The captured bunches, byte for byte, each 452 bits from one bit into the first byte the log
    // printed (dist/Release/logs/emu-20261004-141353.log:90136, which :90316 repeats).
    const std::vector<uint8_t> sic_first{
        0x02, 0x00, 0x18, 0x87, 0xd6, 0xa0, 0xa7, 0x50,
        0x05, 0xf0, 0xad, 0x08, 0x00, 0x00, 0x00, 0x00,
        0xe0, 0x01, 0x00, 0x00, 0x88, 0xe2, 0x52, 0x64,
        0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x90, 0x00, 0x20, 0xdf, 0x07, 0x07, 0x3d, 0x85,
        0x6a,
    };
    // emu-20261004-141353.log:90350, the same button with another target, and :90464 with a third.
    const std::vector<uint8_t> sic_target{
        0x02, 0x00, 0x18, 0x87, 0xd6, 0xa0, 0xa7, 0x50,
        0x05, 0x30, 0xad, 0x08, 0x00, 0x00, 0x00, 0x00,
        0xe0, 0x01, 0x00, 0x00, 0xe0, 0x77, 0xc7, 0x83,
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x90, 0x00, 0x20, 0xdf, 0x07, 0x07, 0x3d, 0x85,
        0x6a,
    };
    const std::vector<uint8_t> sic_mob{
        0x02, 0x00, 0x18, 0x87, 0xd6, 0xa0, 0xa7, 0x50,
        0x05, 0x10, 0xae, 0x08, 0x00, 0x00, 0x00, 0x00,
        0xe0, 0x01, 0x00, 0x00, 0x50, 0xf4, 0xac, 0x17,
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x90, 0x00, 0x20, 0xdf, 0x07, 0x07, 0x3d, 0x85,
        0x6a,
    };
    // emu-20261004-125706.log:90511, the same again with a shorter bunch behind it.
    const std::vector<uint8_t> sic_last{
        0x02, 0x00, 0x18, 0x87, 0xd6, 0xa0, 0xa7, 0x50,
        0x05, 0x30, 0xad, 0x08, 0x00, 0x00, 0x00, 0x00,
        0xe0, 0x01, 0x00, 0x00, 0xe0, 0x77, 0xc7, 0x83,
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x90, 0x00, 0x20, 0xdf, 0x07, 0x07, 0x3d, 0x85,
        0x0a,
    };
    for (const auto& bunch : {sic_first, sic_target, sic_mob, sic_last}) {
        const auto sent = aoc::world::pet_command_in(bunch.data(), 1, 452);
        assert(sent.command == kSicCommand);   // the head is the PetCommandId the bar sends
        assert(sent.ability == kSicAbility);   // the tail is the ability that button fires
        assert(sent.is_command);
        assert(!sent.ability_only);
    }

    // Round 10's Guardian stomp, sent twice (emu-20261004-125706.log:90117 and :90121): the head
    // names a PetCommandId no button of ours sends, the tail an ability of no button of ours.
    const std::vector<uint8_t> stomp{
        0x02, 0x00, 0xb8, 0x4f, 0xb4, 0xa3, 0xa7, 0x50,
        0x05, 0xf0, 0xad, 0x08, 0x00, 0x00, 0x00, 0x00,
        0xe0, 0x01, 0x00, 0x00, 0x88, 0xe2, 0x52, 0x64,
        0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x50, 0xb6, 0x60, 0x6f, 0x6b, 0x03, 0x3d, 0x85,
        0x6a,
    };
    const auto cast = aoc::world::pet_command_in(stomp.data(), 1, 452);
    assert(cast.command == 0x5429e8ed13ee0000ULL);
    assert(cast.ability == 0x5429e81b5b7b05b2ULL);   // Summoner_Pet_Guardian_Stomp
    assert(!cast.is_command);
    assert(cast.ability_only);
    assert(aoc::world::pet_command_ability(cast.command) == 0);
    assert(aoc::world::pet_bar_command(cast.ability) == 0);

    // The pet bar: eight buttons, each pairing retail's PetCommandId with the ability it fires, and
    // a payload shaped like a capture's reads that pair back out of it.
    assert(std::size(aoc::world::kPetBar) == 8);
    assert(aoc::world::kPetBar[3].command == 0x5429e83d72430001ULL);
    assert(aoc::world::kPetBar[2].command != aoc::world::kPetBar[2].ability);
    for (const auto& entry : aoc::world::kPetBar) {
        assert(aoc::world::pet_command_ability(entry.command) == entry.ability);
        assert(aoc::world::pet_bar_command(entry.ability) == entry.command);
        std::vector<uint8_t> one(64, 0);
        put(one, 0, 1, 1);
        put(one, 1, entry.command, 64);
        put(one, 388, entry.ability, 64);
        const auto sent = aoc::world::pet_command_in(one.data(), 0, 452);
        assert(sent.command == entry.command);
        assert(sent.ability == entry.ability);
        assert(sent.is_command);
        assert(!sent.ability_only);
    }
    // The kit buttons after them (round 33): each with the PetCommandId the client wrote when
    // it was dragged out of the spell book, never its own ability id, and none of them a bar
    // command, so a press of one reads as the pet's ability. The StanceSwap was never dragged.
    assert(std::size(aoc::world::kPetKitBar) == 9);
    for (const auto& entry : aoc::world::kPetKitBar) {
        assert(entry.command != entry.ability);
        assert(aoc::world::pet_command_ability(entry.command) == 0);
        assert(aoc::world::pet_bar_command(entry.ability) == 0);
        assert(entry.ability != 0x5429e81b5bb505b8ULL);   // Summoner_Pet_Hunter_StanceSwap
        std::vector<uint8_t> one(64, 0);
        put(one, 0, 1, 1);
        put(one, 1, entry.command, 64);
        put(one, 388, entry.ability, 64);
        const auto sent = aoc::world::pet_command_in(one.data(), 0, 452);
        assert(!sent.is_command);
        assert(sent.ability_only && sent.ability == entry.ability);
    }
    // A payload with nothing in the tail is neither a command nor an ability.
    std::vector<uint8_t> bare(64, 0);
    put(bare, 1, 0x5429e8ed13ee0000ULL, 64);
    const auto unknown = aoc::world::pet_command_in(bare.data(), 0, 452);
    assert(unknown.command == 0x5429e8ed13ee0000ULL);
    assert(unknown.ability == 0);
    assert(!unknown.is_command);
    assert(!unknown.ability_only);

    // Go To Location: walk to the spot, hold once at heel, Follow (no spot) returns to the owner.
    using aoc::world::PetSpot;
    const std::optional<PetSpot> spot = PetSpot{1000, 0, 0}, owner = PetSpot{0, 0, 0};
    auto dest = aoc::world::pet_destination(spot, false, owner, 0, 0, 220);
    assert(dest && dest->x == 1000);
    assert(!aoc::world::pet_destination(spot, false, owner, 900, 0, 220));
    assert(!aoc::world::pet_destination(std::nullopt, true, owner, 5, 5, 220));
    dest = aoc::world::pet_destination(std::nullopt, false, owner, 900, 0, 220);
    assert(dest && dest->x == 0);

    // Passive stance pressed (dist/Release/logs/emu-20261004-195858.log:90412, 452 bits from one bit
    // in): its head is Passive's own PetCommandId, which the bar must send for the client to press it.
    const std::vector<uint8_t> passive{
        0x0a, 0x00, 0x48, 0xac, 0xf6, 0xa0, 0xa7, 0x50, 0x55, 0x9f, 0xee, 0x32, 0xa8, 0x87, 0x72,
        0x13, 0x7a, 0xa0, 0x4f, 0x41, 0x1f, 0x43, 0x83, 0x58, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x70, 0x01, 0x20, 0xd2, 0xb5, 0x07, 0x3d, 0x85, 0x6a,
    };
    constexpr uint64_t kPassiveCommand = 0x5429e83dab120002ULL, kPassiveAbility = 0x5429e83dae91000bULL;
    const auto pressed = aoc::world::pet_command_in(passive.data(), 1, 452);
    assert(pressed.command == kPassiveCommand);
    assert(pressed.ability == kPassiveAbility);
    assert(pressed.is_command);
    assert(aoc::world::pet_bar_command(kPassiveAbility) == kPassiveCommand);
    return 0;
}
