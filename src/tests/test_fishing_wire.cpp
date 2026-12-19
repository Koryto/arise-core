// AFK fishing's wire, bit for bit against retail (docs/fishing.md "The wire"): every message an AFK fishing
// session sends, built by the code fishing.inl sends it with, against the 24 captured_fishing_* fixtures
// (src/protocol/tools, three protocol observations: tank, lvl39, coa).
//
// The fixtures' bits are LSB-first; each .json names its capture, packet and what the bits are -- a content
// block's payload ([field SerializeInt][SIP size][data]...) or an RPC's parameter payload.
#include "net/rpc/net_function_table.h"
#include "net/server_cast.h"
#include "protocol/emit/ability_trigger_codec.h"
#include "protocol/emit/active_ability_codec.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/effect_instance_codec.h"
#include "protocol/emit/item_durability_codec.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/level_up_effects_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "world/fishing/fishing_ids.h"
#include "world/fishing/fishing_wire.h"
#undef NDEBUG
#include <array>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

using namespace aoc::protocol::emit;
namespace fishing = aoc::world::fishing;

namespace {

struct Fixture {
    std::vector<uint8_t> bytes;
    size_t bits = 0;
    nlohmann::json meta;
};

Fixture fixture(const std::string& name) {
    const std::filesystem::path base =
        std::filesystem::path(AOC_REPO_ROOT) / "src" / "protocol" / "tools" / ("captured_fishing_" + name);
    Fixture f;
    std::ifstream bin(base.string() + ".bin", std::ios::binary);
    assert(bin && "fixture .bin missing");
    f.bytes.assign(std::istreambuf_iterator<char>(bin), std::istreambuf_iterator<char>());
    std::ifstream json(base.string() + ".json");
    assert(json && "fixture .json missing");
    f.meta = nlohmann::json::parse(json);
    f.bits = f.meta.at("num_bits").get<size_t>();
    assert(f.bytes.size() * 8 >= f.bits);
    return f;
}

int bit_of(const uint8_t* data, size_t at) { return (data[at / 8] >> (at % 8)) & 1; }

// The bits [a_at, a_at + n) of `a` that differ from [b_at, b_at + n) of `b`.
std::vector<size_t> differing(const uint8_t* a, size_t a_at, const uint8_t* b, size_t b_at, size_t n) {
    std::vector<size_t> out;
    for (size_t i = 0; i < n; ++i)
        if (bit_of(a, a_at + i) != bit_of(b, b_at + i)) out.push_back(i);
    return out;
}

// One FastArray delta inside a block payload ([field][SIP size][lead][key][base][#del][#chg][del...][rid][item]),
// for the first field numbered `field`: where its first changed item's bits start and how many there are.
struct Delta {
    uint32_t key = 0, base = 0, rid = 0;
    int lead = 0;
    std::vector<uint32_t> deleted;
    uint32_t changed = 0;
    size_t item_at = 0, item_bits = 0;
};

Delta delta_in(const uint8_t* data, size_t bytes, size_t at, size_t end, uint32_t field_max, uint32_t field) {
    while (at < end) {
        const auto number = ue5::read_serialize_int(data, bytes, at, field_max);
        const auto size = static_cast<size_t>(ue5::read_sip(data, bytes, at));
        const auto data_start = at;
        if (number == field) {
            Delta d;
            d.lead = static_cast<int>(ue5::read_bits(data, bytes, at, 1));
            d.key = static_cast<uint32_t>(ue5::read_bits(data, bytes, at, 32));
            d.base = static_cast<uint32_t>(ue5::read_bits(data, bytes, at, 32));
            const auto deleted = static_cast<uint32_t>(ue5::read_bits(data, bytes, at, 32));
            d.changed = static_cast<uint32_t>(ue5::read_bits(data, bytes, at, 32));
            for (uint32_t i = 0; i < deleted; ++i) d.deleted.push_back(static_cast<uint32_t>(ue5::read_bits(data, bytes, at, 32)));
            if (d.changed) {
                d.rid = static_cast<uint32_t>(ue5::read_bits(data, bytes, at, 32));
                d.item_at = at;
                d.item_bits = data_start + size - at;
            }
            return d;
        }
        at = data_start + size;
    }
    assert(false && "field not in the block");
    return {};
}

// The same, in a block this server built: [0][0][guid 64][server 32][randomizer 32][1][SIP length][payload].
Delta delta_in_block(const BunchWriter& block, uint32_t field_max, uint32_t field) {
    size_t at = 2 + 64 + 32 + 32 + 1;
    const auto bytes = block.byte_size();
    const auto length = static_cast<size_t>(ue5::read_sip(block.data(), bytes, at));
    return delta_in(block.data(), bytes, at, at + length, field_max, field);
}

// Our item, encoded as fishing.inl sends it, against a fixture's item: every bit after the replication id.
void same_ability_item(const ActiveAbility& ours, uint32_t item_id, const std::string& name) {
    const auto f = fixture(name);
    const auto theirs = delta_in(f.bytes.data(), f.bytes.size(), 0, f.bits, 32, ActiveAbilityCodec::kActiveAbilitiesField);
    const auto block = ActiveAbilityCodec::active_ability(0x10000fe, 7, item_id, ours);
    const auto mine = delta_in_block(block, ActiveAbilityCodec::kFieldMax, ActiveAbilityCodec::kActiveAbilitiesField);
    assert(mine.rid == item_id);
    if (mine.item_bits != theirs.item_bits || !differing(block.data(), mine.item_at, f.bytes.data(), theirs.item_at,
                                                         theirs.item_bits).empty()) {
        std::cerr << name << ": " << mine.item_bits << " vs " << theirs.item_bits << " item bits differ\n";
        assert(false);
    }
}

}  // namespace

int main() {
    // ---- 1. ClientUpdateItemDurability (302): the rod's wear, every cycle ----------------------------------------
    assert(aoc::net::rpc::NetFunctionTable::index_of(ItemDurabilityCodec::kFunction,
                                                     aoc::net::rpc::NetFunctionTable::Cache::Controller) ==
           ItemDurabilityCodec::kField);
    {
        struct Case { const char* name; ObjectReference container; std::array<uint32_t, 4> guid; float durability; };
        const std::array<uint32_t, 4> tank_rod{0x3f3ba8e4, 0x89194497, 0x90d3c973, 0x5a8d3491};
        const Case cases[] = {
            {"durability_302_tank_pkt1203", {641560, 21, 777886057}, tank_rod, 94.0f},
            {"durability_302_tank_pkt2531", {641560, 21, 777886057}, tank_rod, 93.0f},
            {"durability_302_lvl39_pkt15726", {641560, 21, 777886057}, tank_rod, 56.0f},
            {"durability_302_coa_pkt1589", {598228, 11, 1490767946}, {0xbfce23cc, 0x38614bde, 0xa1d46efc, 0x55193826}, 164.0f},
        };
        for (const auto& c : cases) {
            const auto f = fixture(c.name);
            ItemDurability entry;
            entry.item_guid = c.guid;
            entry.slot = fishing::kFishingRodSlot;
            entry.durability = c.durability;
            const auto ours = ItemDurabilityCodec::parameters(c.container, {entry});
            assert(ours.bit_pos() == ItemDurabilityCodec::kOneItemBits && f.bits == ItemDurabilityCodec::kOneItemBits);
            assert(differing(ours.data(), 0, f.bytes.data(), 0, f.bits).empty());
            const auto back = ItemDurabilityCodec::decode(f.bytes.data(), f.bits);
            assert(back.container.object_id == c.container.object_id && back.container.server_id == c.container.server_id
                   && back.container.randomizer == c.container.randomizer);
            assert(back.items.size() == 1 && back.items[0] == entry);
        }
    }

    // ---- 2. The use's item: confirmation, LoopEnd, AbilityEnd, the end -------------------------------------------
    {
        const ObjectReference pawn{641550, 21, 777886057};
        const ObjectReference montage{0xf06760466035cf49ULL, 0, 0};
        const auto confirmation = fishing::fishing_confirmation(349, pawn, montage, 647);
        assert(confirmation.branch_predicted && confirmation.cast_duration == 0.0f && !confirmation.may_jump);
        same_ability_item(confirmation, 337, "confirm_tank_pkt93");
        // The confirmation's own block deletes the previous use's item in retail (336) -- this server ends that
        // one by itself first (`end_ability`), as confirm_ability does; only the new item is compared.
        {
            const auto f = fixture("confirm_tank_pkt93");
            const auto d = delta_in(f.bytes.data(), f.bytes.size(), 0, f.bits, 32, ActiveAbilityCodec::kActiveAbilitiesField);
            assert(d.deleted.size() == 1 && d.deleted[0] == 336 && d.rid == 337 && d.key == 10 && d.base == 9);
        }
        const auto loop1 = fishing::fishing_jump(confirmation, fishing::kLoopEndSection, 648);
        assert(!loop1.branch_predicted && loop1.may_jump && loop1.montage_position == 11.166666f);
        same_ability_item(loop1, 337, "loopend_tank_pkt945");
        same_ability_item(fishing::fishing_jump(loop1, fishing::kLoopEndSection, 649), 337, "loopend_tank_pkt2249");
        const auto end = fishing::fishing_jump(loop1, fishing::kAbilityEndSection, 675);
        assert(end.montage_position == 23.805052f);
        same_ability_item(end, 337, "abilityend_tank_pkt36682");
        // The end item: ServerCasts::ended, what end_ability sends for a remembered server cast.
        const auto ended = aoc::net::ServerCasts::ended(end, 676);
        assert(ended.montage.empty() && ended.montage_position == end.montage_position && ended.may_jump);
        same_ability_item(ended, 337, "end_null_tank_pkt36797");
        // The other character's session (coa, Kal Torhum): instance 1002, its own pawn.
        const auto coa = fishing::fishing_confirmation(1002, {598218, 11, 1490767946}, montage, 1952);
        same_ability_item(fishing::fishing_jump(coa, fishing::kLoopEndSection, 1953), 989, "loopend_coa_pkt1201");
    }

    // ---- 3. Fishing_Buff, on with no clock and off at the end ----------------------------------------------------
    {
        const auto f = fixture("buff_add_tank_pkt93");
        const auto theirs = delta_in(f.bytes.data(), f.bytes.size(), 0, f.bits, EffectInstanceCodec::kFieldMax,
                                     EffectInstanceCodec::kCurrentEffectsField);
        assert(theirs.rid == 62);
        // The start time is the server's clock at the confirmation: taken from the fixture, bit for bit.
        size_t at = theirs.item_at + 128;
        const auto start_bits = ue5::read_bits(f.bytes.data(), f.bytes.size(), at, 64);
        double start = 0;
        std::memcpy(&start, &start_bits, sizeof start);
        EffectInstance buff;
        buff.instance_id = 338;
        buff.record_id = fishing::kFishingBuff;
        buff.start_time = start;
        buff.duration = EffectInstanceCodec::kEndless;
        buff.tick_time = 0.0f;
        buff.stacks = 1;
        buff.instigator = {0xc8f6179a, 0x25004886, 0x91ddc4fd, 0x1fb14371};
        buff.source = buff.instigator;
        const auto block = EffectInstanceCodec::current_effect(0x10000fe, 7, 62, buff);
        const auto mine = delta_in_block(block, EffectInstanceCodec::kFieldMax, EffectInstanceCodec::kCurrentEffectsField);
        assert(mine.item_bits == theirs.item_bits);
        assert(differing(block.data(), mine.item_at, f.bytes.data(), theirs.item_at, theirs.item_bits).empty());

        const auto off = fixture("buff_remove_tank_pkt36687");
        const auto removed = delta_in(off.bytes.data(), off.bytes.size(), 0, off.bits, EffectInstanceCodec::kFieldMax,
                                      EffectInstanceCodec::kCurrentEffectsField);
        const auto ours = delta_in_block(EffectInstanceCodec::effect_ended(0x10000fe, 9, 62), EffectInstanceCodec::kFieldMax,
                                         EffectInstanceCodec::kCurrentEffectsField);
        assert(removed.deleted == std::vector<uint32_t>{62} && removed.changed == 0);
        assert(ours.deleted == removed.deleted && ours.changed == 0);
    }

    // ---- 4. The node-XP line on a catch (Wildport, 28) -----------------------------------------------------------
    {
        const auto f = fixture("node_xp_115_tank_pkt2532");
        Callout callout;
        callout.localized_table = "Node";
        callout.localized_key = "PlayerNodeExperience";
        callout.format_args = {{"NodeName", "Wildport"}, {"ExpAmount", "28"}};
        callout.type = 0;
        callout.chat_category = 48;
        callout.creation_ticks = 639057593549430000ULL;
        callout.key = {0x27d04f16, 0x572d4c89, 0xb3ac1b65, 0x587eced4};
        const auto ours = CalloutCodec::added(2, 0, 1, callout);
        assert(ours.bit_pos() == f.bits && f.bits == 1956);
        assert(differing(ours.data(), 0, f.bytes.data(), 0, f.bits).empty());
        // The empty cast's line (INFERRED, retail sends none): a General callout, the bag-full line's shape.
        Callout empty;
        empty.message = "Not even a nibble...";
        assert(empty.type == 1 && empty.chat_category == 2);
        assert(CalloutCodec::added(4, 2, 2, empty).bit_pos() > 0);
    }

    // ---- 5. The fish into the bags: the 236 Add with its "Acquired" toast ---------------------------------------
    {
        struct Case { const char* name; uint64_t item; uint32_t quality; uint8_t rarity; const char* display; };
        const Case cases[] = {
            {"fish_236_tank_pkt2531", 0x5429e7fe60e40003ULL, 1, 0, "Striped Barrelfish"},
            {"fish_236_lvl39_pkt15726", 0x5429e7fe60900002ULL, 6, 1, "Starfish"},
            {"fish_236_coa_pkt12099", 0x5429e7fe6648000bULL, 1, 0, "Frostflash"},
        };
        for (const auto& c : cases) {
            const auto f = fixture(c.name);
            size_t pos = 0;
            const auto event = ItemStorageEventCodec::decode(f.bytes.data(), f.bits, pos);
            assert(pos == f.bits);
            assert(event.event_type == static_cast<uint8_t>(ItemStorageEventCodec::EventType::Add));
            assert(event.item && event.item->instance.variant.item_id == c.item && event.item->quality == c.quality);
            assert(event.loot && event.loot->type == LootCalloutWire::kLoot && event.loot->quantity == 1);
            assert(event.loot->text == ItemStorageEventCodec::loot_text("Acquired", ItemStorageEventCodec::rarity_style(c.rarity),
                                                                        c.item, c.quality, 0.0f, c.display, 1));
            const auto again = ItemStorageEventCodec::encode(event);
            assert(again.bit_pos() == f.bits);
            assert(differing(again.data(), 0, f.bytes.data(), 0, f.bits).empty());
        }
    }

    // ---- 6. The press: an ordinary ServerTriggerAbility ----------------------------------------------------------
    {
        const auto known = [](uint64_t id) { return id == fishing::kEconomyFishingCast; };
        const auto tank = fixture("trigger_tank_pkt89");
        auto trigger = AbilityTriggerCodec::decode(tank.bytes.data(), tank.bytes.size(), 0, tank.bits, known);
        assert(trigger && trigger->ability_id == fishing::kEconomyFishingCast);
        assert(trigger->client_instance_id == 349 && trigger->animation_index == 0 && !trigger->has_location);
        const auto coa = fixture("trigger_coa_pkt78");
        trigger = AbilityTriggerCodec::decode(coa.bytes.data(), coa.bytes.size(), 0, coa.bits, known);
        assert(trigger && trigger->ability_id == fishing::kEconomyFishingCast);
        assert(trigger->client_instance_id == coa.meta.at("client_instance_id").get<int32_t>());
        assert(trigger->animation_index == 0 && !trigger->has_location);
    }

    // ---- 7. Fishing 38 -> 39 on a catch: the level-up effect -----------------------------------------------------
    {
        const auto f = fixture("level_up_91_lvl39_pkt14699");
        const auto ours = LevelUpEffectsCodec::parameters(fishing::kFishingLevelingType, 39);
        assert(ours.bit_pos() == f.bits);
        assert(differing(ours.data(), 0, f.bytes.data(), 0, f.bits).empty());
    }

    // ---- 8. The XP the catches paid (pins of the retail numbers docs/fishing.md quotes) --------------------------
    {
        const auto fishing_xp = [](const std::string& name) {
            const auto f = fixture(name);
            const auto d = delta_in(f.bytes.data(), f.bytes.size(), 0, f.bits, 11, 2);
            size_t at = d.item_at;
            const auto type = ue5::read_bits(f.bytes.data(), f.bytes.size(), at, 64);
            assert(type == fishing::kFishingLevelingType);
            at += 64;                                                         // the leveling type's own type
            const auto hardcoded = ue5::read_bits(f.bytes.data(), f.bytes.size(), at, 1);
            assert(hardcoded == 1);                                           // FName: NAME_None, hardcoded
            ue5::read_sip(f.bytes.data(), f.bytes.size(), at);
            return static_cast<int64_t>(ue5::read_bits(f.bytes.data(), f.bytes.size(), at, 64));
        };
        assert(fishing_xp("xp_tank_pkt2532") == 607406);
        assert(fishing_xp("xp_lvl39_pkt15727") == 608580);   // 608459 + 121, the Uncommon Starfish
        assert(fishing_xp("xp_coa_pkt12100") == 11555);
    }

    std::cout << "test_fishing_wire: ok\n";
    return 0;
}
