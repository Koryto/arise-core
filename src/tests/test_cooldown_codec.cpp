// The cooldown entry the client reads, against the one retail sends.
#include "protocol/emit/cooldown_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "mount_sprint_fixtures.h"
#undef NDEBUG
#include <bit>
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

using aoc::protocol::emit::AbilityCooldown;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CooldownCodec;
using aoc::protocol::emit::FIntrepidNetworkGUID;

namespace {

std::string bits_of(const BunchWriter& writer) {
    std::string out;
    for (size_t i = 0; i < writer.bit_pos(); ++i) out += ((writer.data()[i / 8] >> (i % 8)) & 1) ? '1' : '0';
    return out;
}

// A block on a mount's AbilityComponent, against retail's field block
// (tests/mount_sprint_fixtures.h): everything after the component's header is
// retail's to the bit, and the header names the component whole and says
// retail's length.
void same_as_retail(const char* what, const BunchWriter& block, const FIntrepidNetworkGUID& component,
                    const std::string& retail) {
    BunchWriter header;
    header.write_bit(0);
    header.write_bit(0);
    aoc::protocol::emit::write_intrepid_guid(header, component);
    header.write_bit(1);
    header.write_sip(static_cast<uint32_t>(retail.size()));
    const auto mine = bits_of(block);
    if (mine == bits_of(header) + retail) return;
    std::cout << what << ": " << mine.size() << " bits against retail's " << bits_of(header).size() + retail.size() << "\n";
    assert(false);
}

// A mount's Dash, as retail answers it (net/npc/mount_sprint.h): its entry in
// the mount's own Cooldowns -- cooldown_at, the bit in front of the delta set --
// and the entry taken out 30 s later, on a base the codec is told
// (cooldown_ended_at), since retail's removal skips a key.
void a_mounts_dash() {
    namespace fx = mount_sprint_fixtures;
    const FIntrepidNetworkGUID drake{fx::kDrakeComponent, fx::kDrakeServerId, fx::kDrakeRandomizer};
    AbilityCooldown entry;
    entry.ability_id = 0x5429e6448d6619ddULL;   // MountAbility_Sprint
    entry.seconds = 30.0f;
    entry.triggered = true;
    entry.started = std::bit_cast<double>(fx::kDrakeStarts[0]);
    entry.ends = entry.started + 30.0;
    entry.charges = 0;
    same_as_retail("Drake pkt 186, the entry", CooldownCodec::cooldown_at(drake, 19, 7, entry), drake, fx::kDrake186);
    same_as_retail("Drake pkt 2306, the entry taken out", CooldownCodec::cooldown_ended_at(drake, 21, 19, 7), drake,
                   fx::kDrake2306);
    same_as_retail("Drake pkt 4668, the second taken out", CooldownCodec::cooldown_ended_at(drake, 24, 22, 8), drake,
                   fx::kDrake4668);
    // The same block with the base the old form takes, the key before it, is not retail's.
    assert(bits_of(CooldownCodec::cooldown_ended_at(drake, 21, 20, 7)) != bits_of(CooldownCodec::cooldown_ended_at(drake, 21, 19, 7)));

    const FIntrepidNetworkGUID bird{fx::kTerrorBirdComponent, fx::kTerrorBirdServerId, fx::kTerrorBirdRandomizer};
    entry.started = std::bit_cast<double>(fx::kTerrorBirdStart);
    entry.ends = entry.started + 30.0;
    same_as_retail("Terror Bird pkt 87, the entry", CooldownCodec::cooldown_at(bird, 7, 3, entry), bird, fx::kTerrorBird87);

    // A removal needs its component, a key past its base and an item.
    for (auto&& build : {+[] { CooldownCodec::cooldown_ended_at({0, 30, 1}, 21, 19, 7); },
                         +[] { CooldownCodec::cooldown_ended_at({3783370, 30, 1}, 21, 21, 7); },
                         +[] { CooldownCodec::cooldown_ended_at({3783370, 30, 1}, 21, 19, 0); }}) {
        bool refused = false;
        try { build(); } catch (const std::invalid_argument&) { refused = true; }
        assert(refused);
    }
}

}  // namespace

int main() {
    // One changed entry, decoded out of a fighter capture: `Fighter_Berserk`
    // triggered, thirty seconds, and the two server-clock times thirty apart.
    // The delta header said key 556, base 555, nothing deleted, one changed.
    //
    // 289 bits, not the 128 this codec first sent. That number came from a
    // capture of blocking in which every entry happened to be untriggered;
    // over all the captures there are 1523 of those and 265 of these.
    static const uint8_t kRetailItem[] = {
        0x82, 0x00, 0x00, 0x00, 0xc8, 0x28, 0x12, 0x94, 0xe3, 0xe4, 0x29, 0x54,
        0x01, 0x00, 0xe0, 0x83, 0x82, 0xb9, 0xcb, 0x34, 0xbe, 0xcb, 0xd5, 0x82,
        0x82, 0xb9, 0xcb, 0xb4, 0xc5, 0xcb, 0xd5, 0x82, 0x00, 0x00, 0x00, 0x00,
        0x00,
    };
    constexpr size_t kItemBits = 289;
    constexpr uint32_t kItem = 130;
    constexpr uint64_t kAbility = 0x5429e4e3941228c8ULL;   // Fighter_Berserk

    AbilityCooldown entry;
    entry.ability_id = kAbility;
    entry.seconds = 30.0f;
    entry.triggered = true;
    entry.started = 14102264.824934365;
    entry.ends = 14102294.824934365;
    entry.charges = 0;

    const auto block = CooldownCodec::cooldown(0x10000fe, 556, kItem, entry);
    const auto* data = block.data();
    const auto len = block.bit_pos() / 8 + 1;

    size_t at = 0;
    assert(ue5::read_bits(data, len, at, 1) == 0);   // a custom delta
    assert(ue5::read_bits(data, len, at, 1) == 0);   // on a subobject
    assert(ue5::read_bits(data, len, at, 64) == 0x10000fe);
    assert(ue5::read_bits(data, len, at, 32) == 0 && ue5::read_bits(data, len, at, 32) == 0);
    assert(ue5::read_bits(data, len, at, 1) == 1);   // stably named
    ue5::read_sip(data, len, at);
    assert(ue5::read_serialize_int(data, len, at, CooldownCodec::kFieldMax)
           == CooldownCodec::kCooldownsField);
    const auto payload = ue5::read_sip(data, len, at);
    assert(ue5::read_bits(data, len, at, 1) == 0);   // the legacy fast array bit
    assert(ue5::read_bits(data, len, at, 32) == 556);
    assert(ue5::read_bits(data, len, at, 32) == 555);   // chained onto the key before
    assert(ue5::read_bits(data, len, at, 32) == 0);     // nothing deleted
    assert(ue5::read_bits(data, len, at, 32) == 1);     // one changed

    // The item itself, bit for bit against retail's.
    assert(block.bit_pos() - at == kItemBits);
    assert(payload == 1 + 128 + kItemBits);
    for (size_t bit = 0; bit < kItemBits; ++bit) {
        const auto mine = (data[(at + bit) / 8] >> ((at + bit) % 8)) & 1;
        const auto theirs = (kRetailItem[bit / 8] >> (bit % 8)) & 1;
        if (mine != theirs) {
            std::cout << "bit " << bit << " differs\n";
            assert(mine == theirs);
        }
    }

    // An ended cooldown is the same entry, deleted, and carries no float.
    // `end - start` is the duration, in every one of the 265 items measured.
    assert(std::abs((entry.ends - entry.started) - entry.seconds) < 1e-6);

    const auto ended = CooldownCodec::cooldown_ended(0x10000fe, 557, kItem);
    assert(ended.bit_pos() < block.bit_pos());

    // A delta needs a component, a key and an ability.
    for (auto&& build : {+[]{ CooldownCodec::cooldown(0, 1, 1, {1, 1.0f}); },
                         +[]{ CooldownCodec::cooldown(1, 0, 1, {1, 1.0f}); },
                         +[]{ CooldownCodec::cooldown(1, 1, 0, {1, 1.0f}); },
                         +[]{ CooldownCodec::cooldown(1, 1, 1, {}); }}) {
        bool refused = false;
        try { build(); } catch (const std::invalid_argument&) { refused = true; }
        assert(refused);
    }

    a_mounts_dash();

    std::cout << "cooldown codec: " << kItemBits << " bits identical to retail, "
              << entry.seconds << " s on ability " << std::hex << kAbility << std::dec << "\n";
    return 0;
}
