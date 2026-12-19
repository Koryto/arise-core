// The mount messages against retail's own bits (docs/mounts.md): the bar the
// summon fills, the interaction data a mount carries, the seat and the
// dismount.
//
// test_mount_link_codec.cpp and test_mount_open.cpp pin the builders the
// mount lifecycle in net/game_server/ sends; this file pins the ones that
// came with the other lifecycle (protocol/emit/mount_link_codec.h's header).
// Where one of those duplicates a builder of the first set, its case here
// also checks the two write the same bits, so the protocol observations it was
// pinned against goes on pinning the one that stays. The cases marked
// DUPLICATE go when their builder does.
#include "protocol/emit/actionbar_codec.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/mount_link_codec.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace aoc::protocol::emit;

namespace {
uint64_t bits_at(const BunchWriter& w, size_t from, int count) {
    uint64_t v = 0;
    for (int i = 0; i < count; ++i) {
        const size_t bit = from + static_cast<size_t>(i);
        v |= static_cast<uint64_t>((w.data()[bit >> 3] >> (bit & 7)) & 1) << i;
    }
    return v;
}
// A SerializeIntPacked read, as the writer wrote it.
uint64_t sip_at(const BunchWriter& w, size_t& pos) {
    uint64_t value = 0;
    for (int shift = 0;; shift += 7) {
        const auto byte = bits_at(w, pos, 8);
        pos += 8;
        value |= (byte >> 1) << shift;
        if (!(byte & 1)) break;
    }
    return value;
}
// Whether `w`'s bits from `from` on are exactly `expected`'s, and nothing
// after them.
bool same_bits(const BunchWriter& w, size_t from, const BunchWriter& expected) {
    if (w.bit_pos() != from + expected.bit_pos()) return false;
    for (size_t i = 0; i < expected.bit_pos(); ++i)
        if (bits_at(w, from + i, 1) != bits_at(expected, i, 1)) return false;
    return true;
}
}  // namespace

int main() {
    // ClientClearActionbarsForInstigators([Vehicle, Mount], Vehicle bar):
    // 29 bits, '05 00 a6 12' in mount_summon_raptor at 3.347.
    const auto clear = ActionbarCodec::clear_for_instigators(
        {ActionbarCodec::kInstigatorVehicle, ActionbarCodec::kInstigatorMount}, ActionbarCodec::kVehicleBar);
    assert(clear.bit_pos() == 29);
    const uint8_t retail_clear[] = {0x05, 0x00, 0xa6, 0x12};
    for (size_t i = 0; i < 29; ++i)
        assert(bits_at(clear, i, 1) == ((retail_clear[i >> 3] >> (i & 7)) & 1));

    // One slot of the mount bar is 513 bits, as retail's MountAbility_Sprint slot.
    ActionbarSlot sprint;
    sprint.bank = ActionbarCodec::kVehicleBar;
    sprint.use_type = 1;
    sprint.instigator = ActionbarCodec::kInstigatorMount;
    sprint.ability_id = 0x5429e6448d6619ddULL;
    assert(ActionbarCodec::slot_payload({sprint}).bit_pos() == 513);

    // The interaction data: a sub-object block, then handle 14 with four
    // elements and element 2's handles 66, 68, 73, 74, 77, then handle 15.
    // DUPLICATE: interaction_block goes with the lifecycle that calls it; the
    // retail length it is pinned to is checked against rider_interaction
    // below, which stays.
    const MountLinkCodec::Reference component{0x100005, 60, 0x1234};
    const MountLinkCodec::Reference anim{0xabcdef, 0, 0};
    const MountLinkCodec::Guid owner{0x353c75a8, 0x34f5a0f7, 0xd8fc391e, 0xb548e6d6};
    const auto block = MountLinkCodec::interaction_block(component, anim, 2, "MountSocket", owner);
    // Each state map is retail's 417 bits.
    const auto map = MountLinkCodec::zone_owner_map(2, owner);
    assert(map.bit_pos() == 417);
    // And it is the payload GuidBoolMapCodec frames for both of the
    // component's fast maps: field, length, then these 417 bits.
    for (const auto field : {GuidBoolMapCodec::kInteractVisibleStateMap, GuidBoolMapCodec::kInteractGameplayStateMap}) {
        const auto framed = GuidBoolMapCodec::write_guid_bool_map(field, GuidBoolMapCodec::kLiveArrayKey, 2, {owner});
        BunchWriter header;
        header.write_serialize_int(field, GuidBoolMapCodec::kFieldMax);
        header.write_sip(map.bit_pos());
        for (size_t i = 0; i < header.bit_pos(); ++i) assert(bits_at(framed, i, 1) == bits_at(header, i, 1));
        assert(same_bits(framed, header.bit_pos(), map));
    }
    size_t pos = 0;
    assert(bits_at(block, pos++, 1) == 1);                       // rep layout
    assert(bits_at(block, pos++, 1) == 0);                       // a sub-object
    assert(bits_at(block, pos, 64) == 0x100005); pos += 64;
    assert(bits_at(block, pos, 32) == 60); pos += 32;
    assert(bits_at(block, pos, 32) == 0x1234); pos += 32;
    assert(bits_at(block, pos++, 1) == 1);                       // stably named
    const auto payload = sip_at(block, pos);
    assert(pos + payload == block.bit_pos());
    // Retail's own InteractableComponent payload is 1994 bits (#206, bits
    // 10429..12423): the same handles, strings and state maps.
    std::cout << "interaction payload " << payload << " bits (retail 1994)" << std::endl;
    assert(payload == 1994);
    // The same payload, bit for bit, is what rider_interaction writes for
    // the rider's own zone with the owner to key it by -- the Mount_Interaction
    // point every mount class carries, socket and animation as above, held
    // items shown and the camera realigned (the defaults).
    {
        MountLinkCodec::RiderInteractionPoint rider;
        rider.guid = MountLinkCodec::kMountInteractionDefinition;
        rider.name = "Mount_Interaction";
        rider.socket = "MountSocket";
        rider.animation_class_object_id = anim.object_id;
        const auto stream = MountLinkCodec::rider_interaction(rider, owner);
        assert(stream.bit_pos() == 1994);
        assert(same_bits(block, pos, stream));
    }
    assert(bits_at(block, pos++, 1) == 0);                       // no checksum
    assert(sip_at(block, pos) == 14);
    assert(bits_at(block, pos, 16) == 4); pos += 16;
    assert(sip_at(block, pos) == 66);
    assert(bits_at(block, pos, 64) == 0x62e29ce95678ULL); pos += 64;
    assert(sip_at(block, pos) == 68);
    bool threw = false;
    try { MountLinkCodec::interaction_block(component, anim, 4, "MountSocket", owner); } catch (const std::exception&) { threw = true; }
    assert(threw);

    // Getting on: the seat names the mount's mesh and the zone; getting off
    // clears both, with the detachment transform last.
    // DUPLICATE: this seated_on overload and unseated go with the lifecycle
    // that calls them. The handle order below is this server's own layout,
    // not a retail block, so it has nothing to hand on:
    // test_mount_link_codec.cpp pins the seat and dismount that stay.
    const auto seat = MountLinkCodec::seated_on(0x100000, 60, 0x1234, "MountSocket", {0x100006, 60, 0x1234}, 2);
    const auto off = MountLinkCodec::unseated(1.0, 2.0, 3.0, 90.0, {0x200000, 60, 1}, {0x200002, 60, 2});
    assert(seat.bit_pos() > 0 && off.bit_pos() > 0);
    // Every handle the seat carries, in order, with nothing missing between
    // them. The offsets in the middle are the ones that matter most: a
    // rep-layout stream carries only what changed, so retail's own seat block
    // does not repeat them -- and taking them out here put the rider on the
    // mount at RelativeScale3D (0, 0, 0), which is a character nobody can see
    // (live, 2026-09-23).
    {
        size_t at = 0;
        assert(bits_at(seat, at++, 1) == 1);                     // rep layout
        assert(bits_at(seat, at++, 1) == 1);                     // the actor itself
        const auto bits = sip_at(seat, at);
        assert(at + bits == seat.bit_pos());
        assert(bits_at(seat, at++, 1) == 0);                     // no checksum
        for (const uint64_t handle : {8, 9, 10, 11, 12, 13, 14, 21, 22, 52, 62, 63}) {
            assert(sip_at(seat, at) == handle);
            switch (handle) {
            case 8: assert(bits_at(seat, at, 3) == 1); at += 3; break;   // ROLE_SimulatedProxy
            case 9: case 14: at += 128; break;                           // the mount, and its mesh
            case 10: case 11: {                                          // packed vectors
                const auto width = bits_at(seat, at, 7) & 0x3F;
                at += 7 + 3 * width;
                break;
            }
            case 12:                                                     // a compressed rotation
                for (int axis = 0; axis < 3; ++axis) at += bits_at(seat, at, 1) ? 17 : 1;
                break;
            case 13: {                                                   // FName "MountSocket"
                assert(bits_at(seat, at++, 1) == 0);                     // not a hardcoded EName
                const auto length = bits_at(seat, at, 32); at += 32;
                assert(length == sizeof("MountSocket"));                 // the NUL is counted
                at += 8 * length + 32;                                   // the bytes, then the number
                break;
            }
            case 21: case 22: assert(bits_at(seat, at, 64) == 0); at += 128; break;
            case 52: assert(bits_at(seat, at, 16) == 2); at += 16; break;
            default: assert(bits_at(seat, at, 1) == 1); at += 1; break;
            }
        }
        assert(sip_at(seat, at) == 0);
        assert(at == seat.bit_pos());
    }

    // Opening the ride input again when a rider gets off: retail's property
    // stream is 245 bits, its changed handles 220 of them, and it starts
    // '12 42 11' -- handle 9 (zone 2's Current), state 2, handle 10 (its
    // StateGuids) -- mount_unmounting_raptor 4.644.
    {
        const auto again = MountLinkCodec::interaction_state(component, 2,
                                                             MountLinkCodec::kIndividualInteractionOnly, owner);
        size_t at = 1 + 1 + 128 + 1;
        const auto bits = sip_at(again, at);
        assert(bits == 245);
        assert(bits_at(again, at++, 1) == 0);                    // no checksum
        assert(sip_at(again, at) == 15);                         // CurrentInputStates
        assert(bits_at(again, at, 16) == 4); at += 16;           // four inputs
        const uint8_t retail[] = {0x12, 0x42, 0x11};
        for (size_t i = 0; i < 24; ++i)
            assert(bits_at(again, at + i, 1) == ((retail[i >> 3] >> (i & 7)) & 1));
        assert(again.bit_pos() - at == 220);
    }

    // One of retail's own movement blocks, reproduced exactly.
    //
    // mount_dismiss_raptor 2.431, the first update of the Raptor running away
    // as it dissolves, decodes to a 213-bit property stream:
    //
    //    7 ReplicatedMovement  flags 0, loc ('q', 28, [-106554029, 50966457,
    //                          1231584]), rot [0, 275.62, 0],
    //                          vel ('q', 10, [50, -510, 0]), no acceleration
    //   31 ReplicatedServerLastTransformUpdateTimeStamp  648899.25
    //   67 CurrentMovementInput  1
    //
    // and 213 is the whole of it: 1 checksum + 8 handle + 4 flags + (7 + 84)
    // location + 11 rotator + (7 + 30) velocity + 1 acceleration + 8 handle +
    // 32 float + 8 handle + 4 input + 8 terminator. Every field width in this
    // client's FRepMovement is pinned by that sum -- a rotator of two bytes
    // per axis instead of one, or two flag bits instead of four, and it does
    // not come to 213.
    {
        const auto move = MountLinkCodec::moving(-1065540.29, 509664.57, 12315.84, 275.62,
                                                 50, -510, 0, 648899.25, 1);
        size_t at = 0;
        assert(bits_at(move, at++, 1) == 1);                     // rep layout
        assert(bits_at(move, at++, 1) == 1);                     // the actor itself
        const auto bits = sip_at(move, at);
        std::cout << "movement payload " << bits << " bits (retail 213)" << std::endl;
        assert(bits == 213);
        assert(at + bits == move.bit_pos());
        assert(bits_at(move, at++, 1) == 0);                     // no checksum
        assert(sip_at(move, at) == 7);                           // ReplicatedMovement
        assert(bits_at(move, at, 4) == 0); at += 4;              // the four flag bits
        assert((bits_at(move, at, 7) & 0x3F) == 28);             // the location's width
        at += 7 + 3 * 28;
        assert(bits_at(move, at++, 1) == 0);                     // pitch is zero
        assert(bits_at(move, at++, 1) == 1);                     // yaw is not
        assert(bits_at(move, at, 8) == 196); at += 8;            // 275.62 of 360, in 256 steps
        assert(bits_at(move, at++, 1) == 0);                     // roll is zero
        assert((bits_at(move, at, 7) & 0x3F) == 10);             // the velocity's width
        at += 7 + 3 * 10;
        assert(bits_at(move, at++, 1) == 0);                     // no acceleration follows
        assert(sip_at(move, at) == 31); at += 32;
        assert(sip_at(move, at) == 67);
        assert(bits_at(move, at, 4) == 1); at += 4;              // it is trying to move
        assert(sip_at(move, at) == 0);
        assert(at == move.bit_pos());
        // Standing still is the same block with nothing driving it, and a
        // zero velocity goes out one bit wide, as retail's does at 4.644.
        const auto still = MountLinkCodec::standing_still(-1065540.29, 509664.57, 12315.84, 275.62, 648899.25);
        assert(still.bit_pos() < move.bit_pos());
    }

    std::cout << "mount codecs: bar clear, bar slot, interaction data, seat, ride input, movement and dismount\n";
    return 0;
}
