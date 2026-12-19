// The action bar slot on the wire and in the store (docs/abilities.md).
#include "net/character/actionbar_firing.h"
#include "net/character/character_actionbar_store.h"
#include "protocol/emit/actionbar_codec.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"
#include "world/dropped_crates.h"
#undef NDEBUG
#include <cassert>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using aoc::net::CharacterActionbarStore;
using aoc::protocol::emit::ActionbarCodec;
using aoc::protocol::emit::ActionbarSlot;

int main() {
    ActionbarSlot ability;
    ability.bank = 1;
    ability.slot = 3;
    ability.use_type = 1; // EActionbarUseType::Ability
    ability.instigator = 0;
    ability.ability_id = 0x5429e5d3ff670000ULL;
    ability.combo_button = 0;
    assert(!ability.empty());

    ActionbarSlot item;
    item.bank = 1;
    item.slot = 4;
    item.use_type = 3; // Item
    item.item_record_id = 0x5429e50c59040156ULL;
    item.item_guid = {1, 2, 3, 4};
    item.rarity = 5;
    item.quality = 100;

    // The payload the server sends back: the array's written bit, the count,
    // every slot, and the bool, which carries no written bit of its own.
    const auto payload = ActionbarCodec::slot_payload({ability, item}, false);
    assert(ActionbarCodec::kSlotBits == 32 + 32 + ActionbarCodec::kUseDataBits);
    assert(payload.bit_pos() == 1 + 16 + 2 * ActionbarCodec::kSlotBits + 1);
    assert(payload.bit_pos() == ActionbarCodec::payload_bits(2));
    size_t pos = 0;
    assert(ue5::read_bits(payload.data(), 512, pos, 1) == 1);
    assert(ue5::read_bits(payload.data(), 512, pos, 16) == 2);

    // Every element: both indices and then the use data, no per-field bits.
    for (const auto& expected : {ability, item}) {
        assert(static_cast<int32_t>(ue5::read_bits(payload.data(), 4096, pos, 32)) == expected.bank);
        assert(static_cast<int32_t>(ue5::read_bits(payload.data(), 4096, pos, 32)) == expected.slot);
        assert(ue5::read_bits(payload.data(), 4096, pos, ActionbarCodec::kUseTypeBits) == expected.use_type);
        pos += ActionbarCodec::kUseDataBits - ActionbarCodec::kUseTypeBits;
    }
    assert(ue5::read_bits(payload.data(), 4096, pos, 1) == 0); // bAutoGranted, value only
    assert(pos == payload.bit_pos());
    assert(ActionbarCodec::slot_payload({ability, item}, true).bit_pos() == payload.bit_pos());

    // An empty slot is how the client says "I cleared this one".
    ActionbarSlot cleared;
    cleared.bank = 1;
    cleared.slot = 3;
    assert(cleared.empty() && cleared.same_place(ability) && !cleared.same_place(item));
    bool refused = false; // a truncated parameter block is refused, not guessed
    try { ActionbarCodec::decode_slot(payload.data(), 8, 0); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);

    // The captured drags: an ability on the first slot, both indices at
    // their default, and an item on the second, whose index is written.
    {
        const auto bytes = [](const std::string& hex) {
            std::vector<uint8_t> out;
            for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
            return out;
        };
        const auto first = bytes("1400009cfd4f97a7500d00501a5097a750010000000000000000000000000000000000000000000000000000000000000000000000000000");
        const auto on_first_slot = ActionbarCodec::decode_slot(first.data(), first.size() * 8, 0);
        assert(on_first_slot.slot == 0 && on_first_slot.bank == 0);
        assert(on_first_slot.use_type == 2); // EActionbarUseType::Skill
        assert(on_first_slot.ability_id == 0x5429e5d3ff670000ULL);
        assert(on_first_slot.skill_rank_id == 0x5429e5d406940003ULL);
        const auto second = bytes("060000001c000000000000000000000000000000000000000000000000c40124d0339ba750351e7a5bbd96b31a1bdfa3f0444850c0141900000000");
        const auto on_second_slot = ActionbarCodec::decode_slot(second.data(), second.size() * 8, 0);
        assert(on_second_slot.bank == 0 && on_second_slot.slot == 1 && on_second_slot.use_type == 3); // Item
        assert(on_second_slot.item_record_id == 0x5429e6ccf4090071ULL);
        assert(on_second_slot.rarity == 5 && on_second_slot.quality == 100);
    }

    // The Drop Crate button retail puts on the bar when a node crate is packed (docs/trading.md, "The Drop
    // Crate button"): ClientReceiveActionbarSlotPayload, field 213, 513 bits, which is payload_bits(1), sent
    // twice with the same bits. Kal Torhum's Market pack, capture
    // Inventory__aoc_inventory_CRAFT_item_Commodity_CRATE (trading.zip 02_crates/craft_commodity_crate): at
    // pkt1122 (14199 ms, after the fee's 266) and at pkt1124 (14207 ms, after the crate's Add), lines 38 and 43
    // of design generator.
    // The characters below are the "bits" of that packet's 213 record in the capture's .rpc.jsonl, which
    // `python3 design generator <capture>.jsonl` writes: 0s and 1s in wire order, LSB first,
    // as the .bits fixtures are. The two records are the same string (compared when it was taken); the line
    // breaks are the layout's, not the capture's, and the joined string is the capture's.
    {
        const std::string captured =
            // the array parameter is written
            "1"
            // the array's element count: 1
            "1000000000000000"
            // BankIndex: 2
            "01000000000000000000000000000000"
            // SlotIndex: 11
            "11010000000000000000000000000000"
            // EActionbarUseType: 1, Ability
            "1000"
            // EActionbarInstigator: 0, Player
            "000"
            // AbilityId: 0x5429e8494c3b0154, General_DropCrate
            "0010101010000000110111000011001010010010000101111001010000101010"
            // SkillRankId: 0
            "0000000000000000000000000000000000000000000000000000000000000000"
            // PetCommandId: 0
            "0000000000000000000000000000000000000000000000000000000000000000"
            // ItemRecordId: 0
            "0000000000000000000000000000000000000000000000000000000000000000"
            // the item's FGuid, part 1: 0
            "00000000000000000000000000000000"
            // the item's FGuid, part 2: 0
            "00000000000000000000000000000000"
            // the item's FGuid, part 3: 0
            "00000000000000000000000000000000"
            // the item's FGuid, part 4: 0
            "00000000000000000000000000000000"
            // Rarity: 0
            "0000"
            // Quality: 0
            "00000000000000000000000000000000"
            // ComboButton: 0
            "0000"
            // bAutoGranted: true, a bool's value bit alone
            "1";
        assert(captured.size() == 513);
        assert(captured.size() == ActionbarCodec::payload_bits(1));
        std::vector<uint8_t> wire((captured.size() + 7) / 8, 0);
        for (size_t i = 0; i < captured.size(); ++i) {
            assert(captured[i] == '0' || captured[i] == '1');
            if (captured[i] == '1') wire[i / 8] |= static_cast<uint8_t>(1u << (i % 8));
        }

        // The codec writes it: General_DropCrate on bank 2 slot 11, as a player's ability, bAutoGranted true.
        ActionbarSlot drop_crate;
        drop_crate.bank = 2;
        drop_crate.slot = 11;
        drop_crate.use_type = aoc::net::kActionbarUseAbility;
        drop_crate.instigator = ActionbarCodec::kInstigatorPlayer;
        drop_crate.ability_id = aoc::world::kDropCrateAbility;
        const auto written = ActionbarCodec::slot_payload({drop_crate}, true);
        assert(written.bit_pos() == captured.size());
        size_t first_difference = captured.size();
        for (size_t i = 0; i < captured.size() && first_difference == captured.size(); ++i) {
            const auto bit = ue5::read_bits_at(written.data(), written.byte_size(), i, 1);
            if (bit != static_cast<uint64_t>(captured[i] - '0')) first_difference = i;
        }
        if (first_difference != captured.size())
            std::cerr << "[FAIL] the 213 differs from the capture at bit " << first_difference << '\n';
        assert(first_difference == captured.size());

        // And the capture reads back, field by field, to its last bit.
        aoc::protocol::emit::RpcParameterReader in(wire.data(), captured.size(), 0);
        const auto count = in.array_count();
        assert(count && *count == 1);
        assert(static_cast<int32_t>(in.leaf(32)) == 2);  // BankIndex
        assert(static_cast<int32_t>(in.leaf(32)) == 11); // SlotIndex
        assert(in.leaf(ActionbarCodec::kUseTypeBits) == aoc::net::kActionbarUseAbility);
        assert(in.leaf(ActionbarCodec::kInstigatorBits) == ActionbarCodec::kInstigatorPlayer);
        assert(in.leaf(64) == aoc::world::kDropCrateAbility); // 0x5429e8494c3b0154
        assert(in.leaf(64) == 0);                              // SkillRankId
        assert(in.leaf(64) == 0);                              // PetCommandId
        assert(in.leaf(64) == 0);                              // ItemRecordId
        for (int part = 0; part < 4; ++part) assert(in.leaf(32) == 0); // the item's FGuid
        assert(in.leaf(ActionbarCodec::kRarityBits) == 0);
        assert(in.leaf(32) == 0);                              // Quality
        assert(in.leaf(ActionbarCodec::kComboBits) == 0);
        assert(in.boolean());                                  // bAutoGranted
        assert(in.position() == captured.size());
    }

    // This pins the codec-level boundary that handle_actionbar_slot's
    // `bar.size() >= kMaxSlots` refusal and push_actionbar's
    // `bar.size() > kMaxSlots` guard (both game_server.h) are built around:
    // kMaxSlots slots still encode, and one more is exactly what
    // slot_payload throws on. It does not drive those two guards themselves
    // -- GameServer needs a live Postgres to construct (the same reason
    // test_npc_stats.cpp gives for not building one), so there is no
    // handler-level harness to send a crafted 513-slot bar through here.
    // What this proves is that the limit the guards compare against is the
    // limit the codec actually enforces; if kMaxSlots itself drifted, this
    // is what would catch a boundary the guards no longer match.
    {
        std::vector<ActionbarSlot> full;
        full.reserve(ActionbarCodec::kMaxSlots);
        for (size_t i = 0; i < ActionbarCodec::kMaxSlots; ++i) {
            ActionbarSlot slot;
            slot.bank = 0;
            slot.slot = static_cast<int32_t>(i);
            slot.use_type = 1;
            slot.ability_id = 0x5429e5d3ff670000ULL + i;
            full.push_back(slot);
        }
        const auto at_limit = ActionbarCodec::slot_payload(full);
        assert(at_limit.bit_pos() == ActionbarCodec::payload_bits(ActionbarCodec::kMaxSlots));

        full.push_back(full.back());
        full.back().slot = static_cast<int32_t>(ActionbarCodec::kMaxSlots); // one past the cap, its own place
        bool over_cap_refused = false;
        try { ActionbarCodec::slot_payload(full); } catch (const std::invalid_argument&) { over_cap_refused = true; }
        assert(over_cap_refused);
    }

    // A skill dragged out of the tree is handed back as the ability it grants
    // (net/character/actionbar_firing.h): the client presses a use type 2
    // slot only for a rank it holds. The live drag of 2026-09-30, kenwaysmage:
    // Mage_PrismaticBeam on bank 0 slot 1 with its tree rank.
    {
        ActionbarSlot beam;
        beam.bank = 0;
        beam.slot = 1;
        beam.use_type = aoc::net::kActionbarUseSkill;
        beam.ability_id = 0x5429e62bd6280034ULL;    // Mage_PrismaticBeam
        beam.skill_rank_id = 0x5429e62f9efa1946ULL; // its rank, 10 points, not auto-granted
        assert(aoc::net::is_skill_slot(beam));
        const auto fired = aoc::net::firing_slot(beam);
        assert(fired.use_type == aoc::net::kActionbarUseAbility);
        assert(fired.ability_id == beam.ability_id && fired.skill_rank_id == 0);
        assert(fired.same_place(beam) && fired.instigator == beam.instigator);
        assert(!aoc::net::is_skill_slot(fired));
        assert(aoc::net::firing_slot(fired).use_type == aoc::net::kActionbarUseAbility); // idempotent

        // Nothing else is touched: an ability, an item, a cleared place, and a
        // skill slot that names no ability all go out as they came.
        ActionbarSlot rank_only;
        rank_only.use_type = aoc::net::kActionbarUseSkill;
        rank_only.skill_rank_id = beam.skill_rank_id;
        for (const auto& other : {ability, item, cleared, rank_only}) {
            const auto same = aoc::net::firing_slot(other);
            assert(same.use_type == other.use_type && same.ability_id == other.ability_id);
            assert(same.skill_rank_id == other.skill_rank_id && same.item_record_id == other.item_record_id);
        }

        // The whole-bar translation is the per-slot one, place by place.
        const auto bar = aoc::net::firing_slots({ability, beam, item});
        assert(bar.size() == 3);
        assert(bar[0].use_type == 1 && bar[0].ability_id == ability.ability_id);
        assert(bar[1].use_type == 1 && bar[1].ability_id == beam.ability_id && bar[1].skill_rank_id == 0);
        assert(bar[2].use_type == 3 && bar[2].item_record_id == item.item_record_id);

        // The one-slot payload the handler sends back: one element, use type 1,
        // the ability id, no rank, and bAutoGranted false.
        const auto one = ActionbarCodec::slot_payload({fired});
        assert(one.bit_pos() == ActionbarCodec::payload_bits(1));
        size_t at = 0;
        assert(ue5::read_bits(one.data(), 4096, at, 1) == 1);
        assert(ue5::read_bits(one.data(), 4096, at, 16) == 1);
        assert(static_cast<int32_t>(ue5::read_bits(one.data(), 4096, at, 32)) == 0);
        assert(static_cast<int32_t>(ue5::read_bits(one.data(), 4096, at, 32)) == 1);
        assert(ue5::read_bits(one.data(), 4096, at, ActionbarCodec::kUseTypeBits) == 1);
        assert(ue5::read_bits(one.data(), 4096, at, ActionbarCodec::kInstigatorBits) == 0);
        assert(ue5::read_bits(one.data(), 4096, at, 64) == beam.ability_id);
        assert(ue5::read_bits(one.data(), 4096, at, 64) == 0); // SkillRankId
        at = one.bit_pos() - 1;
        assert(ue5::read_bits(one.data(), 4096, at, 1) == 0); // bAutoGranted
    }

    // Clearing bank 16 (`kPetBar`) for both player and pet instigators (#1703):
    // array written (1) + count 2 (16) + 2 * instigator (3 each) + bar written (1) + bar 16 (5) = 29 bits.
    {
        const auto clear = ActionbarCodec::clear_for_instigators(
            {ActionbarCodec::kInstigatorPlayer, ActionbarCodec::kInstigatorPet}, ActionbarCodec::kPetBar);
        assert(clear.bit_pos() == 1 + 16 + 2 * ActionbarCodec::kInstigatorBits + 1 + ActionbarCodec::kBarTypeBits);
        size_t at = 0;
        assert(ue5::read_bits(clear.data(), 64, at, 1) == 1);
        assert(ue5::read_bits(clear.data(), 64, at, 16) == 2);
        assert(ue5::read_bits(clear.data(), 64, at, ActionbarCodec::kInstigatorBits) == ActionbarCodec::kInstigatorPlayer);
        assert(ue5::read_bits(clear.data(), 64, at, ActionbarCodec::kInstigatorBits) == ActionbarCodec::kInstigatorPet);
        assert(ue5::read_bits(clear.data(), 64, at, 1) == 1);
        assert(ue5::read_bits(clear.data(), 64, at, ActionbarCodec::kBarTypeBits) == ActionbarCodec::kPetBar);
        assert(at == clear.bit_pos());
    }

    // The store keeps the bar across restarts.
    const auto path = std::filesystem::temp_directory_path() / "aoc-test-actionbar.json";
    std::filesystem::remove(path);
    {
        CharacterActionbarStore store(path);
        assert(store.load("nobody").empty());
        store.save("legatum", {ability, item});
        const auto back = store.load("legatum");
        assert(back.size() == 2);
        assert(back[0].ability_id == ability.ability_id && back[0].bank == 1 && back[0].slot == 3);
        assert(back[1].item_record_id == item.item_record_id && back[1].item_guid == item.item_guid);
        assert(back[1].rarity == 5 && back[1].quality == 100);
        store.save("legatum", {}); // an emptied bar clears the entry
        assert(store.load("legatum").empty());
    }
    {
        CharacterActionbarStore reopened(path); // a second store reads the same file
        assert(reopened.load("legatum").empty());
    }
    std::filesystem::remove(path);
    std::cout << "test_actionbar_codec: ok\n";
    return 0;
}
