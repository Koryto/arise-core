// The multi-slot call uses the SDK's array of FActionbarSlotRuntimeData
// (GameSystemsPlugin_parameters.hpp:19478), and the same element shape as
// the captured receive payload in test_actionbar_codec.cpp.
#include "features/actionbar/net/actionbar_updates.h"
#include "protocol/emit/bunch_writer.h"
#include "source_pins.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <vector>

using aoc::protocol::emit::ActionbarCodec;
using aoc::protocol::emit::ActionbarSlot;
using aoc::protocol::emit::BunchWriter;
using aoc::net::plan_actionbar_updates;

namespace {

ActionbarSlot ability(int32_t bank, int32_t index, uint64_t id) {
    ActionbarSlot slot;
    slot.bank = bank;
    slot.slot = index;
    slot.use_type = 1;
    slot.ability_id = id;
    return slot;
}

// Handwritten raw element leaves: the array has one presence bit, unlike
// single-slot calls' three parameter bits. Widths are documented in
// ActionbarCodec and pinned against captured bytes in test_actionbar_codec.
BunchWriter multi(const std::vector<ActionbarSlot>& slots, size_t prefix = 0) {
    BunchWriter out;
    out.write_bits(0, static_cast<int>(prefix));
    out.write_bit(1);
    out.write_uint16(static_cast<uint16_t>(slots.size()));
    for (const auto& slot : slots) {
        out.write_int32(slot.bank);
        out.write_int32(slot.slot);
        out.write_bits(slot.use_type, 4);
        out.write_bits(slot.instigator, 3);
        out.write_uint64(slot.ability_id);
        out.write_uint64(slot.skill_rank_id);
        out.write_uint64(slot.pet_command_id);
        out.write_uint64(slot.item_record_id);
        for (const auto word : slot.item_guid) out.write_uint32(word);
        out.write_bits(slot.rarity, 4);
        out.write_int32(slot.quality);
        out.write_bits(slot.combo_button, 4);
    }
    return out;
}

bool refuses(const BunchWriter& data, size_t bits, size_t pos = 0) {
    try { ActionbarCodec::decode_slots(data.data(), bits, pos); }
    catch (const std::invalid_argument&) { return true; }
    return false;
}

} // namespace

int main() {
    auto pet = ability(17, 2, 0x5429e5d3ff670000ULL);
    pet.instigator = 1;
    pet.pet_command_id = 0x5429e5d406940003ULL;
    auto item = ability(3, 26, 0);
    item.use_type = 3;
    item.item_record_id = 0x5429e6ccf4090071ULL;
    item.item_guid = {1, 2, 3, 4};
    item.rarity = 5;
    item.quality = 100;
    item.combo_button = 13;
    ActionbarSlot clear;
    clear.bank = pet.bank;
    clear.slot = pet.slot;
    const auto wire = multi({pet, item, clear}, 5);
    assert(wire.bit_pos() == 5 + 17 + 3 * 495);
    const auto decoded = ActionbarCodec::decode_slots(wire.data(), wire.bit_pos(), 5);
    assert(decoded.size() == 3);
    assert(decoded[0].bank == 17 && decoded[0].slot == 2 && decoded[0].instigator == 1);
    assert(decoded[0].ability_id == pet.ability_id && decoded[0].pet_command_id == pet.pet_command_id);
    assert(decoded[1].bank == 3 && decoded[1].slot == 26 && decoded[1].item_guid == item.item_guid);
    assert(decoded[1].item_record_id == item.item_record_id && decoded[1].quality == 100);
    assert(decoded[1].rarity == 5 && decoded[1].combo_button == 13);
    assert(decoded[2].empty() && decoded[2].same_place(pet));

    const auto plan = plan_actionbar_updates({}, decoded);
    assert(plan.refused == 0 && plan.bar.size() == 1 && plan.bar[0].same_place(item));
    assert(plan.accepted.size() == 2 && plan.accepted[0].empty());

    // Absent and written-empty arrays both make no changes.
    BunchWriter absent;
    absent.write_bit(0);
    assert(ActionbarCodec::decode_slots(absent.data(), absent.bit_pos(), 0).empty());
    const auto empty = multi({});
    assert(ActionbarCodec::decode_slots(empty.data(), empty.bit_pos(), 0).empty());
    assert(refuses(empty, 0));
    assert(refuses(empty, 1));
    assert(refuses(wire, wire.bit_pos() - 1, 5));
    assert(refuses(wire, 5 + 17 + 495, 5));
    BunchWriter huge;
    huge.write_bit(1);
    huge.write_uint16(static_cast<uint16_t>(ActionbarCodec::kMaxSlots + 1));
    assert(refuses(huge, huge.bit_pos()));

    // Bad entries are skipped, and the same place has its last accepted
    // value. The plan leaves the original bar alone until the caller adopts it.
    const auto held = ability(0, 0, 10);
    const std::vector<ActionbarSlot> original{held};
    auto negative = ability(-1, 3, 20);
    auto replacement = ability(0, 0, 30);
    const std::vector<ActionbarSlot> mixed{negative, pet, replacement, item, clear};
    const auto changed = plan_actionbar_updates(original, mixed);
    assert(original.size() == 1 && original[0].ability_id == 10);
    assert(changed.refused == 1 && changed.bar.size() == 2);
    assert(changed.bar[0].ability_id == 30 && changed.bar[1].same_place(item));
    assert(changed.accepted.size() == 3 && changed.accepted[0].empty());

    // At capacity, a replacement still works. A clear frees a place for a
    // later new slot, while a new slot before that clear is refused.
    std::vector<ActionbarSlot> full;
    for (size_t i = 0; i < ActionbarCodec::kMaxSlots; ++i)
        full.push_back(ability(0, static_cast<int32_t>(i), i + 1));
    auto next = ability(4, 0, 900);
    auto remove = full.back();
    remove.use_type = 0;
    remove.ability_id = 0;
    const std::vector<ActionbarSlot> at_capacity{next, replacement, remove, next};
    const auto capacity = plan_actionbar_updates(full, at_capacity);
    assert(capacity.refused == 1 && capacity.bar.size() == ActionbarCodec::kMaxSlots);
    assert(capacity.bar.front().ability_id == 30 && capacity.bar.back().same_place(next));
    assert(full.front().ability_id == 1);
    const auto limit_wire = multi(full);
    assert(ActionbarCodec::decode_slots(limit_wire.data(), limit_wire.bit_pos(), 0).size() == full.size());

    // The actual server needs a database. Pin the dispatcher and shared
    // save path so a working codec/planner cannot mask a log-only RPC.
    const auto code = source_pins::without_comments(source_pins::read_source(
        std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/game_server.cpp"));
    const auto route = source_pins::between(code,
        "else if (channel == 3 && field == kServerSetActionbar)",
        "else if (channel == 3 && field == aoc::protocol::emit::NodeSummaryCodec::kRequestField)",
        "the multi-slot action bar request reaches its handler");
    source_pins::pin(source_pins::has(route, "config_.native_mode && !is_relay_mode()") &&
                     source_pins::has(route, "handle_actionbar_slot(cs, addr, client_key, data, pos, payload_bits, true)"),
                     "native multi-slot action bar requests apply their slots instead of only logging them");
    const auto handler = source_pins::between(code, "void GameServer::handle_actionbar_slot(",
        "void GameServer::send_actionbar(", "single and multi-slot action bar requests share a save");
    source_pins::pin(source_pins::has(handler, "if (multiple) slots = emit::ActionbarCodec::decode_slots") &&
                     source_pins::occurrences(handler, "stored_.save_actionbar(") == 1 &&
                     source_pins::in_order(handler, "plan_actionbar_updates(bar, slots)", "bar = std::move(updates.bar)"),
                     "the whole decoded batch is planned before adoption and stored once");

    std::cout << "test_actionbar_updates: array decoding, request order, clears and capacity pass\n";
}
