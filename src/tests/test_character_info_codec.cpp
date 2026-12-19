// BaseCharacterInfo's wire form: the four GUID words under handles 3..6, the
// name under 8, the owner's under 9, the server id under 12, a trailing 0, and
// the bHideNameplate probe under 15 -- each read back with the independent
// ue5 decoders, and the subobject block that carries them.
#include "protocol/emit/character_info_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CharacterInfoCodec;
using aoc::protocol::emit::FIntrepidNetworkGUID;
// A plain alias, not a using-declaration: Identity is a member of the class,
// and naming it in a using-declaration is a non-class-scope member error.
using Identity = aoc::protocol::emit::CharacterInfoCodec::Identity;

// The handles are measured, not counted: they come from the client's own
// registration records (design generator handles ..., CL439850),
// cited in character_info_codec.h's own table.
static_assert(CharacterInfoCodec::kCharacterGuid == 3u);
static_assert(CharacterInfoCodec::kCharacterName == 8u);
static_assert(CharacterInfoCodec::kCreatureOwnerName == 9u);
static_assert(CharacterInfoCodec::kServerId == 12u);
static_assert(CharacterInfoCodec::kHideNameplate == 15u);

namespace {

// A cursor over a bunch's bits. Every field is read through ue5::read_bits /
// ue5::read_sip, which are separate implementations from BunchWriter's
// write_sip / write_bits: their agreement is the check.
struct Cursor {
    const uint8_t* d;
    size_t len;
    size_t at = 0;

    uint64_t bits(int n) { return ue5::read_bits(d, len, at, n); }
    uint64_t sip() { return ue5::read_sip(d, len, at); }

    // An FString as write_fstring_ansi lays it down: int32 count including the
    // NUL, then the characters, then the NUL itself.
    std::string fstring() {
        const int32_t saved = static_cast<int32_t>(bits(32));
        assert(saved > 0);  // an empty string is never written; it is skipped
        std::string s;
        for (int32_t i = 1; i < saved; ++i)
            s.push_back(static_cast<char>(static_cast<uint8_t>(bits(8))));
        assert(bits(8) == 0);  // the NUL terminator
        return s;
    }

    FIntrepidNetworkGUID guid() {
        const uint32_t lo = static_cast<uint32_t>(bits(32));
        const uint32_t hi = static_cast<uint32_t>(bits(32));
        FIntrepidNetworkGUID g;
        g.ObjectId = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
        g.ServerId = static_cast<uint32_t>(bits(32));
        g.Randomizer = static_cast<uint32_t>(bits(32));
        return g;
    }
};

Cursor over(const BunchWriter& w) {
    return Cursor{w.data(), w.byte_size()};
}

}  // namespace

int main() {
    // ── identity: the shortest legal stream ────────────────────────────────
    // 1 checksum bit + 4 x (1-byte handle + 32-bit word) + 1-byte handle 12
    // + 32-bit server id + the terminating 0. No name, no owner.
    {
        Identity who;  // four zero words, no name, no owner, server 0
        const auto bunch = CharacterInfoCodec::identity(who);
        assert(bunch.bit_pos() == 1 + 4 * 40 + 8 + 32 + 8);  // 209
        assert(bunch.byte_size() == 27);  // (209 + 7) / 8

        auto in = over(bunch);
        assert(in.bits(1) == 0);                 // no checksum
        for (uint32_t word = 0; word < 4; ++word) {
            assert(in.sip() == CharacterInfoCodec::kCharacterGuid + word);
            assert(in.bits(32) == 0);
        }
        // Handle 8 and 9 are absent: the very next handle is 12.
        assert(in.sip() == CharacterInfoCodec::kServerId);
        assert(in.bits(32) == 0);                // server id
        assert(in.sip() == 0);                   // the end of the stream
        assert(in.at == bunch.bit_pos());
    }

    // ── the four GUID words, in order, each one a full 32 bits ────────────
    {
        Identity who;
        who.guid = {0x00000001u, 0x00000002u, 0x00000003u, 0x00000004u};
        who.server_id = 0xFFFFFFFFu;
        const auto bunch = CharacterInfoCodec::identity(who);
        assert(bunch.bit_pos() == 209);

        auto in = over(bunch);
        assert(in.bits(1) == 0);
        assert(in.sip() == 3 && in.bits(32) == 0x00000001u);
        assert(in.sip() == 4 && in.bits(32) == 0x00000002u);
        assert(in.sip() == 5 && in.bits(32) == 0x00000003u);
        assert(in.sip() == 6 && in.bits(32) == 0x00000004u);
        assert(in.sip() == 12);
        assert(in.bits(32) == 0xFFFFFFFFu);       // the full unsigned range
        assert(in.sip() == 0 && in.at == bunch.bit_pos());
    }

    // Every word at its extreme: all ones survives all 32 bits, and the
    // stream does not grow.
    {
        Identity who;
        who.guid = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
        who.server_id = 0xFFFFFFFFu;
        const auto bunch = CharacterInfoCodec::identity(who);
        assert(bunch.bit_pos() == 209);
        auto in = over(bunch);
        assert(in.bits(1) == 0);
        for (uint32_t word = 0; word < 4; ++word) {
            assert(in.sip() == 3 + word);
            assert(in.bits(32) == 0xFFFFFFFFu);
        }
        assert(in.sip() == 12 && in.bits(32) == 0xFFFFFFFFu);
        assert(in.sip() == 0 && in.at == bunch.bit_pos());
    }

    // ── owner only: handle 8 is skipped, 9 follows the GUID ────────────────
    {
        Identity who;
        who.guid = {923396868u, 1786987094u, 2610128754u, 3604972804u};
        who.owner_name = "Otso";
        who.server_id = 36;
        const auto bunch = CharacterInfoCodec::identity(who);
        // 209 + handle 9 (8) + int32 count (32) + 4 chars (32) + NUL (8)
        assert(bunch.bit_pos() == 209 + 80);
        assert(bunch.bit_pos() == 289);  // what retail's pkt 1025 carries

        auto in = over(bunch);
        assert(in.bits(1) == 0);
        assert(in.sip() == 3 && in.bits(32) == 923396868u);
        assert(in.sip() == 4 && in.bits(32) == 1786987094u);
        assert(in.sip() == 5 && in.bits(32) == 2610128754u);
        assert(in.sip() == 6 && in.bits(32) == 3604972804u);
        // Straight to 9: no 8 anywhere.
        assert(in.sip() == CharacterInfoCodec::kCreatureOwnerName);
        assert(in.fstring() == "Otso");
        assert(in.sip() == CharacterInfoCodec::kServerId && in.bits(32) == 36u);
        assert(in.sip() == 0 && in.at == bunch.bit_pos());
    }

    // ── both names: 8 then 9, name first, counts including the NUL ───────
    {
        Identity who;
        who.guid = {639353072u, 759709772u, 3086230929u, 26541454u};
        who.name = "Lionhold Charger";  // 16 characters
        who.owner_name = "Otso";
        who.server_id = 36;
        const auto bunch = CharacterInfoCodec::identity(who);
        // 209 + (8 + 32 + 16*8 + 8) + (8 + 32 + 4*8 + 8)
        assert(bunch.bit_pos() == 209 + 176 + 80);
        assert(bunch.bit_pos() == 465);  // what retail's pkt 2986 carries

        auto in = over(bunch);
        assert(in.bits(1) == 0);
        for (uint32_t word = 0; word < 4; ++word) {
            assert(in.sip() == 3 + word);
            assert(in.bits(32) == who.guid[word]);
        }
        const size_t at_name = in.at;
        assert(in.sip() == CharacterInfoCodec::kCharacterName);
        assert(in.fstring() == "Lionhold Charger");
        assert(in.at - at_name == 8 + 32 + 17 * 8);  // handle, count, 16+NUL
        assert(in.sip() == CharacterInfoCodec::kCreatureOwnerName);
        assert(in.fstring() == "Otso");
        assert(in.sip() == CharacterInfoCodec::kServerId && in.bits(32) == 36u);
        assert(in.sip() == 0 && in.at == bunch.bit_pos());
    }

    // ── name only: 12 follows the name straight away ──────────────────────
    {
        Identity who;
        who.guid = {1u, 2u, 3u, 4u};
        who.name = "A";  // the shortest string that is written at all
        const auto bunch = CharacterInfoCodec::identity(who);
        assert(bunch.bit_pos() == 209 + 8 + 32 + 8 + 8);  // 265
        auto in = over(bunch);
        assert(in.bits(1) == 0);
        for (uint32_t word = 0; word < 4; ++word) {
            assert(in.sip() == 3 + word);
            assert(in.bits(32) == who.guid[word]);
        }
        assert(in.sip() == CharacterInfoCodec::kCharacterName);
        assert(in.fstring() == "A");
        // No 9: the next handle is 12.
        assert(in.sip() == CharacterInfoCodec::kServerId && in.bits(32) == 0u);
        assert(in.sip() == 0 && in.at == bunch.bit_pos());
    }

    // ── an empty name is skipped, not written as a zero-length string ─────
    {
        Identity who;
        who.guid = {1u, 2u, 3u, 4u};
        who.name = "";
        who.owner_name = "";
        const auto bunch = CharacterInfoCodec::identity(who);
        assert(bunch.bit_pos() == 209);
        auto in = over(bunch);
        assert(in.bits(1) == 0);
        for (uint32_t word = 0; word < 4; ++word) {
            assert(in.sip() == 3 + word);
            assert(in.bits(32) == who.guid[word]);
        }
        assert(in.sip() == 12);  // neither 8 nor 9
        assert(in.bits(32) == 0u);
        assert(in.sip() == 0 && in.at == bunch.bit_pos());
    }

    // ── the one thing a name changes is the name ──────────────────────────
    // Two names of the SAME length (4 characters each, so the counts match and
    // the streams must be the same size) with different characters.
    {
        Identity a, b;
        a.guid = b.guid = {0xDEADBEEFu, 0x0u, 0xFFFFFFFFu, 7u};
        a.server_id = b.server_id = 5;
        a.name = "Otso";
        b.name = "Zeus";
        const auto first = CharacterInfoCodec::identity(a);
        const auto second = CharacterInfoCodec::identity(b);
        assert(first.bit_pos() == second.bit_pos());
        assert(first.bit_pos() == 209 + 8 + 32 + 4 * 8 + 8);  // 289
        bool differs = false;
        for (size_t bit = 0; bit < first.bit_pos(); ++bit) {
            const int x = (first.data()[bit / 8] >> (bit % 8)) & 1;
            const int y = (second.data()[bit / 8] >> (bit % 8)) & 1;
            if (x != y) differs = true;
        }
        assert(differs);

        // Only the name's four character bytes differ: same handles, same
        // GUID, same server id, and the trailing 0 terminator in both.
        auto ra = over(first);
        auto rb = over(second);
        assert(ra.bits(1) == 0 && rb.bits(1) == 0);
        for (uint32_t word = 0; word < 4; ++word) {
            assert(ra.sip() == rb.sip());
            assert(ra.bits(32) == rb.bits(32));
        }
        assert(ra.sip() == CharacterInfoCodec::kCharacterName);
        assert(rb.sip() == CharacterInfoCodec::kCharacterName);
        assert(ra.fstring() == "Otso");
        assert(rb.fstring() == "Zeus");
        assert(ra.sip() == CharacterInfoCodec::kServerId && rb.sip() == CharacterInfoCodec::kServerId);
        assert(ra.bits(32) == 5u && rb.bits(32) == 5u);
        assert(ra.sip() == 0 && rb.sip() == 0);
        assert(ra.at == first.bit_pos() && rb.at == second.bit_pos());
    }

    // One character more in the name, one more byte on the wire: the length of
    // an FString is size + 1 for its NUL, so each extra character is 8 bits.
    {
        Identity a, b;
        a.guid = b.guid = {1u, 2u, 3u, 4u};
        a.name = "Ot";
        b.name = "Oto";
        const auto short_name = CharacterInfoCodec::identity(a);
        const auto long_name = CharacterInfoCodec::identity(b);
        assert(long_name.bit_pos() == short_name.bit_pos() + 8);
        assert(short_name.bit_pos() == 209 + 8 + 32 + 2 * 8 + 8);  // 273
        assert(long_name.bit_pos() == 281);
    }

    // ── hide_nameplate: the N1 probe, handle 15 and nothing else ──────────
    for (int h = 0; h < 2; ++h) {
        const bool hide = (h != 0);
        const auto props = CharacterInfoCodec::hide_nameplate(hide);
        // 1 checksum bit + handle 15 (8) + the flag (1) + the terminator (8)
        assert(props.bit_pos() == 18);
        auto in = over(props);
        assert(in.bits(1) == 0);
        assert(in.sip() == CharacterInfoCodec::kHideNameplate);
        assert(in.bits(1) == (hide ? 1u : 0u));
        assert(in.sip() == 0);
        assert(in.at == props.bit_pos());
    }
    {
        // The flag is the only bit that differs between the two.
        const auto yes = CharacterInfoCodec::hide_nameplate(true);
        const auto no = CharacterInfoCodec::hide_nameplate(false);
        assert(yes.bit_pos() == no.bit_pos());
        const size_t at = yes.bit_pos() - 9;  // the flag sits at bit 9
        assert(((yes.data()[at / 8] >> (at % 8)) & 1) == 1);
        assert(((no.data()[at / 8] >> (at % 8)) & 1) == 0);
    }

    // ── block: a subobject's rep-layout header, then the payload verbatim ─
    {
        const FIntrepidNetworkGUID component{0x3000008ULL, 60, 9};
        for (int h = 0; h < 2; ++h) {
            const bool hide = (h != 0);
            const auto props = CharacterInfoCodec::hide_nameplate(hide);
            const auto block = CharacterInfoCodec::block(component, props);
            // 2 flags + 128-bit GUID + the stably-named bit + a 1-byte length
            // + the payload.
            assert(block.bit_pos() == 2 + 128 + 1 + 8 + props.bit_pos());
            assert(block.bit_pos() == 157);

            auto in = over(block);
            assert(in.bits(1) == 1);  // a rep layout stream
            assert(in.bits(1) == 0);  // addressed to a subobject, not the actor
            const FIntrepidNetworkGUID read = in.guid();
            assert(read.ObjectId == 0x3000008ULL);
            assert(read.ObjectId == component.ObjectId);
            assert(read.ServerId == 60u);
            assert(read.Randomizer == 9u);
            assert(in.bits(1) == 1);  // stably named
            const uint64_t length = in.sip();
            assert(length == props.bit_pos());
            assert(length == 18);
            const size_t payload_start = in.at;
            // The payload arrives bit for bit: the block copies the bits, it
            // does not re-encode them.
            for (size_t bit = 0; bit < props.bit_pos(); ++bit) {
                const int x = (block.data()[(payload_start + bit) / 8] >> ((payload_start + bit) % 8)) & 1;
                const int y = (props.data()[bit / 8] >> (bit % 8)) & 1;
                assert(x == y);
            }
            in.at += static_cast<size_t>(length);
            assert(in.at == block.bit_pos());
        }
    }

    // The GUID is written low half, high half, server id, randomizer.
    {
        const auto block = CharacterInfoCodec::block({0x0123456789ABCDEFULL, 0xAABBCCDDu, 0x11223344u},
                                                    CharacterInfoCodec::hide_nameplate(false));
        size_t at = 2;
        assert(ue5::read_bits(block.data(), block.byte_size(), at, 32) == 0x89ABCDEFu);
        assert(ue5::read_bits(block.data(), block.byte_size(), at, 32) == 0x01234567u);
        assert(ue5::read_bits(block.data(), block.byte_size(), at, 32) == 0xAABBCCDDu);
        assert(ue5::read_bits(block.data(), block.byte_size(), at, 32) == 0x11223344u);
        assert(at == 130);
    }

    // An all-zero component NetGUID still writes its 128 bits.
    {
        const auto block = CharacterInfoCodec::block(FIntrepidNetworkGUID{}, CharacterInfoCodec::hide_nameplate(true));
        assert(block.bit_pos() == 157);
        auto in = over(block);
        assert(in.bits(1) == 1 && in.bits(1) == 0);
        const FIntrepidNetworkGUID read = in.guid();
        assert(read.is_default());
        assert(read.ObjectId == 0u && read.ServerId == 0u && read.Randomizer == 0u);
        assert(in.bits(1) == 1 && in.sip() == 18);
    }

    // ── the length field's own edge: 127 bits fit one byte, 128 need two ──
    {
        BunchWriter narrow;
        narrow.write_bit(0);
        for (int i = 0; i < 15; ++i) narrow.write_uint8(0xA5u);
        narrow.write_bits(0, 6);
        assert(narrow.bit_pos() == 127);

        BunchWriter wide;
        wide.write_bit(0);
        for (int i = 0; i < 15; ++i) wide.write_uint8(0xA5u);
        wide.write_bits(0, 7);
        assert(wide.bit_pos() == 128);

        const auto small = CharacterInfoCodec::block({1, 2, 3}, narrow);
        const auto large = CharacterInfoCodec::block({1, 2, 3}, wide);
        assert(small.bit_pos() == 2 + 128 + 1 + 8 + 127);   // 266
        assert(large.bit_pos() == 2 + 128 + 1 + 16 + 128);  // 275
        {
            auto in = over(small);
            in.bits(2);
            in.guid();
            assert(in.bits(1) == 1);
            assert(in.sip() == 127);
            assert(in.at + 127 == small.bit_pos());
        }
        {
            auto in = over(large);
            in.bits(2);
            in.guid();
            assert(in.bits(1) == 1);
            assert(in.sip() == 128);
            assert(in.at + 128 == large.bit_pos());
        }
    }

    // An empty payload: the length field still carries its one zero byte.
    {
        BunchWriter none;
        assert(none.bit_pos() == 0);
        const auto block = CharacterInfoCodec::block({9, 8, 7}, none);
        assert(block.bit_pos() == 2 + 128 + 1 + 8);
        auto in = over(block);
        assert(in.bits(1) == 1 && in.bits(1) == 0);
        const FIntrepidNetworkGUID read = in.guid();
        assert(read.ObjectId == 9u && read.ServerId == 8u && read.Randomizer == 7u);
        assert(in.bits(1) == 1 && in.sip() == 0);
        assert(in.at == block.bit_pos());
    }

    // identity() twice with the same values gives the same bits.
    {
        Identity who;
        who.guid = {5u, 6u, 7u, 8u};
        who.name = "Otso";
        who.owner_name = "Otso";
        who.server_id = 36;
        const auto first = CharacterInfoCodec::identity(who);
        const auto second = CharacterInfoCodec::identity(who);
        assert(first.bit_pos() == second.bit_pos());
        for (size_t bit = 0; bit < first.bit_pos(); ++bit) {
            assert(((first.data()[bit / 8] >> (bit % 8)) & 1) ==
                   ((second.data()[bit / 8] >> (bit % 8)) & 1));
        }
    }

    // ── hide_nameplate_and_targeted: handles 15 + 16 together ─────────────
    for (int h = 0; h < 2; ++h) {
        const bool hide = (h != 0);
        const auto props = CharacterInfoCodec::hide_nameplate_and_targeted(hide);
        // 1 checksum bit + handle 15 (8) + flag (1) + handle 16 (8) + flag (1) + terminator (8) = 27
        assert(props.bit_pos() == 27);
        auto in = over(props);
        assert(in.bits(1) == 0);
        assert(in.sip() == CharacterInfoCodec::kHideNameplate);
        assert(in.bits(1) == (hide ? 1u : 0u));
        assert(in.sip() == CharacterInfoCodec::kHideNameplateWhenTargeted);
        assert(in.bits(1) == (hide ? 1u : 0u));
        assert(in.sip() == 0);
        assert(in.at == props.bit_pos());
    }

    std::cout << "character info: identity 209 bits bare, 289 with an owner, "
              << "465 with a name; hide_nameplate 18 bits; block 157 bits\n";
    return 0;
}
