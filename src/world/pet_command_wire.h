#pragma once
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <optional>

namespace aoc::world {

/// One button of the pet bar: the command's ability beside the PetCommandId
/// retail pairs it with. The ids are read off the slots Keith dragged out of
/// the pet menu (round 5, `[Actionbar] ... pet command 0x`); the client greys
/// out a slot whose PetCommandId is not its own, and sends nothing for one
/// whose PetCommandId is no PetCommand record (client protocol-ref). Passive's
/// was read off a drag (`emu-20261004-161732.log`, 16:34:33, bank 0 slot 9) and
/// the head of a ServerSendPetCommand (`emu-20261004-195858.log`, 20:11:43).
/// Dismiss: read off the slot Keith dragged out of the spell book (2026-10-04 20:39).
struct PetBarEntry { uint64_t ability, command; };
inline constexpr PetBarEntry kPetBar[] = {
    {0x5429e81b38d10222ULL, 0x5429e835a2000001ULL},   // Follow
    {0x5429e81b3f630258ULL, 0x5429e84953640002ULL},   // Stay
    {0x5429e8383ef90004ULL, 0x5429e835a1c60000ULL},   // Sic
    {0x5429e83d72e50004ULL, 0x5429e83d72430001ULL},   // Go To Location
    {0x5429e83dae730009ULL, 0x5429e83daafa0000ULL},   // Assist stance
    {0x5429e83dae83000aULL, 0x5429e83dab110001ULL},   // Defensive stance
    {0x5429e83dae91000bULL, 0x5429e83dab120002ULL},   // Passive stance
    {0x5429e84aa1b9026dULL, 0x5429e84aa50e026eULL},   // Dismiss (dragged by Keith 2026-10-04 20:39)
};

/// The pets' own kits on the pet bar, after the eight commands (Keith, Summoner
/// pass round 33: "the Hunter kit abilities are not on the pet bar at all, I
/// have to drag them from the spellbook"). Each beside the PetCommandId the
/// client itself wrote when Keith dragged it out of the spell book
/// (`[Actionbar] ... set (type 8, ability, pet command)`, emu-20261004-*.log and
/// emu-20261005-*.log): most carry 0x5429e8907cef0000, Stomp and Brace
/// 0x5429e8ed13ee0000, Lunge 0x5429e85044280037. `GameServer::send_pet_bar`
/// sends the ones of the pet that is out. The Hunter's StanceSwap has never
/// been dragged, so its id is not known and it is left off, not guessed.
inline constexpr PetBarEntry kPetKitBar[] = {
    {0x5429e84a8a7000aeULL, 0x5429e8907cef0000ULL},   // Summoner_Pet_Guardian_Taunt
    {0x5429e81b5b7b05b2ULL, 0x5429e8ed13ee0000ULL},   // Summoner_Pet_Guardian_Stomp
    {0x5429e8dbb7360000ULL, 0x5429e8ed13ee0000ULL},   // Summoner_Pet_Guardian_Brace
    {0x5429e81b5bab05b7ULL, 0x5429e8907cef0000ULL},   // Summoner_Pet_Hunter_Eviscerate
    {0x5429e81b5b9705b5ULL, 0x5429e8907cef0000ULL},   // Summoner_Pet_Hunter_Incapacitate
    {0x5429e81b5ba205b6ULL, 0x5429e85044280037ULL},   // Summoner_Pet_Hunter_Lunge
    {0x5429e81b5bd905bcULL, 0x5429e8907cef0000ULL},   // Summoner_Pet_Mystic_EssenceEruption
    {0x5429e81b5bc705baULL, 0x5429e8907cef0000ULL},   // Summoner_Pet_Mystic_Recreate
    {0x5429e895d99a0000ULL, 0x5429e8907cef0000ULL},   // Summoner_Pet_Mystic_Cleanse
};

/// The ability a pet bar button fires, or zero when `command` is no button of
/// ours. A payload's head is the PetCommandId that was pressed, so the head
/// alone says what was ordered.
inline uint64_t pet_command_ability(uint64_t command) {
    for (const auto& entry : kPetBar)
        if (entry.command == command) return entry.ability;
    return 0;
}

/// The PetCommandId the pet bar sends for `ability`, or zero when no button
/// fires it: the client casts its pet's abilities through the same RPC, and
/// such a payload carries an ability of no button of ours.
inline uint64_t pet_bar_command(uint64_t ability) {
    for (const auto& entry : kPetBar)
        if (entry.ability == ability) return entry.command;
    return 0;
}

/// A one-bit header, then the 64-bit PetCommandId of
/// `ABaseCharacter::ServerSendPetCommand(PetCommandId, TargetData, AbilityId)`,
/// then `FPetCommandTargetData`, then the 64-bit AbilityId that closes the
/// payload. All seven captured bunches spell both ids the same way -- five
/// distinct byte strings, `dist/Release/logs/emu-20261004-141353.log:90136`
/// (repeated at :90316), :90350, :90464 and `emu-20261004-125706.log:90117`
/// (repeated at :90121), :90511 -- each 452 bits wide and each starting one bit
/// into the first byte the log printed. That is the only alignment that reads
/// the Sic button's PetCommandId (0x5429e835a1c60000) in the head and the
/// ability it fires (0x5429e8383ef90004) in the tail: a bit to either side the
/// head reads 0xaa14f41ad0e30000, a per-RPC serial rather than an id, and the
/// tail no longer ends on the payload's last bit. The header is one bit, not
/// two; a two-bit header lands the head on that serial. So the two fields are
/// read where they are, not searched for.
inline constexpr size_t kPetCommandHeaderBits = 1;
inline constexpr size_t kPetCommandFieldBits = 64;

/// What one payload says. `ability_only` is the answer to "not a command but
/// an ability": the head names no button of ours while the tail names an
/// ability no button fires, which is what the client's Guardian stomp sends
/// (`emu-20261004-125706.log:90117`, twice).
struct PetCommandIn {
    uint64_t command = 0;      // the head, or 0 when the payload is too short to hold it
    uint64_t ability = 0;       // the tail, or 0 when the payload is too short to hold it
    bool is_command = false;   // the head is a pet bar button
    bool ability_only = false; // no button in the head, an ability of no button in the tail
};

/// `kPetCommandFieldBits` bits LSB first from bit `at` of `data`.
inline uint64_t pet_command_field(const uint8_t* data, size_t at) {
    uint64_t value = 0;
    for (size_t i = 0; i < kPetCommandFieldBits; ++i)
        value |= static_cast<uint64_t>((data[(at + i) >> 3] >> ((at + i) & 7)) & 1u) << i;
    return value;
}

/// The two ids a `ServerSendPetCommand` payload carries, at the offsets above.
/// A payload too short to hold a field leaves it zero, as a client that sends
/// the block empty does.
inline PetCommandIn pet_command_in(const uint8_t* data, size_t pos, size_t payload_bits) {
    PetCommandIn in;
    if (payload_bits < kPetCommandHeaderBits + kPetCommandFieldBits) return in;
    in.command = pet_command_field(data, pos + kPetCommandHeaderBits);
    in.is_command = pet_command_ability(in.command) != 0;
    if (payload_bits < kPetCommandFieldBits) return in;
    in.ability = pet_command_field(data, pos + payload_bits - kPetCommandFieldBits);
    in.ability_only = !in.is_command && in.ability != 0 && pet_bar_command(in.ability) == 0;
    return in;
}

/// Where a pet walks to: the spot Go To Location named until it stands
/// within `heel_cm` of it (then it holds there, as for Stay), else nowhere
/// when told to stay, else its owner.
struct PetSpot { double x = 0, y = 0, z = 0; };
inline std::optional<PetSpot> pet_destination(const std::optional<PetSpot>& go_to, bool staying,
                                              const std::optional<PetSpot>& owner, double at_x, double at_y,
                                              double heel_cm) {
    if (go_to) {
        const double dx = go_to->x - at_x, dy = go_to->y - at_y;
        if (std::sqrt(dx * dx + dy * dy) <= heel_cm) return std::nullopt;
        return go_to;
    }
    if (staying) return std::nullopt;
    return owner;
}

}  // namespace aoc::world
