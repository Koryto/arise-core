// The three edges the action bar codec's own test cannot see: the EComboButtons
// width the width rule fixes at 4 bits, the exact bit budget that follows from
// it (431 per use data, 495 per slot, 498 for a written ServerSet call), and
// the bAutoGranted bit a default-argument call leaves at zero.
#include "protocol/emit/actionbar_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using aoc::protocol::emit::ActionbarCodec;
using aoc::protocol::emit::ActionbarSlot;
using aoc::protocol::emit::BunchWriter;

namespace {
// One ServerSetActionbarSlotUseData on the wire, written by hand at exactly the
// widths decode_slot's read_use_data consumes, so the leaf widths under test
// are the ones this test hardcodes and not the ones it is checking:
// a written bit in front of each of the two indices and of the use data, then
// the leaves in the module's own order. EActionbarUseType_MAX 10 -> 4 bits,
// EActionbarInstigator_MAX 4 -> 3, four int64 ids, FGuid's four uint32 parts,
// EItemRarity_MAX 8 -> 4, int32 Quality, EComboButtons with BUTTON_MAX 13 -> 4.
// Total: 3 + 64 + 431 = 498 bits.
BunchWriter server_set(const ActionbarSlot& s) {
    BunchWriter out;
    out.write_bit(1);                 // BankIndex is written
    out.write_int32(s.bank);
    out.write_bit(1);                 // SlotIndex is written
    out.write_int32(s.slot);
    out.write_bit(1);                 // the use data is written
    out.write_bits(s.use_type, 4);
    out.write_bits(s.instigator, 3);
    out.write_uint64(s.ability_id);
    out.write_uint64(s.skill_rank_id);
    out.write_uint64(s.pet_command_id);
    out.write_uint64(s.item_record_id);
    for (const auto part : s.item_guid) out.write_uint32(part);
    out.write_bits(s.rarity, 4);
    out.write_int32(s.quality);
    out.write_bits(s.combo_button, 4);
    return out;
}
} // namespace

int main() {
    // The widths themselves, from the module's own enum table citations and its
    // "the use data is 431 bits" (FEnumProperty::NetSerializeItem rule) note.
    assert(ActionbarCodec::kComboBits == 4); // min(8, CeilLogTwo(BUTTON_MAX 13 + 1))
    assert(ActionbarCodec::kUseTypeBits == 4 && ActionbarCodec::kInstigatorBits == 3);
    assert(ActionbarCodec::kRarityBits == 4);
    assert(ActionbarCodec::kUseDataBits == 4 + 3 + 64 * 4 + 128 + 4 + 32 + 4); // 431
    assert(ActionbarCodec::kSlotBits == 64 + 431);                           // 495

    ActionbarSlot item;
    item.bank = 2;
    item.slot = 27;
    item.use_type = 3; // EActionbarUseType::Item
    item.instigator = 1;
    item.skill_rank_id = 0x5429e5d406940003ULL;
    item.item_record_id = 0x5429e6ccf4090071ULL;
    item.item_guid = {0x11111111ULL, 0x22222222ULL, 0x33333333ULL, 0x44444444ULL};
    item.rarity = 5;
    item.quality = 100;
    item.combo_button = 13; // BUTTON_MAX itself, the largest value 4 bits hold

    // One element is [written bit][uint16 count][32 bank][32 slot][431 use
    // data][bAutoGranted's one value bit] -- 513, and the bool is the last bit
    // at 512, with nothing after it.
    {
        const auto payload = ActionbarCodec::slot_payload({item}, false);
        assert(payload.bit_pos() == 513);
        assert(ActionbarCodec::payload_bits(1) == 513);
        size_t pos = 0;
        assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 1) == 1);
        assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 16) == 1);
        assert(static_cast<int32_t>(ue5::read_bits(payload.data(), payload.byte_size(), pos, 32)) == 2);
        assert(static_cast<int32_t>(ue5::read_bits(payload.data(), payload.byte_size(), pos, 32)) == 27);
        pos += ActionbarCodec::kUseDataBits;
        assert(pos == 512);
        assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 1) == 0);
        assert(pos == payload.bit_pos());
    }

    // A call that leans on the default argument writes bAutoGranted as false:
    // the value bit at 512 is 0. Passing it explicitly true is the same length
    // and only that one bit differs, so the length alone cannot say which one
    // a default call produced.
    {
        const auto by_default = ActionbarCodec::slot_payload({item});
        const auto granted = ActionbarCodec::slot_payload({item}, true);
        const auto withheld = ActionbarCodec::slot_payload({item}, false);
        assert(by_default.bit_pos() == granted.bit_pos());
        assert(granted.bit_pos() == withheld.bit_pos());
        assert(granted.bit_pos() == 513);
        size_t pos = 512;
        assert(ue5::read_bits(granted.data(), granted.byte_size(), pos, 1) == 1);
        size_t other = 512;
        assert(ue5::read_bits(withheld.data(), withheld.byte_size(), other, 1) == 0);
        size_t defaulted = 512;
        assert(ue5::read_bits(by_default.data(), by_default.byte_size(), defaulted, 1) == 0);
        assert(defaulted == by_default.bit_pos());
        // And the whole thing, bit for bit, is the explicit false payload.
        for (size_t bit = 0; bit < by_default.bit_pos(); ++bit)
            assert(ue5::read_bits_at(by_default.data(), by_default.byte_size(), bit, 1) ==
                   ue5::read_bits_at(withheld.data(), withheld.byte_size(), bit, 1));
    }

    // An empty bar: 1 + 16 + 0 + 1 = 18 bits, the count at zero and the bool
    // still written. Nothing about the slot widths reaches in here, which is
    // why the single-slot payload above carries the weight.
    {
        const auto none = ActionbarCodec::slot_payload(std::vector<ActionbarSlot>{}, false);
        assert(none.bit_pos() == 18);
        assert(ActionbarCodec::payload_bits(0) == 18);
        size_t pos = 0;
        assert(ue5::read_bits(none.data(), none.byte_size(), pos, 1) == 1);
        assert(ue5::read_bits(none.data(), none.byte_size(), pos, 16) == 0);
        assert(ue5::read_bits(none.data(), none.byte_size(), pos, 1) == 0);
    }

    // A hand-written call of exactly 498 bits is complete: the reader must take
    // the combo button's four bits out of the last four and stop there, so it
    // neither runs short nor eats the bit behind them. One bit less is short.
    {
        const auto wire = server_set(item);
        assert(wire.bit_pos() == 3 + 32 + 32 + 431); // 498
        const auto whole = ActionbarCodec::decode_slot(wire.data(), wire.bit_pos(), 0);
        assert(whole.bank == 2 && whole.slot == 27);
        assert(whole.use_type == 3 && whole.instigator == 1);
        assert(whole.skill_rank_id == 0x5429e5d406940003ULL);
        assert(whole.item_record_id == 0x5429e6ccf4090071ULL);
        for (size_t part = 0; part < whole.item_guid.size(); ++part)
            assert(whole.item_guid[part] == item.item_guid[part]);
        assert(whole.rarity == 5 && whole.quality == 100);
        assert(whole.combo_button == 13);
        assert(!whole.empty());

        bool short_refused = false;
        try {
            ActionbarCodec::decode_slot(wire.data(), wire.bit_pos() - 1, 0);
        } catch (const std::invalid_argument&) {
            short_refused = true;
        }
        assert(short_refused);
    }

    // The same 498-bit call with one bit of a following field behind it: the
    // combo button is still 13, neither the fifth bit of the combo nor the bit
    // behind it has leaked into it, and the int32 quality is still exactly 100
    // with no bit of the combo button folded into its top end.
    {
        BunchWriter wire = server_set(item);
        wire.write_bit(1); // the next RPC's parameter, which is not this one's
        const auto with_tail = ActionbarCodec::decode_slot(wire.data(), wire.bit_pos(), 0);
        assert(with_tail.quality == 100);
        assert(with_tail.combo_button == 13);
    }

    // Every combo button the enum can hold, on a bar the writer produced and
    // with a bit behind it, so each value has to come back unchanged: 13 needs
    // all four of its bits, 0 must not pick up a neighbour, and the pair
    // 0b1010/0b1011 differ only in the top bit of the field.
    for (int combo = 0; combo <= 13; ++combo) {
        ActionbarSlot probe = item;
        probe.combo_button = static_cast<uint8_t>(combo);
        BunchWriter wire = server_set(probe);
        wire.write_bit(1);
        const auto back = ActionbarCodec::decode_slot(wire.data(), wire.bit_pos(), 0);
        assert(back.quality == 100);
        assert(back.combo_button == static_cast<uint8_t>(combo));
    }

    // A quality that needs its sign bit: the field is a full int32, so -1 comes
    // back as -1 and not as a 33-bit value folded or truncated, and the combo
    // button after it still starts at the next bit.
    {
        ActionbarSlot negative = item;
        negative.quality = -1;
        BunchWriter wire = server_set(negative);
        wire.write_bit(1);
        const auto back = ActionbarCodec::decode_slot(wire.data(), wire.bit_pos(), 0);
        assert(back.quality == -1);
        assert(back.combo_button == 13);
        BunchWriter exact = server_set(negative);
        const auto tight = ActionbarCodec::decode_slot(exact.data(), exact.bit_pos(), 0);
        assert(tight.quality == -1);
        assert(tight.combo_button == 13);
    }

    // The default bAutoGranted bit after several elements: it sits directly
    // behind the last element's 495 bits, at 1502, whatever each element holds.
    {
        std::vector<ActionbarSlot> bar;
        bar.reserve(3);
        for (int i = 0; i < 3; ++i) {
            ActionbarSlot probe = item;
            probe.slot = static_cast<int32_t>(i);
            probe.combo_button = static_cast<uint8_t>(12 + i);
            bar.push_back(probe);
        }
        const auto payload = ActionbarCodec::slot_payload(bar);
        assert(payload.bit_pos() == 1 + 16 + 3 * 495 + 1); // 1503
        size_t pos = 1 + 16 + 3 * 495;
        assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 1) == 0);
        assert(pos == payload.bit_pos());
        // Each element's use data starts 64 bits into the element.
        for (int i = 0; i < 3; ++i) {
            const size_t use_data = 1 + 16 + static_cast<size_t>(i) * 495 + 64;
            size_t at = use_data + 4 + 3 + 64 * 4 + 128 + 4 + 32;
            assert(ue5::read_bits_at(payload.data(), payload.byte_size(), at, 4) ==
                   static_cast<uint64_t>(12 + i));
        }
    }

    std::cout << "test_actionbar_codec_edges: ok\n";
    return 0;
}
