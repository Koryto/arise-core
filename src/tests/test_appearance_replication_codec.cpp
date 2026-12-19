#ifdef NDEBUG
#undef NDEBUG
#endif
#include "items/appearance_rules.h"
#include "net/world_state/world_state.h"
#include "protocol/emit/character_replication_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <cassert>
#include <iostream>
using namespace aoc;

struct Repository final : net::world_state::ICharacterRepository {
    std::optional<int64_t> experience(const std::string&) const override { return std::nullopt; }
    void save_experience(const std::string&, int64_t) override {}
    std::optional<world::CharacterIdentity> find(const std::string& id) const override {
        if (id == "bard") return world::CharacterIdentity{id, "world", "LegaBard", "Bard", 17747, 1};
        return std::nullopt;
    }
};

int main() {
    // Rules: equipped items only, ascending slot order, Item design type, slot < 83.
    items::InventorySnapshot inventory;
    inventory.owner_id = "bard"; inventory.class_name = "Bard"; inventory.backpack_capacity = 70;
    inventory.equipment[items::EquipSlot::Legs] = {"b", {0x5429e50c5907017cULL, 0}};
    inventory.equipment[items::EquipSlot::Chest] = {"a", {0x5429e50c59040156ULL, 0}};
    inventory.backpack[0] = {"c", {0x5429e44aa9aa0326ULL, 0}};
    // Held items (weapons, tools) belong to the HeldItemAppearanceComponent path.
    inventory.equipment[items::EquipSlot::Primary] = {"d", {0x5429e50c5901aaaaULL, 0}};
    inventory.equipment[items::EquipSlot::Sickle] = {"e", {0x5429e50c5901bbbbULL, 0}};
    inventory.equipment[items::EquipSlot::FishingRod] = {"f", {0x5429e50c5901ccccULL, 0}};
    // A mount cosmetic dresses the mount, not the character: retail's "equip
    // costume mount" sends no appearance block (the Gilded Scarab, and the
    // flying and aquatic slots beside it).
    inventory.equipment[items::EquipSlot::GroundMountCosmetic] = {"g", {0x5429e925dd2f0000ULL, 0}};
    inventory.equipment[items::EquipSlot::FlyingMountCosmetic] = {"h", {0x5429e865753d0030ULL, 0}};
    inventory.equipment[items::EquipSlot::AquaticMountCosmetic] = {"i", {0x5429e86575980031ULL, 0}};
    // Artisan clothing (Shirt 19, Undergarment 20, ToolBelt 21): see
    // items/appearance_rules.h for the pcap evidence and the open rule-4 point.
    inventory.equipment[items::EquipSlot::Shirt] = {"j", {0x5429e50c5901ddddULL, 0}};
    inventory.equipment[items::EquipSlot::Undergarment] = {"k", {0x5429e50c5901eeeeULL, 0}};
    inventory.equipment[items::EquipSlot::ToolBelt] = {"l", {0x5429e50c5901ffffULL, 0}};
    const auto entries = items::equipment_appearance(inventory);
    assert(entries.size() == 2);
    assert(items::mount_cosmetic_slot(70) && items::mount_cosmetic_slot(72) && items::mount_cosmetic_slot(73));
    assert(!items::mount_cosmetic_slot(71) && !items::mount_cosmetic_slot(74) && !items::mount_cosmetic_slot(79));
    assert(items::artisan_clothing_slot(19) && items::artisan_clothing_slot(20) && items::artisan_clothing_slot(21));
    assert(!items::artisan_clothing_slot(18) && !items::artisan_clothing_slot(22));
    assert(items::held_item_slot(15) && items::held_item_slot(18) && items::held_item_slot(26)
        && items::held_item_slot(39) && items::held_item_slot(41) && items::held_item_slot(75)
        && items::held_item_slot(78));
    assert(!items::held_item_slot(14) && !items::held_item_slot(19) && !items::held_item_slot(23)
        && !items::held_item_slot(25) && !items::held_item_slot(40) && !items::held_item_slot(42)
        && !items::held_item_slot(74) && !items::held_item_slot(79) && !items::held_item_slot(2));
    assert(entries[0] == (world::AppearanceEntry{0x5429e50c59040156ULL, items::kItemDesignTypeId, 0, 2}));
    assert(entries[1] == (world::AppearanceEntry{0x5429e50c5907017cULL, items::kItemDesignTypeId, 0, 5}));
    bool rejected = false;
    try { world::AppearanceEntry{1, 1, 0, 83}.validate(); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    rejected = false;
    try { world::AppearanceEntry{0, 1, 0, 2}.validate(); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);

    // Codec: [checksum 0][SIP 3][u16 count][SIP i+1, TypeId, RecordGuid, ench, slot]*[SIP 0][SIP 0].
    const auto stream = protocol::emit::AppearanceReplicationCodec::properties(entries);
    size_t pos = 0; const size_t size = (stream.bit_pos() + 7) / 8;
    auto bits = [&](int n) { return ue5::read_bits(stream.data(), size, pos, n); };
    auto sip = [&]() { return ue5::read_sip(stream.data(), size, pos); };
    assert(bits(1) == 0 && sip() == 3 && bits(16) == 2);
    for (size_t i = 0; i < entries.size(); ++i) {
        assert(sip() == i + 1);
        assert(bits(64) == entries[i].type_id);
        assert(bits(64) == entries[i].record_guid);
        assert(bits(8) == entries[i].enchantment_level);
        assert(bits(8) == entries[i].equip_slot);
    }
    assert(sip() == 0 && sip() == 0 && pos == stream.bit_pos());
    assert(stream.bit_pos() == 1 + 8 + 16 + 2 * (8 + 144) + 8 + 8);
    // An empty list still declares the property: count 0, then both terminators.
    // The customization rides the same component as handle 7, one command for
    // the whole struct (docs/character-customization-wire.md): a leading bit
    // for the absent base preset, then every scalar as "differs" plus its raw
    // value, race and gender as bare bytes, and a cleared bit for each of the
    // two arrays and two maps.
    {
        world::CharacterCustomization values;
        values.random_seed = 17078;
        values.race = 0; values.gender = 1;
        values.head_hair = 6064631912527953920LL;
        values.head_hair_length = 0.5f;
        values.helmet_visible = false;
        values.cape_visible = true;
        const auto dressed = protocol::emit::AppearanceReplicationCodec::properties(entries, &values);
        const auto size = dressed.bit_pos() / 8 + 8;
        size_t at = 0;
        auto sip_at = [&]() { return ue5::read_sip(dressed.data(), size, at); };
        auto bits_at = [&](int n) { return ue5::read_bits(dressed.data(), size, at, n); };
        assert(bits_at(1) == 0 && sip_at() == 3 && bits_at(16) == 2);
        for (size_t i = 0; i < entries.size(); ++i) { assert(sip_at() == i + 1); bits_at(64); bits_at(64); bits_at(8); bits_at(8); }
        assert(sip_at() == 0);          // array terminator
        assert(sip_at() == 7);          // CharacterCustomization
        assert(bits_at(1) == 0);        // no base preset, so no PresetGuid
        assert(bits_at(1) == 1 && bits_at(32) == 17078u);
        assert(bits_at(8) == 0 && bits_at(8) == 1); // race, gender: bare bytes
        const size_t after_header = at;
        for (int i = 0; i < 4; ++i) { assert(bits_at(1) == 1); bits_at(32); } // the four skin floats
        assert(bits_at(1) == 1 && bits_at(32) == 0u);                         // SkinSet
        assert(bits_at(1) == 1 && bits_at(64) == 0u);                         // EyeColor
        // The struct is a fixed width: one bit for the base, then 30 scalars
        // and two bools as bit-plus-value, two bare bytes, and four cleared
        // bits for the arrays and maps.
        at = after_header - 1 - 33 - 16;
        bits_at(1558);
        assert(sip_at() == 0 && at == dressed.bit_pos());
        // An undeclared session keeps the stream that is verified live.
        assert(protocol::emit::AppearanceReplicationCodec::properties(entries).bit_pos() == stream.bit_pos());
    }

    const auto empty = protocol::emit::AppearanceReplicationCodec::properties({});
    pos = 0;
    assert(ue5::read_bits(empty.data(), 8, pos, 1) == 0 && ue5::read_sip(empty.data(), 8, pos) == 3
           && ue5::read_bits(empty.data(), 8, pos, 16) == 0 && ue5::read_sip(empty.data(), 8, pos) == 0
           && ue5::read_sip(empty.data(), 8, pos) == 0 && pos == empty.bit_pos());

    // Domain: undeclared sessions keep the verified pawn component stream; a
    // declaration adds exactly one stably named component block at base+24.
    Repository repository;
    net::world_state::WorldState state(repository);
    assert(state.login("conn", "bard"));
    const auto before = *state.snapshot("conn");
    assert(!before.appearance_declared && before.appearance.empty());
    const auto plain = protocol::emit::CharacterReplicationCodec::pawn_components(before, {0x1000000}, 1);
    assert(state.set_appearance("bard", entries));
    const auto after = *state.snapshot("conn");
    assert(after.appearance_declared && after.appearance == entries && after.revision == before.revision + 1);
    assert(state.set_appearance("bard", entries) && state.snapshot("conn")->revision == after.revision);
    assert(state.set_appearance("bard", {}) && state.snapshot("conn")->revision == after.revision + 1);
    assert(state.snapshot("conn")->appearance_declared);
    rejected = false;
    try { state.set_appearance("bard", {world::AppearanceEntry{1, 1, 0, 90}}); }
    catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected && state.snapshot("conn")->appearance.empty());
    assert(!state.set_appearance("nobody", entries));
    const auto dressed = protocol::emit::CharacterReplicationCodec::pawn_components(after, {0x1000000}, 1);
    assert(dressed.bit_pos() > plain.bit_pos());
    for (size_t i = 0; i < plain.bit_pos(); ++i) {
        size_t a = i, b = i;
        assert(ue5::read_bits(plain.data(), (plain.bit_pos()+7)/8, a, 1)
            == ue5::read_bits(dressed.data(), (dressed.bit_pos()+7)/8, b, 1));
    }
    pos = plain.bit_pos(); const size_t dressed_size = (dressed.bit_pos() + 7) / 8;
    auto dbits = [&](int n) { return ue5::read_bits(dressed.data(), dressed_size, pos, n); };
    auto dsip = [&]() { return ue5::read_sip(dressed.data(), dressed_size, pos); };
    assert(dbits(1) == 1 && dbits(1) == 0);                 // RepLayout, subobject
    assert(dbits(64) == 0x1000000 + 24 && dbits(32) == 0 && dbits(32) == 0);
    assert(dbits(1) == 1);                                  // stably named
    const auto block_bits = dsip();
    assert(block_bits == stream.bit_pos() && pos + block_bits == dressed.bit_pos());
    for (size_t i = 0; i < block_bits; ++i) {
        size_t a = i;
        assert(ue5::read_bits(stream.data(), size, a, 1) == dbits(1));
    }
    // Held items, as a FastArray delta on BaseCharacterInfo (base+21): the worn weapon, then every tool slot --
    // the Sickle (33) and the fishing rod (35) with their records, the other thirteen 0 (retail's sf45).
    const auto held = items::held_item_appearance(inventory);
    assert(held.size() == 1 + 15 && held[0] == (world::HeldItemEntry{15, 0x5429e50c5901aaaaULL, 0}));
    for (const auto& e : held) {
        if (e.equip_slot == 15) continue;
        assert(items::tool_slot(e.equip_slot));
        assert(e.record_guid == (e.equip_slot == 33 ? 0x5429e50c5901bbbbULL
                                 : e.equip_slot == 35 ? 0x5429e50c5901ccccULL : 0));
    }
    assert(items::weapon_slot(15) && items::weapon_slot(18) && !items::weapon_slot(14) && !items::weapon_slot(19));
    std::vector<world::HeldItemEntry> weapons{{15, 0x5429e5e1ea100004ULL, 0}, {16, 0x5429e57c5a600000ULL, 0}, {17, 0x5429e65f79fe0081ULL, 2}};
    const auto block = protocol::emit::HeldItemsReplicationCodec::component(weapons, 0x1000015, 7);
    pos = 0; const size_t block_size = (block.bit_pos() + 7) / 8;
    auto hb = [&](int n) { return ue5::read_bits(block.data(), block_size, pos, n); };
    auto hsip = [&]() { return ue5::read_sip(block.data(), block_size, pos); };
    assert(hb(1) == 0 && hb(1) == 0);                                  // custom delta, subobject
    assert(hb(64) == 0x1000015 && hb(32) == 0 && hb(32) == 0 && hb(1) == 1);
    const auto fields_bits = hsip(); assert(pos + fields_bits == block.bit_pos());
    assert(ue5::read_serialize_int(block.data(), block_size, pos, 39) == 28);
    const auto payload_bits = hsip(); assert(pos + payload_bits == block.bit_pos());
    assert(hb(1) == 0);                                                // legacy FastArray
    assert(hb(32) == 7 && hb(32) == 0xffffffffu && hb(32) == 0 && hb(32) == 3);
    for (const auto& w : weapons) {
        assert(hb(32) == w.equip_slot + 1u);
        assert(hb(7) == w.equip_slot && hb(64) == w.record_guid && hb(8) == w.enchantment_level);
    }
    assert(pos == block.bit_pos());
    rejected = false;
    try { protocol::emit::HeldItemsReplicationCodec::component(weapons, 0x1000015, 0); }
    catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    assert(state.set_held_items("bard", weapons) && state.snapshot("conn")->held_items_declared);
    assert(state.snapshot("conn")->held_items == weapons);
    rejected = false;
    try { state.set_held_items("bard", {{15, 1, 0}, {15, 2, 0}}); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected && state.snapshot("conn")->held_items == weapons);
    const auto armed = protocol::emit::CharacterReplicationCodec::pawn_components(*state.snapshot("conn"), {0x1000000}, 7);
    assert(armed.bit_pos() == dressed.bit_pos() + block.bit_pos() || armed.bit_pos() > dressed.bit_pos());
    // Weapon set: declared once, CombatInfo block carries class identity plus handle 29.
    const auto before_ranged = *state.snapshot("conn");
    assert(!before_ranged.ranged_weapon_declared);
    const auto quiet = protocol::emit::CharacterReplicationCodec::pawn_components(before_ranged, {0x1000000}, 7);
    assert(state.set_using_ranged_weapon("bard", true));
    const auto ranged_state = *state.snapshot("conn");
    assert(ranged_state.ranged_weapon_declared && ranged_state.using_ranged_weapon && ranged_state.revision == before_ranged.revision + 1);
    assert(state.set_using_ranged_weapon("bard", true) && state.snapshot("conn")->revision == ranged_state.revision);
    const auto combat = protocol::emit::ClassIdentityCodec::component(ranged_state.identity, 0x1000016, true);
    pos = 0; const size_t combat_size = (combat.bit_pos() + 7) / 8;
    auto cb = [&](int n) { return ue5::read_bits(combat.data(), combat_size, pos, n); };
    auto csip = [&]() { return ue5::read_sip(combat.data(), combat_size, pos); };
    assert(cb(1) == 1 && cb(1) == 0 && cb(64) == 0x1000016 && cb(32) == 0 && cb(32) == 0 && cb(1) == 1);
    const auto combat_bits = csip(); assert(pos + combat_bits == combat.bit_pos());
    assert(cb(1) == 0 && csip() == 23 && cb(64) == 0x62cec20f5679ULL && csip() == 24 && cb(64) == 0x2b2122875fcee9faULL);
    assert(csip() == 29 && cb(1) == 1 && csip() == 0 && pos == combat.bit_pos());
    const auto with_ranged = protocol::emit::CharacterReplicationCodec::pawn_components(ranged_state, {0x1000000}, 7);
    assert(with_ranged.bit_pos() == quiet.bit_pos() + combat.bit_pos());
    std::cout << "AppearanceIDs, HeldItems and weapon-set codecs and declaration latches verified\n";
}
