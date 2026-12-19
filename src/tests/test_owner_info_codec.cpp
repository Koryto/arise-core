// OwnerInfoCodec writes UOwnerInfoComponent's three replicated leaves (MemberStatus
// handle 8, WeaponSkillLineId handles 63/64/65, ResourceContainers handle 66) as
// RepLayout property streams and wraps each in a stably named subobject block:
// every handle, width, bit offset and block length is traced against the writer
// the stream is built from, and the ResourceContainers stream against the retail
// capture cited in docs/resource-bag-wire.md.
#include "protocol/emit/owner_info_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <stdexcept>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::OwnerInfoCodec;
using aoc::protocol::emit::read_intrepid_guid;
// The two nested types are aliases, not using-declarations: naming a class
// member with `using C::T;` outside a class is ill-formed.
using MemberStatus = OwnerInfoCodec::MemberStatus;
using ResourceContainers = OwnerInfoCodec::ResourceContainers;

// One bit of a written stream, straight out of the writer's buffer.
static int bit_at(const uint8_t* data, size_t i) { return (data[i >> 3] >> (i & 7)) & 1; }

// A length the decoders may use: the writer's own buffer, never past its end.
static size_t safe_len(const BunchWriter& w) { return w.bytes().size(); }

template <class F>
static void rejects(F f) {
    bool threw = false;
    try {
        f();
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);
}

int main() {
    // ---- the constants the live RepLayout hands the client ----
    // docs/gm-mode.md: "the live RepLayout of the running client gives it
    // handle 8" for MemberStatus.
    assert(OwnerInfoCodec::kMemberStatus == 8);
    // docs/resource-bag-wire.md: the capture carries ResourceContainers as
    // "[SIP 66][u16 3][SIP 1][128-bit component GUID][SIP 0]".
    assert(OwnerInfoCodec::kResourceContainers == 66);
    // The three flattened FWeaponSkillLinesId leaves sit immediately before 66.
    assert(OwnerInfoCodec::kWeaponSkillLineGuid == 63);
    assert(OwnerInfoCodec::kWeaponSkillLineType == 64);
    assert(OwnerInfoCodec::kWeaponSkillLineName == 65);
    assert(OwnerInfoCodec::kWeaponSkillLineType == OwnerInfoCodec::kWeaponSkillLineGuid + 1);
    assert(OwnerInfoCodec::kWeaponSkillLineName == OwnerInfoCodec::kWeaponSkillLineType + 1);
    assert(OwnerInfoCodec::kResourceContainers == OwnerInfoCodec::kWeaponSkillLineName + 1);
    // EEquipSlot ResourceBag_0..2: the array has exactly three slots.
    assert(OwnerInfoCodec::kResourceBagSlots == 3);
    assert(ResourceContainers().size() == OwnerInfoCodec::kResourceBagSlots);
    // EMemberStatus { Member = 0, GM = 1, Admin = 2 } (docs/gm-mode.md).
    assert(static_cast<int>(MemberStatus::Member) == 0);
    assert(static_cast<int>(MemberStatus::Gm) == 1);
    assert(static_cast<int>(MemberStatus::Admin) == 2);
    // FEnumProperty::NetSerializeItem (client protocol-ref) writes
    // min(ElementSize * 8, CeilLogTwo(GetMaxEnumValue() + 1)) bits, and
    // EMemberStatus_MAX is 4, so CeilLogTwo(5) = 3 -- not the 2 that
    // CeilLogTwo(4) suggests (docs/gm-mode.md, "The enum width rule,
    // corrected").  The +1 only bites when the maximum is a power of two.
    assert(OwnerInfoCodec::kMemberStatusBits == 3);

    // ---- ResourceContainers: [0][SIP 66][u16 3][per written element: SIP
    // index+1, 128-bit GUID][SIP 0][SIP 0] ----
    // Nothing worn: the array length is still written and both elements are
    // left out, so the stream is the 41-bit envelope alone.
    {
        const auto none = OwnerInfoCodec::resource_containers_properties(ResourceContainers{});
        assert(none.bit_pos() == 1 + 8 + 16 + 8 + 8);
        const auto* d = none.data();
        const size_t L = safe_len(none);
        size_t p = 0;
        assert(ue5::read_bits(d, L, p, 1) == 0);   // checksums disabled
        assert(ue5::read_sip(d, L, p) == 66);      // one-byte SIP: 66 < 128
        assert(ue5::read_bits(d, L, p, 8) == 3);   // u16, low byte first
        assert(ue5::read_bits(d, L, p, 8) == 0);   // ... then a zero high byte
        assert(ue5::read_sip(d, L, p) == 0);       // no elements follow
        assert(ue5::read_sip(d, L, p) == 0);       // end of the stream
        assert(p == none.bit_pos());
        // Those fields put concrete bytes on the wire.  SIP 66 encodes as
        // (66 << 1) = 0x84 = 1000_0100 and starts one bit in, so its value bit
        // 2 lands on stream bit 3 and its value bit 7 on stream bit 8: byte 0 is
        // 0000_1000.  The u16's low byte 3 lands on stream bits 9 and 10, i.e.
        // byte 1 bits 1 and 2, under the SIP's top bit at byte 1 bit 0.
        assert(none.data()[0] == 0x08);
        assert(none.data()[1] == 0x07);
        assert(none.data()[2] == 0x00);   // the u16's zero high byte
        assert(none.data()[3] == 0x00);
        assert(none.data()[4] == 0x00);
        assert(none.data()[5] == 0x00);
    }

    // One worn bag in slot 0: the element costs SIP(1) plus the 128-bit GUID,
    // and the 176 bits after the leading 0 are the retail property stream.
    {
        const auto one = OwnerInfoCodec::resource_containers_properties({10341556, std::nullopt, std::nullopt});
        assert(one.bit_pos() == 1 + 8 + 16 + 8 + 128 + 8 + 8);
        const auto* d = one.data();
        const size_t L = safe_len(one);
        size_t p = 0;
        assert(ue5::read_bits(d, L, p, 1) == 0);
        assert(ue5::read_sip(d, L, p) == OwnerInfoCodec::kResourceContainers);
        assert(ue5::read_bits(d, L, p, 16) == OwnerInfoCodec::kResourceBagSlots);
        assert(ue5::read_sip(d, L, p) == 1);        // slot 0 -> index + 1
        const auto g = read_intrepid_guid(d, L, p);
        assert(g.ObjectId == 10341556ULL);
        assert(g.ServerId == 0);
        assert(g.Randomizer == 0);
        assert(g.is_valid());
        assert(!g.is_default());
        // 10341556 == 0x9DCCB4, so the GUID's low dword is B4 CC 9D 00 and its
        // high dword is zero: the halves in the order client_routine reads them.
        assert(ue5::read_bits_at(d, L, 1 + 8 + 16 + 8, 32) == 0x009DCCB4u);
        assert(ue5::read_bits_at(d, L, 1 + 8 + 16 + 8 + 32, 32) == 0);
        assert(ue5::read_bits_at(d, L, 1 + 8 + 16 + 8 + 64, 8) == 0);   // ServerId
        assert(ue5::read_bits_at(d, L, 1 + 8 + 16 + 8 + 96, 8) == 0);   // Randomizer
        assert(ue5::read_sip(d, L, p) == 0);
        assert(ue5::read_sip(d, L, p) == 0);
        assert(p == one.bit_pos());
        // The stream is the retail OwnerInfo capture bit for bit, except for the
        // component's ServerId and Randomizer, which retail carries as 60 and
        // 1860730596 where the codec leaves them zero (docs/resource-bag-wire.md
        // gives the retail GUID as 10341556/60/...; the creation block of
        // resource_storage_replication_codec.h leaves the same two dwords zero).
        static const uint8_t retail[] = {
            0x84, 0x03, 0x00, 0x02, 0xb4, 0xcc, 0x9d, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x3c, 0x00, 0x00, 0x00,
            0xe4, 0x7e, 0xe8, 0x6e, 0x00,
        };
        // 21 bytes = 168 bits: SIP 66, u16 3, SIP 1, the 128-bit GUID, then the
        // trailing terminator.  Its first 96 bits are the handle, the count, the
        // element index and the component's object id, and those are the only
        // bits this codec reproduces verbatim -- our 177th bit is the leading 0
        // the capture window does not carry, so retail bit i is our bit i + 1.
        for (size_t i = 0; i < 96; ++i)
            assert(bit_at(d, i + 1) == ((retail[i >> 3] >> (i & 7)) & 1));
        // The capture's 168 bits stop after the first terminator SIP, whose eight
        // bits are retail bits 160..167 -- stream bits 161..168.  The capture
        // array holds no further byte, so the loop stops at 168.
        for (size_t i = 160; i < 168; ++i)
            assert(bit_at(d, i + 1) == ((retail[i >> 3] >> (i & 7)) & 1));
    }

    // The element's SIP index is the slot plus one, so the same bag in another
    // slot lands at another place in the stream.
    {
        const auto slot1 = OwnerInfoCodec::resource_containers_properties({std::nullopt, 10341556, std::nullopt});
        const auto slot2 = OwnerInfoCodec::resource_containers_properties({std::nullopt, std::nullopt, 10341556});
        assert(slot1.bit_pos() == 177);
        assert(slot2.bit_pos() == 177);
        assert(ue5::read_bits_at(slot1.data(), safe_len(slot1), 1 + 8 + 16, 8) == 0x04);  // SIP 2
        assert(ue5::read_bits_at(slot2.data(), safe_len(slot2), 1 + 8 + 16, 8) == 0x06);  // SIP 3
        assert(std::memcmp(slot1.data(), slot2.data(), slot1.byte_size()) != 0);
    }

    // All three bags worn: three elements in slot order, 136 bits each.
    {
        const auto all = OwnerInfoCodec::resource_containers_properties({7, 8, 9});
        assert(all.bit_pos() == 1 + 8 + 16 + 3 * (8 + 128) + 8 + 8);
        const auto* d = all.data();
        const size_t L = safe_len(all);
        size_t p = 1 + 8 + 16;
        for (size_t i = 0; i < OwnerInfoCodec::kResourceBagSlots; ++i) {
            assert(ue5::read_sip(d, L, p) == i + 1);
            const auto g = read_intrepid_guid(d, L, p);
            assert(g.ObjectId == 7 + i);
            assert(g.ServerId == 0);
            assert(g.Randomizer == 0);
        }
        assert(ue5::read_sip(d, L, p) == 0);
        assert(ue5::read_sip(d, L, p) == 0);
        assert(p == all.bit_pos());
        // A GUID wider than 32 bits keeps its halves in low-dword-first order.
        const auto wide = OwnerInfoCodec::resource_containers_properties(
            {0x0000000100000010ULL, std::nullopt, std::nullopt});
        const size_t wlen = safe_len(wide);
        size_t w = 1 + 8 + 16 + 8;
        assert(read_intrepid_guid(wide.data(), wlen, w).ObjectId == 0x0000000100000010ULL);
        assert(ue5::read_bits_at(wide.data(), wlen, 1 + 8 + 16 + 8, 32) == 0x00000010u);
        assert(ue5::read_bits_at(wide.data(), wlen, 1 + 8 + 16 + 8 + 32, 32) == 1u);
    }

    // A bag taken off is an engaged element of 0 -- a null object reference, an
    // all-zero GUID -- which is a different stream from a slot left untouched.
    // Slot 0 is cleared and slot 1 still holds a component, so the null
    // reference is the *first* element, at bits 33..160.
    {
        ResourceContainers cleared;
        cleared[0] = std::optional<uint64_t>{0};
        cleared[1] = 4242;
        const auto c = OwnerInfoCodec::resource_containers_properties(cleared);
        assert(c.bit_pos() == 1 + 8 + 16 + 2 * (8 + 128) + 8 + 8);
        const auto* d = c.data();
        const size_t L = safe_len(c);
        size_t p = 1 + 8 + 16;
        assert(ue5::read_sip(d, L, p) == 1);
        const auto null_ref = read_intrepid_guid(d, L, p);
        assert(null_ref.ObjectId == 0);
        assert(null_ref.ServerId == 0);
        assert(null_ref.Randomizer == 0);
        assert(null_ref.is_default());
        assert(!null_ref.is_valid());
        assert(ue5::read_sip(d, L, p) == 2);
        const auto kept = read_intrepid_guid(d, L, p);
        assert(kept.ObjectId == 4242);
        assert(kept.is_valid());
        assert(!kept.is_default());
        assert(ue5::read_sip(d, L, p) == 0);
        assert(ue5::read_sip(d, L, p) == 0);
        assert(p == c.bit_pos());
        // The cleared reference really is 128 zero bits on the wire, starting
        // after the first element's SIP: 1 + 8 + 16 + 8.
        for (size_t i = 0; i < 128; ++i)
            assert(bit_at(d, 1 + 8 + 16 + 8 + i) == 0);
        // A slot left out is not the same stream as a slot cleared to 0.
        const ResourceContainers untouched{4242, std::nullopt, std::nullopt};
        assert(OwnerInfoCodec::resource_containers_properties(untouched).bit_pos() == 177);
    }

    // An lvalue array and a temporary holding the same slots encode identically.
    {
        ResourceContainers named;
        named[2] = 4242;
        const auto a = OwnerInfoCodec::resource_containers_properties(named);
        const auto b = OwnerInfoCodec::resource_containers_properties(ResourceContainers{std::nullopt, std::nullopt, 4242});
        assert(a.bit_pos() == b.bit_pos());
        assert(std::memcmp(a.data(), b.data(), a.byte_size()) == 0);
    }

    // ---- MemberStatus: [0][SIP 8][3 bits][SIP 0] ----
    {
        const auto gm = OwnerInfoCodec::member_status_properties(MemberStatus::Gm);
        assert(gm.bit_pos() == 1 + 8 + OwnerInfoCodec::kMemberStatusBits + 8);
        const auto* d = gm.data();
        const size_t L = safe_len(gm);
        size_t p = 0;
        assert(ue5::read_bits(d, L, p, 1) == 0);
        assert(ue5::read_sip(d, L, p) == OwnerInfoCodec::kMemberStatus);
        assert(ue5::read_bits(d, L, p, OwnerInfoCodec::kMemberStatusBits) == 1);
        assert(ue5::read_sip(d, L, p) == 0);
        assert(p == gm.bit_pos());
    }
    // Every three-bit value survives the field, and there is no fourth bit: a
    // raw 8 truncates to 0 rather than gaining room.  Values 4..7 are exactly
    // what CeilLogTwo(GetMaxEnumValue() + 1) buys over CeilLogTwo(GetMaxEnumValue()).
    for (uint8_t v = 0; v < 8; ++v) {
        const auto s = OwnerInfoCodec::member_status_properties(static_cast<MemberStatus>(v));
        assert(s.bit_pos() == 20);
        const auto* d = s.data();
        const size_t L = safe_len(s);
        size_t p = 1;
        assert(ue5::read_sip(d, L, p) == OwnerInfoCodec::kMemberStatus);
        assert(ue5::read_bits(d, L, p, OwnerInfoCodec::kMemberStatusBits) == v);
        assert(ue5::read_sip(d, L, p) == 0);
        assert(p == s.bit_pos());
    }
    {
        const auto over = OwnerInfoCodec::member_status_properties(static_cast<MemberStatus>(8));
        assert(over.bit_pos() == 20);
        size_t p = 1;
        assert(ue5::read_sip(over.data(), safe_len(over), p) == 8);
        assert(ue5::read_bits(over.data(), safe_len(over), p, 3) == 0);
    }
    // The enumerators are distinguishable on the wire and nothing else moves.
    {
        const auto member = OwnerInfoCodec::member_status_properties(MemberStatus::Member);
        const auto admin = OwnerInfoCodec::member_status_properties(MemberStatus::Admin);
        assert(member.bit_pos() == admin.bit_pos());
        assert(std::memcmp(member.data(), admin.data(), member.byte_size()) != 0);
    }

    // ---- WeaponSkillLineId: [0][SIP 63][u64][SIP 64][u64][SIP 65][1][SIP 0][SIP 0] ----
    {
        const auto weapon =
            OwnerInfoCodec::weapon_skill_line_properties(0x5429e52ea2242493ULL, 7711002412429888222ULL);
        assert(weapon.bit_pos() == 1 + 8 + 64 + 8 + 64 + 8 + 1 + 8 + 8);
        const auto* d = weapon.data();
        const size_t L = safe_len(weapon);
        size_t p = 0;
        assert(ue5::read_bits(d, L, p, 1) == 0);
        assert(ue5::read_sip(d, L, p) == OwnerInfoCodec::kWeaponSkillLineGuid);
        assert(ue5::read_bits(d, L, p, 64) == 0x5429e52ea2242493ULL);
        assert(ue5::read_sip(d, L, p) == OwnerInfoCodec::kWeaponSkillLineType);
        assert(ue5::read_bits(d, L, p, 64) == 7711002412429888222ULL);
        assert(ue5::read_sip(d, L, p) == OwnerInfoCodec::kWeaponSkillLineName);
        assert(ue5::read_bits(d, L, p, 1) == 1);   // FName, not a hardcoded name
        assert(ue5::read_sip(d, L, p) == 0);       // NAME_None
        assert(ue5::read_sip(d, L, p) == 0);       // end of the stream
        assert(p == weapon.bit_pos());
        // Each design id keeps its own place: the record at bit 9, the type at
        // 81, and the NAME_None pair 9 bits wide at 153.
        assert(ue5::read_bits_at(d, L, 1 + 8, 64) == 0x5429e52ea2242493ULL);
        assert(ue5::read_bits_at(d, L, 1 + 8 + 64 + 8, 64) == 7711002412429888222ULL);
        assert(ue5::read_bits_at(d, L, 1 + 8 + 64 + 8 + 64 + 8, 1) == 1);
        assert(ue5::read_bits_at(d, L, 1 + 8 + 64 + 8 + 64 + 8 + 1, 8) == 0);
    }
    // The empty skill line the server sends before the real one: both design ids
    // are zero, but the three handles are still written, so 170 bits remain.
    {
        const auto empty = OwnerInfoCodec::weapon_skill_line_properties(0, 0);
        assert(empty.bit_pos() == 170);
        const auto* d = empty.data();
        const size_t L = safe_len(empty);
        size_t p = 1;
        assert(ue5::read_sip(d, L, p) == 63);
        assert(ue5::read_bits(d, L, p, 64) == 0);
        assert(ue5::read_sip(d, L, p) == 64);
        assert(ue5::read_bits(d, L, p, 64) == 0);
        assert(ue5::read_sip(d, L, p) == 65);
        assert(ue5::read_bits(d, L, p, 1) == 1);
        assert(ue5::read_sip(d, L, p) == 0);
        assert(ue5::read_sip(d, L, p) == 0);
        assert(p == empty.bit_pos());
    }

    // ---- the stably named subobject block around each stream ----
    // [1 rep layout][0 subobject][128-bit GUID][1 stably named][SIP payload
    // bits][payload]: a fixed 131-bit header, then the payload-length SIP.
    {
        const auto props = OwnerInfoCodec::member_status_properties(MemberStatus::Gm);
        const auto block = OwnerInfoCodec::member_status_block(0x1000019, MemberStatus::Gm);
        assert(props.bit_pos() == 20);
        // 20 payload bits fit one SIP byte.
        assert(block.bit_pos() == 2 + 128 + 1 + 8 + props.bit_pos());
        const auto* d = block.data();
        const size_t L = safe_len(block);
        size_t p = 0;
        assert(ue5::read_bits(d, L, p, 1) == 1);   // a rep layout
        assert(ue5::read_bits(d, L, p, 1) == 0);   // addressed to a subobject
        const auto g = read_intrepid_guid(d, L, p);
        assert(g.ObjectId == 0x1000019);           // the low dword, low 32 bits
        assert(g.ServerId == 0);
        assert(g.Randomizer == 0);
        assert(ue5::read_bits_at(d, L, 2, 32) == 0x01000019u);
        assert(ue5::read_bits_at(d, L, 34, 32) == 0);
        assert(p == 130);
        assert(ue5::read_bits(d, L, p, 1) == 1);   // stably named
        assert(ue5::read_sip(d, L, p) == props.bit_pos());
        const size_t start = p;
        assert(start + props.bit_pos() == block.bit_pos());
        for (size_t i = 0; i < props.bit_pos(); ++i)
            assert(bit_at(d, start + i) == bit_at(props.data(), i));
    }
    // The two streams whose payload crosses 128 bits take a two-byte SIP, and the
    // 41-bit one sits on the other side of that edge.
    {
        const auto props = OwnerInfoCodec::resource_containers_properties({10341556, std::nullopt, std::nullopt});
        const auto block = OwnerInfoCodec::resource_containers_block(0x1000019, {10341556, std::nullopt, std::nullopt});
        assert(props.bit_pos() == 177);
        assert(block.bit_pos() == 2 + 128 + 1 + 16 + props.bit_pos());
        size_t p = 2 + 128 + 1;
        assert(ue5::read_sip(block.data(), safe_len(block), p) == 177);
        assert(p + 177 == block.bit_pos());

        const auto empty_props = OwnerInfoCodec::resource_containers_properties(ResourceContainers{});
        const auto empty_block = OwnerInfoCodec::resource_containers_block(0x1000019, ResourceContainers{});
        assert(empty_props.bit_pos() == 41);
        assert(empty_block.bit_pos() == 2 + 128 + 1 + 8 + empty_props.bit_pos());
        size_t q = 2 + 128 + 1;
        assert(ue5::read_sip(empty_block.data(), safe_len(empty_block), q) == 41);
        assert(q + 41 == empty_block.bit_pos());

        const auto wprops =
            OwnerInfoCodec::weapon_skill_line_properties(0x5429e52ea2242493ULL, 7711002412429888222ULL);
        const auto wblock = OwnerInfoCodec::weapon_skill_line_block(
            0x1000019, 0x5429e52ea2242493ULL, 7711002412429888222ULL);
        assert(wprops.bit_pos() == 170);
        assert(wblock.bit_pos() == 2 + 128 + 1 + 16 + wprops.bit_pos());
        const auto* wd = wblock.data();
        const size_t WL = safe_len(wblock);
        size_t r = 0;
        assert(ue5::read_bits(wd, WL, r, 1) == 1);
        assert(ue5::read_bits(wd, WL, r, 1) == 0);
        assert(read_intrepid_guid(wd, WL, r).ObjectId == 0x1000019);
        assert(ue5::read_bits(wd, WL, r, 1) == 1);   // stably named
        assert(ue5::read_sip(wd, WL, r) == wprops.bit_pos());
        const size_t wstart = r;
        assert(wstart + wprops.bit_pos() == wblock.bit_pos());
        for (size_t i = 0; i < wprops.bit_pos(); ++i)
            assert(bit_at(wd, wstart + i) == bit_at(wprops.data(), i));
    }
    // The block's GUID is the component's own, in the low 64 bits of the 128.
    {
        for (const uint64_t guid : {uint64_t{1}, uint64_t{0x0000000100000010ULL},
                                    uint64_t{0xFFFFFFFFFFFFFFFFULL}}) {
            const auto block = OwnerInfoCodec::member_status_block(guid, MemberStatus::Member);
            size_t p = 2;
            const auto g = read_intrepid_guid(block.data(), safe_len(block), p);
            assert(g.ObjectId == guid);
            assert(g.ServerId == 0);
            assert(g.Randomizer == 0);
            assert(p == 130);
        }
    }
    // A zero GUID is the one rejected input; 1 is the first value inside the set.
    {
        rejects([] { (void)OwnerInfoCodec::member_status_block(0, MemberStatus::Gm); });
        rejects([] { (void)OwnerInfoCodec::resource_containers_block(0, {1, std::nullopt, std::nullopt}); });
        rejects([] { (void)OwnerInfoCodec::weapon_skill_line_block(0, 1, 2); });
        const auto one = OwnerInfoCodec::member_status_block(1, MemberStatus::Gm);
        assert(one.bit_pos() == 2 + 128 + 1 + 8 + 20);
        size_t p = 2;
        assert(read_intrepid_guid(one.data(), safe_len(one), p).ObjectId == 1);
    }
    // The same input always produces the same bytes; moving a bag to another
    // slot or changing its component is visible in the block too.
    {
        const auto a = OwnerInfoCodec::resource_containers_block(0x1000019, {11, std::nullopt, std::nullopt});
        const auto b = OwnerInfoCodec::resource_containers_block(0x1000019, {11, std::nullopt, std::nullopt});
        const auto c = OwnerInfoCodec::resource_containers_block(0x1000019, {std::nullopt, 11, std::nullopt});
        const auto d = OwnerInfoCodec::resource_containers_block(0x1000019, {12, std::nullopt, std::nullopt});
        assert(a.bit_pos() == b.bit_pos());
        assert(std::memcmp(a.data(), b.data(), a.byte_size()) == 0);
        assert(std::memcmp(a.data(), c.data(), a.byte_size()) != 0);
        assert(std::memcmp(a.data(), d.data(), a.byte_size()) != 0);
    }

    // ---- FreeholdResourceWarehouse, handle 67: h69's array shape, written before h69 ----
    // The handle number is the shipping client's own registration (design generator handles: 66 ResourceContainers,
    // 67 FreeholdResourceWarehouse, 68 FreeholdCrateWarehouse, 69 NodeResource). INFERRED: that its elements are written in h69's
    // shape, [SIP 67][u16 size]{[SIP index + 1][guid128]}*[SIP 0]; no capture carries h67, so it is held against h69's own stream.
    {
        assert(OwnerInfoCodec::kFreeholdResourceWarehouse == 67);
        assert(OwnerInfoCodec::kFreeholdResourceWarehouse == OwnerInfoCodec::kResourceContainers + 1);
        assert(OwnerInfoCodec::kFreeholdResourceWarehouse < OwnerInfoCodec::kNodeResourceWarehouse);
        const aoc::protocol::emit::FIntrepidNetworkGUID tab{0x1e3400, 0, 0};
        OwnerInfoCodec::WarehouseContainers freehold, node;
        freehold.freehold_resource = OwnerInfoCodec::ContainerList{1, {{1, tab}}};
        node.resource = OwnerInfoCodec::ContainerList{1, {{1, tab}}};
        const auto at67 = OwnerInfoCodec::warehouse_properties(freehold);
        const auto at69 = OwnerInfoCodec::warehouse_properties(node);
        assert(at67.bit_pos() == 1 + 8 + 16 + 8 + 128 + 8 + 8);
        {
            const auto* d = at67.data();
            const size_t L = safe_len(at67);
            size_t p = 0;
            assert(ue5::read_bits(d, L, p, 1) == 0);
            assert(ue5::read_sip(d, L, p) == 67);
            assert(ue5::read_bits(d, L, p, 16) == 1);   // the array's size
            assert(ue5::read_sip(d, L, p) == 1);        // slot 0 -> index + 1
            assert(read_intrepid_guid(d, L, p).ObjectId == 0x1e3400);
            assert(ue5::read_sip(d, L, p) == 0);        // the end of the array
            assert(ue5::read_sip(d, L, p) == 0);        // the end of the stream
            assert(p == at67.bit_pos());
        }
        // Next to h69's stream of the same list, only the handle's SIP (bits 1..8) differs.
        assert(at67.bit_pos() == at69.bit_pos());
        for (size_t i = 0; i < at67.bit_pos(); ++i)
            if (i < 1 || i >= 9) assert(bit_at(at67.data(), i) == bit_at(at69.data(), i));
        assert(ue5::read_bits_at(at69.data(), safe_len(at69), 1, 8) != ue5::read_bits_at(at67.data(), safe_len(at67), 1, 8));

        // Handles go out in ascending order, so a window that fills 67, 69, 70 and 71 writes them in that order.
        OwnerInfoCodec::WarehouseContainers every;
        every.freehold_resource = OwnerInfoCodec::ContainerList{1, {{1, tab}}};
        every.resource = OwnerInfoCodec::ContainerList{1, {{1, tab}}};
        every.crates = OwnerInfoCodec::ContainerList{};
        every.items = OwnerInfoCodec::ContainerList{1, {{1, tab}}};
        const auto order = OwnerInfoCodec::warehouse_properties(every);
        const auto* d = order.data();
        const size_t L = safe_len(order);
        size_t p = 0;
        assert(ue5::read_bits(d, L, p, 1) == 0);
        for (const uint32_t handle : {67u, 69u, 70u, 71u}) {
            assert(ue5::read_sip(d, L, p) == handle);
            const auto size = ue5::read_bits(d, L, p, 16);
            for (uint64_t i = 0; i < size; ++i) {
                assert(ue5::read_sip(d, L, p) == i + 1);
                assert(read_intrepid_guid(d, L, p).ObjectId == 0x1e3400);
            }
            assert(ue5::read_sip(d, L, p) == 0);        // the end of the array
        }
        assert(ue5::read_sip(d, L, p) == 0);            // the end of the stream
        assert(p == order.bit_pos());
        // Without a freehold list the stream is the one it always was: nothing for 67 is written.
        every.freehold_resource.reset();
        const auto without = OwnerInfoCodec::warehouse_properties(every);
        assert(without.bit_pos() == order.bit_pos() - (8 + 16 + 8 + 128 + 8));
    }

    std::cout << "owner info: handle " << OwnerInfoCodec::kMemberStatus << " in "
              << OwnerInfoCodec::member_status_properties(MemberStatus::Gm).bit_pos()
              << " bits, handle " << OwnerInfoCodec::kResourceContainers << " in "
              << OwnerInfoCodec::resource_containers_properties({10341556, std::nullopt, std::nullopt}).bit_pos()
              << " bits, handle " << OwnerInfoCodec::kWeaponSkillLineGuid << " in "
              << OwnerInfoCodec::weapon_skill_line_properties(0x5429e52ea2242493ULL, 7711002412429888222ULL).bit_pos()
              << " bits\n";
    return 0;
}
