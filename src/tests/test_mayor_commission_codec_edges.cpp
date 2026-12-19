// The layout these edge cases run against is cited in src/tests/test_mayor_commission_codec.cpp
// (docs/mayor-commissions.md). The bit counts and values asserted below are this code's own
// output at the edges, pinned so that a change shows; they are not captured
// values, and where one disagrees with a capture the capture is right.

// Edge behaviors of the mayor's commission codec: empty lists, sub-list populations, cooling permutations, 750/804 limits, i64 extremes, count bounds, and refusals.
#include "features/commissions/wire/mayor_commission_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::protocol::emit;

namespace {

PlainItemWireState make_test_item(uint64_t item_id = 0x5429e3b84e030000ULL, uint32_t quantity = 1) {
    PlainItemWireState item;
    item.instance.id = "0123456789abcdef0123456789abcdef";
    item.instance.variant = {item_id, 0};
    item.quantity = quantity;
    item.quality = 1;
    item.durability = 100.0f;
    item.creation_time = 12345678ULL;
    item.synchronized_time = 0.0;
    return item;
}

// Independent bit-level reader mirroring ue5 wire reads field by field.
struct IndependentDecoder {
    const uint8_t* data = nullptr;
    size_t len = 0;
    size_t at = 0;

    uint64_t read_bits(int count) {
        return ue5::read_bits(data, len, at, count);
    }
    uint32_t read_u32() {
        return static_cast<uint32_t>(read_bits(32));
    }
    int32_t read_i32() {
        return static_cast<int32_t>(read_bits(32));
    }
    uint64_t read_u64() {
        return read_bits(64);
    }
    int64_t read_i64() {
        return static_cast<int64_t>(read_bits(64));
    }
    WireGuid read_guid() {
        WireGuid g{};
        for (auto& w : g) w = read_u32();
        return g;
    }
};

void read_and_verify_reward(IndependentDecoder& dec, const RewardInstance& expected, size_t total_bits) {
    const uint32_t item_count = dec.read_u32();
    assert(item_count == expected.items.size());
    for (size_t i = 0; i < item_count; ++i) {
        auto item = ItemInstanceCodec::decode_plain(dec.data, total_bits, dec.at);
        assert(item.has_value());
        assert(item->quantity == expected.items[i].quantity);
        assert(item->instance.variant.item_id == expected.items[i].instance.variant.item_id);
    }
    assert(dec.read_i32() == expected.node_experience);
    assert(dec.read_i32() == expected.guild_experience);

    for (const auto* exp_amounts : {&expected.experience, &expected.currency}) {
        const uint32_t count = dec.read_u32();
        assert(count == exp_amounts->size());
        for (size_t i = 0; i < count; ++i) {
            const auto guid = dec.read_u64();
            const auto type = dec.read_u64();
            const auto amount = dec.read_i32();
            assert(guid == (*exp_amounts)[i].id.guid);
            assert(type == (*exp_amounts)[i].id.type);
            assert(amount == (*exp_amounts)[i].amount);
        }
    }

    const uint32_t src_count = dec.read_u32();
    assert(src_count == expected.sources.size());
    for (size_t i = 0; i < src_count; ++i) {
        const auto guid = dec.read_u64();
        const auto type = dec.read_u64();
        assert(guid == expected.sources[i].guid);
        assert(type == expected.sources[i].type);
    }
}

void verify_with_independent_reader(const BunchWriter& block, const NodeMayorCommissionData& expected) {
    IndependentDecoder dec{block.data(), block.byte_size(), 0};

    // Structure present bit
    assert(dec.read_bits(1) == 1u);
    // Node int64
    assert(dec.read_i64() == expected.node);

    // Hand entries
    const uint16_t hand_count = static_cast<uint16_t>(dec.read_bits(16));
    assert(hand_count == expected.hand.size());
    for (size_t i = 0; i < hand_count; ++i) {
        assert(dec.read_u64() == expected.hand[i].record);
        read_and_verify_reward(dec, expected.hand[i].reward, block.bit_pos());
    }

    // Active commissions
    const uint16_t active_count = static_cast<uint16_t>(dec.read_bits(16));
    assert(active_count == expected.active.size());
    for (size_t i = 0; i < active_count; ++i) {
        assert((dec.read_guid() == expected.active[i].instance_guid));
        assert(dec.read_u64() == expected.active[i].record);
        assert(dec.read_i64() == expected.active[i].expiration_time);
        assert(dec.read_u64() == expected.active[i].target_node);
        const uint16_t char_count = static_cast<uint16_t>(dec.read_bits(16));
        assert(char_count == expected.active[i].characters_completed.size());
        for (size_t c = 0; c < char_count; ++c) {
            assert((dec.read_guid() == expected.active[i].characters_completed[c]));
        }
        assert(dec.read_i32() == expected.active[i].completions);
        assert((dec.read_bits(1) != 0) == expected.active[i].supercharged);
        read_and_verify_reward(dec, expected.active[i].reward, block.bit_pos());
    }

    // Cooling commissions
    const uint16_t cooling_count = static_cast<uint16_t>(dec.read_bits(16));
    assert(cooling_count == expected.cooling.size());
    for (size_t i = 0; i < cooling_count; ++i) {
        assert(dec.read_u64() == expected.cooling[i].record);
        assert(dec.read_i64() == expected.cooling[i].cooldown_time_end);
        assert((dec.read_bits(1) != 0) == expected.cooling[i].completed);
        assert((dec.read_bits(1) != 0) == expected.cooling[i].acknowledged);
    }

    // Slot count
    assert(dec.read_i32() == expected.slot_count);

    // Read position must exactly equal the writer's bit_pos
    assert(dec.at == block.bit_pos());
}

}  // namespace

int main() {
    // ── Group 1: RPC Field constants ──────────────────────────────────────────
    // net_function_table.inc row + 27 (ServerPurchaseMayoralCommission :723, ServerRequestMayoralCommissionHand :777,
    // ClientReceiveMayoralCommissionHand :201) cited in mayor_commission_codec.h.
    assert(MayorCommissionCodec::kRequestField == 804u);
    assert(MayorCommissionCodec::kPurchaseField == 750u);
    assert(MayorCommissionCodec::kHandField == 228u);
    // The player's board (C3): ClientReceiveMayoralCommissions :202 and ServerActivateMayoralCommission :355.
    assert(MayorCommissionCodec::kListField == 229u);
    assert(MayorCommissionCodec::kActivateField == 382u);
    // A 229 card with an empty reward is 1 + 16 + (64 + 128 + 1 + 32 + 1 + 64 + 6 x 32) + 1 + 64 = 564 bits with its node,
    // and the extremes of its numbers read back as written.
    {
        MayoralCommissionClientData card;
        card.record = std::numeric_limits<uint64_t>::max();
        card.instance_guid = {0xffffffffu, 0, 0xffffffffu, 0};
        card.completions = std::numeric_limits<int32_t>::min();
        card.expiration = std::numeric_limits<int64_t>::max();
        card.supercharged = card.player_already_completed = true;
        const auto node = std::numeric_limits<int64_t>::min();
        const auto wire = MayorCommissionCodec::commission_list(node, {card});
        assert(wire.bit_pos() == 1 + 16 + (64 + 128 + 1 + 32 + 1 + 64 + 6 * 32) + 1 + 64);
        const auto back = MayorCommissionCodec::read_commission_list(wire.data(), wire.bit_pos(), 0);
        assert(back && back->node == node && back->commissions.size() == 1);
        const auto& got = back->commissions[0];
        assert(got.record == card.record && got.instance_guid == card.instance_guid && got.completions == card.completions &&
               got.expiration == card.expiration && got.supercharged && got.player_already_completed);
        // A count the payload cannot hold is refused, not read past.
        BunchWriter lying;
        lying.write_bit(1);
        lying.write_uint16(0xFFFF);
        lying.write_bit(0);
        assert(!MayorCommissionCodec::read_commission_list(lying.data(), lying.bit_pos(), 0));
    }

    // ── Group 2: 750 Purchase RPC bit layouts, limits, and extremes ───────────
    // purchase_request writes exactly 1 present bit followed by a 64-bit record ID (65 bits total).
    {
        const auto req_zero = MayorCommissionCodec::purchase_request(0ULL);
        assert(req_zero.bit_pos() == 65u);
        assert(req_zero.byte_size() == 9u);
        size_t at = 0;
        assert(ue5::read_bits(req_zero.data(), req_zero.byte_size(), at, 1) == 1u);
        assert(ue5::read_bits(req_zero.data(), req_zero.byte_size(), at, 64) == 0ULL);
        assert(at == req_zero.bit_pos());
        const auto read_back_zero = MayorCommissionCodec::read_purchase(req_zero.data(), 65, 0);
        assert(read_back_zero.has_value());
        assert(*read_back_zero == 0ULL);

        const uint64_t max_u64 = std::numeric_limits<uint64_t>::max();
        const auto req_max = MayorCommissionCodec::purchase_request(max_u64);
        assert(req_max.bit_pos() == 65u);
        at = 0;
        assert(ue5::read_bits(req_max.data(), req_max.byte_size(), at, 1) == 1u);
        assert(ue5::read_bits(req_max.data(), req_max.byte_size(), at, 64) == max_u64);
        assert(at == 65u);
        const auto read_back_max = MayorCommissionCodec::read_purchase(req_max.data(), 65, 0);
        assert(read_back_max.has_value());
        assert(*read_back_max == max_u64);

        const uint64_t high_bit_record = 0x8000000000000000ULL;
        const auto req_high = MayorCommissionCodec::purchase_request(high_bit_record);
        const auto read_back_high = MayorCommissionCodec::read_purchase(req_high.data(), 65, 0);
        assert(read_back_high.has_value());
        assert(*read_back_high == high_bit_record);

        // read_purchase edge: clear present bit is default record 0 when bit_count equals pos + 1.
        const uint8_t zero_byte = 0;
        const auto def_record = MayorCommissionCodec::read_purchase(&zero_byte, 1, 0);
        assert(def_record.has_value());
        assert(*def_record == 0ULL);

        // read_purchase refusals: truncated payload (0 bits, 1 bit with present=1, 64 bits with present=1).
        assert(!MayorCommissionCodec::read_purchase(req_zero.data(), 0, 0));
        const uint8_t one_bit = 1;
        assert(!MayorCommissionCodec::read_purchase(&one_bit, 1, 0));
        assert(!MayorCommissionCodec::read_purchase(req_zero.data(), 64, 0));

        // read_purchase refusals: bits left over (clear present bit with leftover, 65 bits with present=0, 66 bits with present=1).
        assert(!MayorCommissionCodec::read_purchase(&zero_byte, 2, 0));
        uint8_t zero_block[9] = {};
        assert(!MayorCommissionCodec::read_purchase(zero_block, 65, 0));
        uint8_t padded_req[9] = {};
        std::memcpy(padded_req, req_zero.data(), req_zero.byte_size());
        assert(!MayorCommissionCodec::read_purchase(padded_req, 66, 0));

        // read_purchase with non-zero bit offset.
        BunchWriter offset_writer;
        offset_writer.write_bits(0x3F, 6);  // 6 dummy prefix bits
        offset_writer.write_bit(1);
        offset_writer.write_uint64(0x123456789ABCDEF0ULL);
        assert(offset_writer.bit_pos() == 71u);
        const auto offset_read = MayorCommissionCodec::read_purchase(offset_writer.data(), 71, 6);
        assert(offset_read.has_value());
        assert(*offset_read == 0x123456789ABCDEF0ULL);
        assert(!MayorCommissionCodec::read_purchase(offset_writer.data(), 71, 7));  // 64 bits left -> truncated
    }

    // ── Group 3: RewardObjectId struct equality and defaults ──────────────────
    {
        const RewardObjectId default_id{};
        assert(default_id.guid == 0ULL);
        assert(default_id.type == 0ULL);
        const RewardObjectId a{0x100ULL, 0x200ULL};
        const RewardObjectId b{0x100ULL, 0x200ULL};
        const RewardObjectId diff_guid{0x101ULL, 0x200ULL};
        const RewardObjectId diff_type{0x100ULL, 0x201ULL};
        assert((a == b));
        assert(!(a == diff_guid));
        assert(!(a == diff_type));
        assert(!(diff_guid == diff_type));
    }

    // ── Group 4: All lists empty baseline (228 FNodeMayorCommissionData) ──────
    // Structure bit 1 + u64 Node (64) + u16 Hand (16) + u16 Active (16) + u16 Cooling (16) + i32 SlotCount (32) = 145 bits.
    NodeMayorCommissionData empty_data;
    empty_data.node = 0x5429e82cbafb002bLL;
    empty_data.slot_count = 6;
    const auto wire_empty = MayorCommissionCodec::hand_reply(empty_data);
    assert(wire_empty.bit_pos() == 145u);
    assert(wire_empty.byte_size() == 19u);
    verify_with_independent_reader(wire_empty, empty_data);
    const auto decoded_empty = MayorCommissionCodec::read_hand_reply(wire_empty.data(), wire_empty.bit_pos(), 0);
    assert(decoded_empty.has_value());
    assert(decoded_empty->node == empty_data.node);
    assert(decoded_empty->slot_count == empty_data.slot_count);
    assert(decoded_empty->hand.empty());
    assert(decoded_empty->active.empty());
    assert(decoded_empty->cooling.empty());

    // Structure present bit 0: omitted RPC parameter yields default struct if no leftover bits.
    {
        const uint8_t zero_byte = 0;
        const auto omitted = MayorCommissionCodec::read_hand_reply(&zero_byte, 1, 0);
        assert(omitted.has_value());
        assert(omitted->node == 0);
        assert(omitted->slot_count == 0);
        assert(omitted->hand.empty());
        assert(omitted->active.empty());
        assert(omitted->cooling.empty());
        // Present bit 0 with bits left over returns nullopt.
        assert(!MayorCommissionCodec::read_hand_reply(&zero_byte, 2, 0));
        assert(!MayorCommissionCodec::read_hand_reply(&zero_byte, 8, 0));
    }

    // ── Group 5: Truncation and excess bits on 228 payloads ───────────────────
    {
        // Truncated by 1 bit just outside 145-bit limit.
        assert(!MayorCommissionCodec::read_hand_reply(wire_empty.data(), 144, 0));
        // Truncated at various internal field boundaries.
        assert(!MayorCommissionCodec::read_hand_reply(wire_empty.data(), 113, 0));  // missing slot_count
        assert(!MayorCommissionCodec::read_hand_reply(wire_empty.data(), 97, 0));   // missing cooling count
        assert(!MayorCommissionCodec::read_hand_reply(wire_empty.data(), 81, 0));   // missing active count
        assert(!MayorCommissionCodec::read_hand_reply(wire_empty.data(), 65, 0));   // missing hand count
        assert(!MayorCommissionCodec::read_hand_reply(wire_empty.data(), 1, 0));    // missing node
        assert(!MayorCommissionCodec::read_hand_reply(wire_empty.data(), 0, 0));

        // Excess bits just outside the limit (146 bits: 1 leftover bit).
        auto longer_bytes = wire_empty.bytes();
        longer_bytes.push_back(0);
        assert(!MayorCommissionCodec::read_hand_reply(longer_bytes.data(), 146, 0));
        assert(!MayorCommissionCodec::read_hand_reply(longer_bytes.data(), 152, 0));

        // Non-zero starting bit offset with exact length.
        BunchWriter shifted;
        shifted.write_bits(0x0A, 4);  // 4 prefix bits
        shifted.write_bit_range(wire_empty.data(), 0, wire_empty.bit_pos());
        assert(shifted.bit_pos() == 149u);
        const auto shifted_decoded = MayorCommissionCodec::read_hand_reply(shifted.data(), 149, 4);
        assert(shifted_decoded.has_value());
        assert(shifted_decoded->node == empty_data.node);
        assert(shifted_decoded->slot_count == empty_data.slot_count);
        assert(!MayorCommissionCodec::read_hand_reply(shifted.data(), 149, 5));  // 1 bit short -> truncated
    }

    // ── Group 6: Signed int64/int32 extremes for node, slot_count, and times ──
    {
        NodeMayorCommissionData extremes_data;
        extremes_data.node = -1LL;
        extremes_data.slot_count = -1;
        const auto wire_neg1 = MayorCommissionCodec::hand_reply(extremes_data);
        verify_with_independent_reader(wire_neg1, extremes_data);
        const auto dec_neg1 = MayorCommissionCodec::read_hand_reply(wire_neg1.data(), wire_neg1.bit_pos(), 0);
        assert(dec_neg1 && dec_neg1->node == -1LL && dec_neg1->slot_count == -1);

        extremes_data.node = std::numeric_limits<int64_t>::min();
        extremes_data.slot_count = std::numeric_limits<int32_t>::min();
        const auto wire_min = MayorCommissionCodec::hand_reply(extremes_data);
        verify_with_independent_reader(wire_min, extremes_data);
        const auto dec_min = MayorCommissionCodec::read_hand_reply(wire_min.data(), wire_min.bit_pos(), 0);
        assert(dec_min && dec_min->node == std::numeric_limits<int64_t>::min() &&
               dec_min->slot_count == std::numeric_limits<int32_t>::min());

        extremes_data.node = std::numeric_limits<int64_t>::max();
        extremes_data.slot_count = std::numeric_limits<int32_t>::max();
        const auto wire_max = MayorCommissionCodec::hand_reply(extremes_data);
        verify_with_independent_reader(wire_max, extremes_data);
        const auto dec_max = MayorCommissionCodec::read_hand_reply(wire_max.data(), wire_max.bit_pos(), 0);
        assert(dec_max && dec_max->node == std::numeric_limits<int64_t>::max() &&
               dec_max->slot_count == std::numeric_limits<int32_t>::max());
    }

    // ── Group 7: FRewardInstance sub-lists empty and populated ────────────────
    // An empty reward takes 6 x 32 = 192 bits (items count, node xp, guild xp, exp count, curr count, src count).
    {
        NodeMayorCommissionData reward_data;
        reward_data.node = 100LL;
        reward_data.slot_count = 1;
        MayorHandEntry entry;
        entry.record = 0xABCDE001ULL;
        entry.reward.node_experience = -500;   // negative experience values
        entry.reward.guild_experience = 1250;
        reward_data.hand.push_back(entry);

        // 145 (base) + 64 (record) + 192 (reward) = 401 bits.
        const auto wire_reward = MayorCommissionCodec::hand_reply(reward_data);
        assert(wire_reward.bit_pos() == 401u);
        verify_with_independent_reader(wire_reward, reward_data);
        const auto dec_reward = MayorCommissionCodec::read_hand_reply(wire_reward.data(), wire_reward.bit_pos(), 0);
        assert(dec_reward && dec_reward->hand.size() == 1);
        assert(dec_reward->hand[0].reward.node_experience == -500);
        assert(dec_reward->hand[0].reward.guild_experience == 1250);
        assert(dec_reward->hand[0].reward.items.empty());
        assert(dec_reward->hand[0].reward.experience.empty());
        assert(dec_reward->hand[0].reward.currency.empty());
        assert(dec_reward->hand[0].reward.sources.empty());

        // Populated experience and currency with multiple distinct elements and negative amounts.
        reward_data.hand[0].reward.experience.push_back({RewardObjectId{0x10ULL, 0x20ULL}, 100});
        reward_data.hand[0].reward.experience.push_back({RewardObjectId{0x30ULL, 0x40ULL}, -25});
        reward_data.hand[0].reward.experience.push_back({RewardObjectId{0x50ULL, 0x60ULL}, 9999});

        reward_data.hand[0].reward.currency.push_back({RewardObjectId{0xAAULL, 0xBBULL}, 42});
        reward_data.hand[0].reward.currency.push_back({RewardObjectId{0xCCULL, 0xDDULL}, -1});

        reward_data.hand[0].reward.sources.push_back(RewardObjectId{0x111ULL, 0x222ULL});
        reward_data.hand[0].reward.sources.push_back(RewardObjectId{0x333ULL, 0x444ULL});

        const auto wire_pop = MayorCommissionCodec::hand_reply(reward_data);
        verify_with_independent_reader(wire_pop, reward_data);
        const auto dec_pop = MayorCommissionCodec::read_hand_reply(wire_pop.data(), wire_pop.bit_pos(), 0);
        assert(dec_pop && dec_pop->hand.size() == 1);
        const auto& rw = dec_pop->hand[0].reward;
        assert(rw.experience.size() == 3);
        assert(rw.experience[0].id.guid == 0x10ULL && rw.experience[0].amount == 100);
        assert(rw.experience[1].id.guid == 0x30ULL && rw.experience[1].amount == -25);
        assert(rw.experience[2].id.guid == 0x50ULL && rw.experience[2].amount == 9999);
        assert(rw.currency.size() == 2);
        assert(rw.currency[0].id.guid == 0xAAULL && rw.currency[0].amount == 42);
        assert(rw.currency[1].id.guid == 0xCCULL && rw.currency[1].amount == -1);
        assert(rw.sources.size() == 2);
        assert(rw.sources[0].guid == 0x111ULL && rw.sources[0].type == 0x222ULL);
        assert(rw.sources[1].guid == 0x333ULL && rw.sources[1].type == 0x444ULL);

        // Populated items in reward (1 item, then 2 items).
        reward_data.hand[0].reward.items.push_back(make_test_item(0x5429e3b84e030000ULL, 3));
        reward_data.hand[0].reward.items.push_back(make_test_item(0x5429e50c59040156ULL, 1));
        const auto wire_items = MayorCommissionCodec::hand_reply(reward_data);
        verify_with_independent_reader(wire_items, reward_data);
        const auto dec_items = MayorCommissionCodec::read_hand_reply(wire_items.data(), wire_items.bit_pos(), 0);
        assert(dec_items && dec_items->hand.size() == 1);
        assert(dec_items->hand[0].reward.items.size() == 2);
        assert(dec_items->hand[0].reward.items[0].quantity == 3);
        assert(dec_items->hand[0].reward.items[0].instance.variant.item_id == 0x5429e3b84e030000ULL);
        assert(dec_items->hand[0].reward.items[1].quantity == 1);
        assert(dec_items->hand[0].reward.items[1].instance.variant.item_id == 0x5429e50c59040156ULL);
    }

    // ── Group 8: Active commission edges (completions, supercharged bit, guids) ─
    {
        NodeMayorCommissionData active_data;
        active_data.node = 200LL;
        active_data.slot_count = 2;

        MayorActiveCommission a1;
        a1.instance_guid = {0x11223344u, 0x55667788u, 0x99AABBCCu, 0xDDEEFF00u};
        a1.record = 0xFEEDFACE0001ULL;
        a1.expiration_time = -3600LL;  // negative expiration time extreme
        a1.target_node = 0x8888777766665555ULL;
        a1.characters_completed.push_back(WireGuid{0x01020304u, 0x05060708u, 0x090A0B0Cu, 0x0D0E0F10u});
        a1.characters_completed.push_back(WireGuid{0x10203040u, 0x50607080u, 0x90A0B0C0u, 0xD0E0F001u});
        a1.completions = 42;
        a1.supercharged = true;  // supercharged bit true

        MayorActiveCommission a2;
        a2.instance_guid = {0xAABBCCDDu, 0xEEFFAA00u, 0x11223344u, 0x55667788u};
        a2.record = 0xFEEDFACE0002ULL;
        a2.expiration_time = std::numeric_limits<int64_t>::max();
        a2.target_node = 0ULL;
        a2.completions = -10;     // negative completions
        a2.supercharged = false;  // supercharged bit false

        active_data.active.push_back(a1);
        active_data.active.push_back(a2);

        const auto wire_active = MayorCommissionCodec::hand_reply(active_data);
        verify_with_independent_reader(wire_active, active_data);
        const auto dec_active = MayorCommissionCodec::read_hand_reply(wire_active.data(), wire_active.bit_pos(), 0);
        assert(dec_active && dec_active->active.size() == 2);
        assert((dec_active->active[0].instance_guid == a1.instance_guid));
        assert(dec_active->active[0].expiration_time == -3600LL);
        assert(dec_active->active[0].target_node == 0x8888777766665555ULL);
        assert(dec_active->active[0].characters_completed.size() == 2);
        assert((dec_active->active[0].characters_completed[0] == a1.characters_completed[0]));
        assert((dec_active->active[0].characters_completed[1] == a1.characters_completed[1]));
        assert(dec_active->active[0].completions == 42);
        assert(dec_active->active[0].supercharged);

        assert((dec_active->active[1].instance_guid == a2.instance_guid));
        assert(dec_active->active[1].expiration_time == std::numeric_limits<int64_t>::max());
        assert(dec_active->active[1].target_node == 0ULL);
        assert(dec_active->active[1].characters_completed.empty());
        assert(dec_active->active[1].completions == -10);
        assert(!dec_active->active[1].supercharged);
    }

    // ── Group 9: Cooling commission edges (all 4 boolean permutations) ────────
    // Header line 20: "A cooling entry was never non-empty in a capture: its layout is the struct's, not measured."
    // Each entry is 64 (record) + 64 (cooldown_time_end) + 1 (completed) + 1 (acknowledged) = 130 bits.
    {
        NodeMayorCommissionData cooling_data;
        cooling_data.node = 300LL;
        cooling_data.slot_count = 4;
        cooling_data.cooling.push_back({0x1000ULL, 1'000'000LL, false, false});
        cooling_data.cooling.push_back({0x2000ULL, -50'000LL, true, false});
        cooling_data.cooling.push_back({0x3000ULL, 0LL, false, true});
        cooling_data.cooling.push_back({0x4000ULL, std::numeric_limits<int64_t>::max(), true, true});

        // 145 (base) + 4 * 130 = 665 bits.
        const auto wire_cool = MayorCommissionCodec::hand_reply(cooling_data);
        assert(wire_cool.bit_pos() == 665u);
        verify_with_independent_reader(wire_cool, cooling_data);
        const auto dec_cool = MayorCommissionCodec::read_hand_reply(wire_cool.data(), wire_cool.bit_pos(), 0);
        assert(dec_cool && dec_cool->cooling.size() == 4);
        assert(!dec_cool->cooling[0].completed && !dec_cool->cooling[0].acknowledged);
        assert(dec_cool->cooling[0].cooldown_time_end == 1'000'000LL);
        assert(dec_cool->cooling[1].completed && !dec_cool->cooling[1].acknowledged);
        assert(dec_cool->cooling[1].cooldown_time_end == -50'000LL);
        assert(!dec_cool->cooling[2].completed && dec_cool->cooling[2].acknowledged);
        assert(dec_cool->cooling[2].cooldown_time_end == 0LL);
        assert(dec_cool->cooling[3].completed && dec_cool->cooling[3].acknowledged);
        assert(dec_cool->cooling[3].cooldown_time_end == std::numeric_limits<int64_t>::max());
    }

    // ── Group 10: Count guard bounds checks (Reader::count bounds) ────────────
    // Reader::count checks `if (n > (bit_count - pos) / element_bits) throw ...`
    {
        // Hand count guard: element_bits = 64. At pos 81, remaining = 64 bits.
        // Hand count = 2 requires at least 2 * 64 = 128 bits, so 2 > 1 throws.
        BunchWriter w_hand_guard;
        w_hand_guard.write_bit(1);        // structure
        w_hand_guard.write_uint64(0ULL);  // node
        w_hand_guard.write_uint16(2);     // count = 2
        w_hand_guard.write_bits(0, 64);   // only 64 bits remaining
        assert(w_hand_guard.bit_pos() == 145u);
        assert(!MayorCommissionCodec::read_hand_reply(w_hand_guard.data(), w_hand_guard.bit_pos(), 0));

        // Cooling count guard: element_bits = 130. At pos 113, remaining = 130 bits.
        // Cooling count = 2 requires at least 260 bits, so 2 > 1 throws.
        BunchWriter w_cool_guard;
        w_cool_guard.write_bit(1);        // structure
        w_cool_guard.write_uint64(0ULL);  // node
        w_cool_guard.write_uint16(0);     // hand count = 0
        w_cool_guard.write_uint16(0);     // active count = 0
        w_cool_guard.write_uint16(2);     // cooling count = 2
        w_cool_guard.write_bits(0, 130);  // only 130 bits remaining
        assert(!MayorCommissionCodec::read_hand_reply(w_cool_guard.data(), w_cool_guard.bit_pos(), 0));

        // Active characters_completed count guard: element_bits = 128.
        // Active commission with characters count = 2 but only 128 bits remaining.
        BunchWriter w_act_guard;
        w_act_guard.write_bit(1);        // structure
        w_act_guard.write_uint64(0ULL);  // node
        w_act_guard.write_uint16(0);     // hand count = 0
        w_act_guard.write_uint16(1);     // active count = 1
        for (int i = 0; i < 4; ++i) w_act_guard.write_uint32(0); // instance_guid (128)
        w_act_guard.write_uint64(0ULL);  // record (64)
        w_act_guard.write_uint64(0ULL);  // expiration_time (64)
        w_act_guard.write_uint64(0ULL);  // target_node (64)
        w_act_guard.write_uint16(2);     // characters_completed count = 2
        w_act_guard.write_bits(0, 128);  // only 128 bits remaining
        assert(!MayorCommissionCodec::read_hand_reply(w_act_guard.data(), w_act_guard.bit_pos(), 0));

        // Reward experience count guard: element_bits = 160.
        // Experience count = 2 with only 160 bits remaining.
        BunchWriter w_exp_guard;
        w_exp_guard.write_bit(1);        // structure
        w_exp_guard.write_uint64(0ULL);  // node
        w_exp_guard.write_uint16(1);     // hand count = 1
        w_exp_guard.write_uint64(10ULL); // record
        w_exp_guard.write_uint32(0);     // items count = 0
        w_exp_guard.write_int32(0);      // node xp
        w_exp_guard.write_int32(0);      // guild xp
        w_exp_guard.write_uint32(2);     // exp count = 2
        w_exp_guard.write_bits(0, 160);  // only 160 bits remaining
        assert(!MayorCommissionCodec::read_hand_reply(w_exp_guard.data(), w_exp_guard.bit_pos(), 0));
    }

    // ── Group 11: Refusal on absent reward item (ItemInstance present bit 0) ───
    {
        // When ItemInstanceCodec::decode_plain encounters present bit 0, it returns nullopt,
        // which throws "Absent reward item", caught by read_hand_reply returning nullopt.
        BunchWriter w_absent;
        w_absent.write_bit(1);        // structure
        w_absent.write_uint64(1ULL);  // node
        w_absent.write_uint16(1);     // hand count = 1
        w_absent.write_uint64(42ULL); // record
        w_absent.write_uint32(1);     // items count = 1
        w_absent.write_bit(0);        // item present bit 0 (absent item)
        w_absent.write_int32(0);      // node xp
        w_absent.write_int32(0);      // guild xp
        w_absent.write_uint32(0);     // exp count
        w_absent.write_uint32(0);     // curr count
        w_absent.write_uint32(0);     // src count
        w_absent.write_uint16(0);     // active count
        w_absent.write_uint16(0);     // cooling count
        w_absent.write_int32(0);      // slot count
        assert(!MayorCommissionCodec::read_hand_reply(w_absent.data(), w_absent.bit_pos(), 0));
    }

    // ── Group 12: Writer refusals (hand_reply throws std::invalid_argument) ───
    {
        // Header line 94: "Throws std::invalid_argument for an item ItemInstanceCodec::encode_plain
        // refuses or a count that does not fit its field."
        // 1. Cooling count exceeding 0xFFFF (65536 entries).
        NodeMayorCommissionData too_many_cooling;
        too_many_cooling.cooling.resize(0x10000);
        bool threw_cooling = false;
        try {
            (void)MayorCommissionCodec::hand_reply(too_many_cooling);
        } catch (const std::invalid_argument&) {
            threw_cooling = true;
        }
        assert(threw_cooling);

        // 2. Active characters_completed count exceeding 0xFFFF.
        NodeMayorCommissionData too_many_chars;
        MayorActiveCommission act_with_many_chars;
        act_with_many_chars.characters_completed.resize(0x10000);
        too_many_chars.active.push_back(act_with_many_chars);
        bool threw_chars = false;
        try {
            (void)MayorCommissionCodec::hand_reply(too_many_chars);
        } catch (const std::invalid_argument&) {
            threw_chars = true;
        }
        assert(threw_chars);

        // Just inside the limit: empty characters_completed vector does not throw.
        too_many_chars.active[0].characters_completed.clear();
        const auto ok_wire = MayorCommissionCodec::hand_reply(too_many_chars);
        assert(ok_wire.bit_pos() > 0);

        // 3. Invalid item rejected by encode_plain (quantity = 0).
        NodeMayorCommissionData bad_item_data;
        PlainItemWireState bad_item = make_test_item();
        bad_item.quantity = 0;
        MayorHandEntry bad_hand;
        bad_hand.record = 1;
        bad_hand.reward.items.push_back(bad_item);
        bad_item_data.hand.push_back(bad_hand);
        bool threw_item = false;
        try {
            (void)MayorCommissionCodec::hand_reply(bad_item_data);
        } catch (const std::invalid_argument&) {
            threw_item = true;
        }
        assert(threw_item);
    }

    // ── Group 13: Commission lifecycle state transition sequence ──────────────
    // Drive a commission through hand -> purchase -> active -> progress -> cooling -> ack.
    {
        // Step 1: Hand state
        NodeMayorCommissionData panel;
        panel.node = 0x5429e82cbafb002bLL;
        panel.slot_count = 4;
        MayorHandEntry entry;
        entry.record = 0x5429e8cf356f1be4ULL;
        entry.reward.node_experience = 300;
        entry.reward.currency.push_back({RewardObjectId{0x10ULL, 0x20ULL}, 50});
        panel.hand.push_back(entry);

        const auto w1 = MayorCommissionCodec::hand_reply(panel);
        verify_with_independent_reader(w1, panel);
        const auto s1 = MayorCommissionCodec::read_hand_reply(w1.data(), w1.bit_pos(), 0);
        assert(s1 && s1->hand.size() == 1 && s1->active.empty() && s1->cooling.empty());
        assert(s1->hand[0].record == entry.record);

        // Step 2: Client purchase request (750)
        const auto req = MayorCommissionCodec::purchase_request(entry.record);
        const auto bought = MayorCommissionCodec::read_purchase(req.data(), req.bit_pos(), 0);
        assert(bought && *bought == entry.record);

        // Step 3: Transition to active state
        panel.hand.clear();
        MayorActiveCommission active_comm;
        active_comm.instance_guid = {0x01u, 0x02u, 0x03u, 0x04u};
        active_comm.record = entry.record;
        active_comm.expiration_time = 14'400'000LL;
        active_comm.target_node = static_cast<uint64_t>(panel.node);
        active_comm.completions = 0;
        active_comm.supercharged = false;
        active_comm.reward = entry.reward;
        panel.active.push_back(active_comm);

        const auto w2 = MayorCommissionCodec::hand_reply(panel);
        verify_with_independent_reader(w2, panel);
        const auto s2 = MayorCommissionCodec::read_hand_reply(w2.data(), w2.bit_pos(), 0);
        assert(s2 && s2->hand.empty() && s2->active.size() == 1 && s2->cooling.empty());
        assert(!s2->active[0].supercharged && s2->active[0].completions == 0);

        // Step 4: Progress / supercharge active commission
        panel.active[0].characters_completed.push_back(WireGuid{0x11u, 0x22u, 0x33u, 0x44u});
        panel.active[0].completions = 1;
        panel.active[0].supercharged = true;

        const auto w3 = MayorCommissionCodec::hand_reply(panel);
        verify_with_independent_reader(w3, panel);
        const auto s3 = MayorCommissionCodec::read_hand_reply(w3.data(), w3.bit_pos(), 0);
        assert(s3 && s3->active.size() == 1);
        assert(s3->active[0].supercharged && s3->active[0].completions == 1);
        assert(s3->active[0].characters_completed.size() == 1);

        // Step 5: Transition to cooling state (completed)
        panel.active.clear();
        MayorCoolingCommission cool;
        cool.record = entry.record;
        cool.cooldown_time_end = 15'000'000LL;
        cool.completed = true;
        cool.acknowledged = false;
        panel.cooling.push_back(cool);

        const auto w4 = MayorCommissionCodec::hand_reply(panel);
        verify_with_independent_reader(w4, panel);
        const auto s4 = MayorCommissionCodec::read_hand_reply(w4.data(), w4.bit_pos(), 0);
        assert(s4 && s4->hand.empty() && s4->active.empty() && s4->cooling.size() == 1);
        assert(s4->cooling[0].completed && !s4->cooling[0].acknowledged);

        // Step 6: Acknowledge cooling commission
        panel.cooling[0].acknowledged = true;

        const auto w5 = MayorCommissionCodec::hand_reply(panel);
        verify_with_independent_reader(w5, panel);
        const auto s5 = MayorCommissionCodec::read_hand_reply(w5.data(), w5.bit_pos(), 0);
        assert(s5 && s5->cooling.size() == 1);
        assert(s5->cooling[0].completed && s5->cooling[0].acknowledged);
    }

    std::cout << "test_mayor_commission_codec_edges: ok\n";
    return 0;
}
