// Which mount cosmetic a player wears, as its PlayerInfo says it
// (protocol/emit/mount_cosmetic_codec.h), held against retail's
// `pcap_zip_all.zip` "Creation of Ashes/Equipment/aoc character equipment
// equip costume mount" and "... unequip costume mount": the PlayerInfo
// stream on pawn channel 14 that follows the two ClientReceiveStorageEvent
// of the move, its first 81 bits -- [0][SIP 44][u64 record][SIP 0].
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/mount_cosmetic_codec.h"

#include <cassert>
#include <cstdint>
#include <iostream>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::MountCosmeticCodec;

namespace {

bool bit_at(const uint8_t* data, size_t position) { return (data[position >> 3] >> (position & 7)) & 1; }

bool same_bits(const BunchWriter& ours, const uint8_t* theirs, size_t count) {
    if (ours.bit_pos() != count) return false;
    for (size_t i = 0; i < count; ++i)
        if (bit_at(ours.data(), i) != bit_at(theirs, i)) return false;
    return true;
}

// The Steed of the Frayed Copse, equipped (packet 95) and taken off (92).
constexpr uint64_t kSteedOfTheFrayedCopse = 0x5429e8657868004dULL;
constexpr size_t kStreamBits = 81;
constexpr uint8_t kEquipped[] = {0xb0, 0x9a, 0x00, 0xd0, 0xf0, 0xca, 0xd0, 0x53, 0xa8, 0x00, 0x00};
constexpr uint8_t kUnequipped[] = {0xb0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

}  // namespace

int main() {
    const MountCosmeticCodec::Worn none{};
    const MountCosmeticCodec::Worn steed{kSteedOfTheFrayedCopse, 0, 0};
    // Retail's two streams, bit for bit.
    assert(same_bits(MountCosmeticCodec::properties(none, steed), kEquipped, kStreamBits));
    assert(same_bits(MountCosmeticCodec::properties(steed, none), kUnequipped, kStreamBits));
    // Nothing changed: nothing to send, not an empty stream.
    assert(MountCosmeticCodec::properties(steed, steed).bit_pos() == 0);
    assert(MountCosmeticCodec::properties(none, none).bit_pos() == 0);
    // Two at once go out in handle order, each its own handle: 47, then 50.
    {
        const auto both = MountCosmeticCodec::properties(none, {0, 0x10, 0x20});
        BunchWriter expected;
        expected.write_bit(0);
        expected.write_sip(47);
        expected.write_uint64(0x10);
        expected.write_sip(50);
        expected.write_uint64(0x20);
        expected.write_sip(0);
        assert(same_bits(both, expected.data(), expected.bit_pos()));
    }
    // A slot's handle: ground 70, aquatic 73, flying 72; nothing else is one.
    assert(MountCosmeticCodec::handle_of_slot(70) == 44u);
    assert(MountCosmeticCodec::handle_of_slot(73) == 47u);
    assert(MountCosmeticCodec::handle_of_slot(72) == 50u);
    assert(!MountCosmeticCodec::handle_of_slot(71) && !MountCosmeticCodec::handle_of_slot(74));
    std::cout << "test_mount_cosmetic_codec passed\n";
    return 0;
}
