// The edges the first test cannot see: what an object reference calls empty,
// the Cooldowns field number, each half of the two delta guards on its own, and
// the exact bit cost of the payload length SIP that frames the fast array.
#include "protocol/emit/active_ability_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>

using aoc::protocol::emit::ActiveAbility;
using aoc::protocol::emit::ActiveAbilityCodec;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ObjectReference;

namespace {

// True when the encoder refuses the call with std::invalid_argument, which is
// the only refusal it raises.
template <typename Call>
bool refuses(Call&& call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// Read `n` bits out of a finished block, LSB-first, the way the client does.
uint64_t take(const BunchWriter& b, size_t& at, int n) {
    return ue5::read_bits(b.data(), b.bit_pos() / 8 + 1, at, n);
}

} // namespace

int main() {
    // A reference is empty on its object id alone. A server id and a
    // randomizer with no object behind them are not a reference -- the header
    // says a reference whose server id and randomizer are missing resolves to
    // nothing, and the mirror of that, an object id with no server id, is what
    // a stably named component travels as.
    const ObjectReference nothing;
    const ObjectReference tail_only{0, 11, 1490767946};
    const ObjectReference actor{0x1000040, 60, 0xabcdef01};
    const ObjectReference bare_object_id{0x932c8, 0, 0};
    assert(nothing.object_id == 0 && tail_only.object_id == 0);
    assert(actor.object_id != 0 && bare_object_id.object_id != 0);
    assert(nothing.empty());
    assert(tail_only.empty());
    assert(!actor.empty());
    assert(!bare_object_id.empty());

    // Cooldowns is property 3 of UAoCAbilityComponent, counted in declaration
    // order from zero and read out of the running client with
    // design generator --properties: 0 bReplicates, 1 bIsActive,
    // 2 KnownAbilities, 3 Cooldowns, 4 ReplicatedActiveAbilities,
    // 5 ReplicatedRecordsToLoad (active_ability_codec.h, "The field number").
    // ReplicatedActiveAbilities works live, which is what fixes the counting.
    assert(ActiveAbilityCodec::kCooldownsField == 3);
    assert(ActiveAbilityCodec::kCooldownsField != ActiveAbilityCodec::kActiveAbilitiesField);

    ActiveAbility ability;
    ability.ability_id = 0x5429e5d3ff670000ULL;
    ability.server_instance_id = 7;
    ability.instigator = {0x1000040, 60, 0xabcdef01};
    ability.cast_duration = 2.5f;

    // The guard on a changed item refuses each of its terms on its own: a
    // component that names no object, a key of zero, and an item id of zero
    // are three separate mistakes, not one.
    assert(refuses([&] { return ActiveAbilityCodec::active_ability(0, 3, 7, ability); }));
    assert(refuses([&] { return ActiveAbilityCodec::active_ability(0x10000fe, 0, 7, ability); }));
    assert(refuses([&] { return ActiveAbilityCodec::active_ability(0x10000fe, 3, 0, ability); }));
    // All three present is not a mistake: this is the ordinary send.
    const auto block = ActiveAbilityCodec::active_ability(0x10000fe, 3, 7, ability);
    assert(block.bit_pos() == 1125);

    // The key's bound is 0x7fffffff, the largest key whose predecessor still
    // fits in the base key the delta chains onto.
    assert(refuses([&] { return ActiveAbilityCodec::active_ability(0x10000fe, 0x80000000u, 7, ability); }));
    {
        const auto top = ActiveAbilityCodec::active_ability(0x10000fe, 0x7fffffffu, 7, ability);
        size_t at = 0;
        take(top, at, 1); take(top, at, 1);   // custom delta, addressed to a subobject
        assert(take(top, at, 64) == 0x10000fe);
        take(top, at, 32); take(top, at, 32); // no server id, no randomizer
        assert(take(top, at, 1) == 1);        // the component is stably named
        const auto field_bits = ue5::read_sip(top.data(), top.bit_pos() / 8 + 1, at);
        assert(at + field_bits == top.bit_pos());
        assert(ue5::read_serialize_int(top.data(), top.bit_pos() / 8 + 1, at,
                                       ActiveAbilityCodec::kFieldMax) == 4);
        const auto payload = ue5::read_sip(top.data(), top.bit_pos() / 8 + 1, at);
        assert(at + payload == top.bit_pos());
        assert(take(top, at, 1) == 0);                      // the legacy fast array path
        assert(take(top, at, 32) == 0x7fffffffu);           // the array replication key
        assert(take(top, at, 32) == 0x7ffffffeu);           // the key this one builds on
    }

    // The guard on a deletion refuses its terms the same way, and both terms
    // together.
    assert(refuses([&] { return ActiveAbilityCodec::ability_ended(0, 4, 7); }));
    assert(refuses([&] { return ActiveAbilityCodec::ability_ended(0x10000fe, 0, 7); }));
    assert(refuses([&] { return ActiveAbilityCodec::ability_ended(0x10000fe, 4, 0); }));
    assert(refuses([&] { return ActiveAbilityCodec::ability_ended(0x10000fe, 0, 0); }));

    // The length SIP is the payload's bit count, and the bit budget follows
    // from the code: the item is 64 + 64 + 16 targets-count + 16
    // has-placement + 1 pvp-forced + 32 + 32 + 32 cast duration + 1
    // branch-predicted + 169 the "DefaultGroup" FName + 128 montage + 32
    // play rate + 32 montage position + 1 may-jump + 32 animation counter +
    // 16 mesh yaw + 128 instigator = 796, the delta adds five uint32 over it
    // (key, base key, deleted, changed, item id) to 956, and the fields block
    // is that plus a 5 bit SerializeInt(4, 31), the two byte length SIP and
    // the legacy bit, 978 in all.
    {
        size_t at = 0;
        take(block, at, 1); take(block, at, 1);
        assert(take(block, at, 64) == 0x10000fe);
        take(block, at, 32); take(block, at, 32);
        assert(take(block, at, 1) == 1);
        const auto field_bits = ue5::read_sip(block.data(), block.bit_pos() / 8 + 1, at);
        assert(at + field_bits == block.bit_pos());
        assert(ue5::read_serialize_int(block.data(), block.bit_pos() / 8 + 1, at,
                                       ActiveAbilityCodec::kFieldMax) == 4);
        const auto payload = ue5::read_sip(block.data(), block.bit_pos() / 8 + 1, at);
        assert(payload == 957);                 // 1 + 956, and two bytes wide
        assert(at + payload == block.bit_pos());
        assert(take(block, at, 1) == 0);
        assert(take(block, at, 32) == 3);       // the array replication key
        assert(take(block, at, 32) == 2);       // the key this delta builds on
        assert(take(block, at, 32) == 0);       // nothing deleted
        assert(take(block, at, 32) == 1);       // one changed item
        assert(take(block, at, 32) == 7);       // the item's replication id
        assert(at + 796 == block.bit_pos());    // the rest is the item
    }

    // A deletion carries no item, so the delta is the five uint32 alone, 160
    // bits, the length SIP is 161, the fields block 182, and the whole block
    // 131 of addressing and header plus the 16 bit length SIP.
    {
        const auto ended = ActiveAbilityCodec::ability_ended(0x10000fe, 4, 7);
        assert(ended.bit_pos() == 329);
        size_t at = 0;
        take(ended, at, 1); take(ended, at, 1);
        assert(take(ended, at, 64) == 0x10000fe);
        take(ended, at, 32); take(ended, at, 32);
        assert(take(ended, at, 1) == 1);
        const auto field_bits = ue5::read_sip(ended.data(), ended.bit_pos() / 8 + 1, at);
        assert(at + field_bits == ended.bit_pos());
        // The field SerializeInt comes first inside the fields block: 5 bits
        // for 4 within kFieldMax 31, so the payload SIP runs 152..167 and
        // the legacy fast array bit opens the payload at 168.
        assert(ue5::read_serialize_int(ended.data(), ended.bit_pos() / 8 + 1, at,
                                       ActiveAbilityCodec::kFieldMax) == 4);
        const auto payload = ue5::read_sip(ended.data(), ended.bit_pos() / 8 + 1, at);
        assert(payload == 161);
        assert(at + payload == ended.bit_pos());
        assert(take(ended, at, 1) == 0);
        assert(take(ended, at, 32) == 4);       // the array replication key
        assert(take(ended, at, 32) == 3);       // the key this delta builds on
        assert(take(ended, at, 32) == 1);       // one deleted item
        assert(take(ended, at, 32) == 0);       // no changed items
        assert(take(ended, at, 32) == 7);       // its replication id
        assert(at == ended.bit_pos());         // and no item behind it
    }

    std::cout << "test_active_ability_codec_edges: ok\n";
    return 0;
}
