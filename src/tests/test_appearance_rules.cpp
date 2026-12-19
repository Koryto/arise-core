// The appearance rules the server derives from equipped items: which slots are
// held items, which are excluded, what a worn weapon shows, and what the helmet
// and cape toggles hide -- exact slot indices at every rule boundary.
#include "items/appearance_rules.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc;
using aoc::items::EquipSlot;
using aoc::items::InventorySnapshot;
using aoc::items::ItemInstance;
using aoc::items::ItemVariant;

namespace {

// A snapshot with nothing worn; equipment is added per test.
InventorySnapshot empty_snapshot() {
    InventorySnapshot inv;
    inv.owner_id = "bard";
    inv.class_name = "Bard";
    inv.backpack_capacity = 70;
    return inv;
}

// The item design ID of a piece is derived from its slot, so the expected
// entries can be written down from the slot list alone. Weapon skins
// (75-78) get their own high range, so a skin and the weapon it dresses are
// never the same number.
void equip(InventorySnapshot& inv, uint8_t index, uint64_t item_id) {
    inv.equipment.emplace(static_cast<EquipSlot>(index),
                          ItemInstance{std::string("item-") + std::to_string(index), ItemVariant{item_id, 0}});
}

std::vector<uint8_t> appearance_slots(const std::vector<world::AppearanceEntry>& v) {
    std::vector<uint8_t> out;
    for (const auto& e : v) out.push_back(e.equip_slot);
    return out;
}

std::vector<uint8_t> held_slots(const std::vector<world::HeldItemEntry>& v) {
    std::vector<uint8_t> out;
    for (const auto& e : v) out.push_back(e.equip_slot);
    return out;
}

bool has_slot(const std::vector<uint8_t>& v, uint8_t s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

// The held list's two parts: the weapons (15-18, one entry per worn weapon)
// and the tools (all fifteen of 26-39 and 41, worn or not).
std::vector<world::HeldItemEntry> weapons(const std::vector<world::HeldItemEntry>& v) {
    std::vector<world::HeldItemEntry> out;
    for (const auto& e : v) if (items::weapon_slot(e.equip_slot)) out.push_back(e);
    return out;
}
std::vector<world::HeldItemEntry> tools(const std::vector<world::HeldItemEntry>& v) {
    std::vector<world::HeldItemEntry> out;
    for (const auto& e : v) if (items::tool_slot(e.equip_slot)) out.push_back(e);
    return out;
}
// The tool slots, in order, as every held list carries them.
const std::vector<uint8_t> kToolSlots{26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 41};
// Every tool slot present, each with the record worn there (`base` + its slot) or 0.
void assert_tools(const std::vector<world::HeldItemEntry>& v, const std::vector<uint8_t>& worn, uint64_t base = 0x2000) {
    const auto t = tools(v);
    assert(held_slots(t) == kToolSlots);
    for (const auto& e : t) {
        assert(e.enchantment_level == 0);
        assert(e.record_guid == (has_slot(worn, e.equip_slot) ? base + e.equip_slot : 0));
    }
    assert(v.size() == weapons(v).size() + t.size());   // nothing else is held
}

// The design record worn in a slot: 0x2000 plus the slot index counted in
// decimal, so 0x2000 + 15 = 0x200f and 0x2000 + 75 = 0x204b. The module hands
// a slot's own record to its entry, so these are the numbers the rules have to
// reproduce -- a skin is only ever a different slot with a different record.
constexpr uint64_t design_record(uint8_t slot) { return 0x2000ULL + slot; }

}  // namespace

int main() {
    // ---- The Item design type every appearance entry carries -----------------
    // appearance_rules.h:11 states the constant literally.
    assert(items::kItemDesignTypeId == 0x244fc238c1d3a8b5ULL);
    assert(items::kItemDesignTypeId != 0);

    // ---- held_item_slot: the held-item list of the client generator ----------
    // "weapons 15-18, tools 26-39 and 41, and 75-78" (CL439850 static
    // initializer protocol-ref, checked at protocol-ref). Every range edge is
    // probed from both sides.
    assert(!items::held_item_slot(0) && !items::held_item_slot(1));
    assert(!items::held_item_slot(14));
    assert(items::held_item_slot(15) && items::held_item_slot(16)
        && items::held_item_slot(17) && items::held_item_slot(18));
    assert(!items::held_item_slot(19));
    assert(!items::held_item_slot(25));
    assert(items::held_item_slot(26) && items::held_item_slot(27) && items::held_item_slot(28)
        && items::held_item_slot(39));   // 26-39 is one open range, 27/28 included
    assert(!items::held_item_slot(40));
    assert(items::held_item_slot(41));
    assert(!items::held_item_slot(42));
    assert(!items::held_item_slot(74));
    assert(items::held_item_slot(75) && items::held_item_slot(76)
        && items::held_item_slot(77) && items::held_item_slot(78));
    assert(!items::held_item_slot(79));
    assert(!items::held_item_slot(80) && !items::held_item_slot(81));
    assert(!items::held_item_slot(82) && !items::held_item_slot(200) && !items::held_item_slot(255));
    // 41 is a single slot, not a range: 42 and 40 on either side are not held.
    assert(items::held_item_slot(41) && !items::held_item_slot(40) && !items::held_item_slot(42));

    // ---- weapon_slot / jewelry_slot / artisan_clothing_slot ------------------
    assert(!items::weapon_slot(0) && !items::weapon_slot(14));
    assert(items::weapon_slot(15) && items::weapon_slot(16)
        && items::weapon_slot(17) && items::weapon_slot(18));
    assert(!items::weapon_slot(19) && !items::weapon_slot(255));
    assert(!items::jewelry_slot(9));
    assert(items::jewelry_slot(10) && items::jewelry_slot(11) && items::jewelry_slot(12)
        && items::jewelry_slot(13) && items::jewelry_slot(14));
    assert(!items::jewelry_slot(15));
    assert(!items::artisan_clothing_slot(18));
    assert(items::artisan_clothing_slot(19) && items::artisan_clothing_slot(20)
        && items::artisan_clothing_slot(21));
    assert(!items::artisan_clothing_slot(22));
    // The three mount cosmetics -- GroundMountCosmetic 70, FlyingMountCosmetic
    // 72, AquaticMountCosmetic 73 -- dress the mount, not the character, so they
    // are excluded like jewelry; Costume 71 and the lure 74 between them are not.
    assert(!items::mount_cosmetic_slot(69));
    assert(items::mount_cosmetic_slot(70) && items::mount_cosmetic_slot(72)
        && items::mount_cosmetic_slot(73));
    assert(!items::mount_cosmetic_slot(71) && !items::mount_cosmetic_slot(74)
        && !items::mount_cosmetic_slot(79));
    // client type layout -- Shirt 19, Undergarment 20,
    // ToolBelt 21 -- and they are jewelry-like: excluded, but not held items.
    assert(static_cast<uint8_t>(EquipSlot::Shirt) == 19
        && static_cast<uint8_t>(EquipSlot::Undergarment) == 20
        && static_cast<uint8_t>(EquipSlot::ToolBelt) == 21);
    // Relationships the rules must keep: every weapon slot is a held slot, and
    // none of the three held-item ranges leaks into jewelry or artisan slots.
    for (uint8_t s = 0; s <= 82; ++s) {
        if (items::weapon_slot(s)) assert(items::held_item_slot(s));
        if (items::jewelry_slot(s) || items::artisan_clothing_slot(s)) assert(!items::held_item_slot(s));
    }
    // The cosmetic block 70-81 (inventory.h: is_cosmetic_slot) holds only
    // 75-78; 70-73 and 79-81 are worn cosmetics. Of those, the costume, cloak
    // and vehicle skins are plain appearance entries and the mount skins
    // (70, 72, 73) are not (mount_cosmetic_slot above).
    for (uint8_t s = 70; s <= 81; ++s) {
        if (s == 74) continue;                       // the fishing lure
        assert(items::is_cosmetic_slot(static_cast<EquipSlot>(s)));
        // Of the cosmetic block, only the four weapon skins are held, and the
        // mount skins never are.
        assert(items::held_item_slot(s) == (s >= 75 && s <= 78));
        if (items::mount_cosmetic_slot(s)) assert(!items::held_item_slot(s));
    }
    assert(!items::is_cosmetic_slot(EquipSlot::FishingLure));
    assert(!items::is_cosmetic_slot(static_cast<EquipSlot>(69)));

    // ---- cosmetic_of_weapon: the +60 relationship the skin lookup rests on --
    // inventory.h: "The cosmetic slots, and the weapon skins among them. A
    // weapon skin dresses the weapon set 60 below it: PrimaryCosmetic (75)
    // skins Primary (15)."
    assert(items::cosmetic_of_weapon(EquipSlot::Primary) == EquipSlot::PrimaryCosmetic);
    assert(items::cosmetic_of_weapon(EquipSlot::Secondary) == EquipSlot::SecondaryCosmetic);
    assert(items::cosmetic_of_weapon(EquipSlot::Ranged) == EquipSlot::RangedCosmetic);
    assert(items::cosmetic_of_weapon(EquipSlot::RangedOffHand) == EquipSlot::RangedOffHandCosmetic);
    assert(static_cast<uint8_t>(items::cosmetic_of_weapon(EquipSlot::Primary)) == 75);
    for (uint8_t s = 15; s <= 18; ++s)
        assert(static_cast<uint8_t>(items::cosmetic_of_weapon(static_cast<EquipSlot>(s))) == s + 60);

    // ---- AppearanceVisibility::hides -----------------------------------------
    // Default: both visible, nothing hidden.
    const items::AppearanceVisibility both;
    assert(both.helmet && both.cape);
    assert(!both.hides(EquipSlot::Helmet) && !both.hides(EquipSlot::Back)
        && !both.hides(EquipSlot::CloakCosmetic) && !both.hides(EquipSlot::Chest)
        && !both.hides(EquipSlot::Primary) && !both.hides(EquipSlot::PrimaryCosmetic));
    // Helmet toggle: Helmet only; the cape choice is untouched.
    const items::AppearanceVisibility no_helmet{false, true};
    assert(no_helmet.hides(EquipSlot::Helmet));
    assert(!no_helmet.hides(EquipSlot::Back) && !no_helmet.hides(EquipSlot::CloakCosmetic)
        && !no_helmet.hides(EquipSlot::Chest) && !no_helmet.hides(EquipSlot::Primary)
        && !no_helmet.hides(EquipSlot::PrimaryCosmetic) && !no_helmet.hides(EquipSlot::Belt));
    // Cape toggle: Back and the cloak skin that dresses it (79), nothing else.
    const items::AppearanceVisibility no_cape{true, false};
    assert(no_cape.hides(EquipSlot::Back));
    assert(no_cape.hides(EquipSlot::CloakCosmetic));
    assert(!no_cape.hides(EquipSlot::Helmet) && !no_cape.hides(EquipSlot::Chest)
        && !no_cape.hides(EquipSlot::Belt) && !no_cape.hides(EquipSlot::Primary)
        && !no_cape.hides(EquipSlot::PrimaryCosmetic));
    // Both off: the union, and every other slot still dressed.
    const items::AppearanceVisibility neither{false, false};
    assert(neither.hides(EquipSlot::Helmet) && neither.hides(EquipSlot::Back)
        && neither.hides(EquipSlot::CloakCosmetic));
    assert(!neither.hides(EquipSlot::Chest) && !neither.hides(EquipSlot::Legs)
        && !neither.hides(EquipSlot::Feet) && !neither.hides(EquipSlot::Costume));

    // ---- equipment_appearance over every supported slot ----------------------
    // Slots the inventory models; the four held-item ranges, 10-14, 19-21 and
    // the mount skins 70, 72, 73 are left out, so what remains is the worn
    // armor, the bags and the cosmetics that are neither weapon nor mount
    // skins. 41 pieces worn, 24 excluded, 17 entries.
    const std::vector<uint8_t> all_slots{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
                                         15, 16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 29,
                                         33, 35, 38, 70, 71, 72, 73, 74, 75, 76, 77, 78,
                                         79, 80, 81};
    InventorySnapshot full;
    {
        InventorySnapshot inv = empty_snapshot();
        for (const uint8_t s : all_slots) equip(inv, s, s >= 75 && s <= 78 ? 0x2000u + s : 0x1000u + s);
        full = inv;
    }
    const auto worn_all = items::equipment_appearance(full);
    assert(appearance_slots(worn_all)
        == (std::vector<uint8_t>{1, 2, 3, 4, 5, 6, 7, 8, 9, 23, 24, 25, 71, 74, 79, 80, 81}));
    assert(worn_all.size() == 17);
    // Ascending slot order, the equipped slot as the entry's slot, the item's
    // design record, the Item design type and no enchantment yet.
    for (size_t i = 1; i < worn_all.size(); ++i) assert(worn_all[i - 1].equip_slot < worn_all[i].equip_slot);
    for (const auto& e : worn_all) {
        assert(e.type_id == items::kItemDesignTypeId);
        assert(e.enchantment_level == 0);
        assert(e.record_guid == 0x1000ULL + e.equip_slot);
        assert(e.equip_slot < 83);
    }
    assert(worn_all.front() == (world::AppearanceEntry{0x1001ULL, items::kItemDesignTypeId, 0, 1}));
    assert(worn_all.back() == (world::AppearanceEntry{0x1051ULL, items::kItemDesignTypeId, 0, 81}));
    // The excluded slots are exactly the held items, the jewelry, the mount
    // skins and the artisan clothing; nothing else drops out.
    for (const uint8_t s : all_slots) {
        const bool excluded = items::held_item_slot(s) || items::jewelry_slot(s)
            || items::mount_cosmetic_slot(s) || items::artisan_clothing_slot(s);
        assert(has_slot(appearance_slots(worn_all), s) == !excluded);
    }
    assert(!has_slot(appearance_slots(worn_all), 15) && !has_slot(appearance_slots(worn_all), 10)
        && !has_slot(appearance_slots(worn_all), 20) && !has_slot(appearance_slots(worn_all), 26)
        && !has_slot(appearance_slots(worn_all), 38) && !has_slot(appearance_slots(worn_all), 75)
        && !has_slot(appearance_slots(worn_all), 78) && !has_slot(appearance_slots(worn_all), 70)
        && !has_slot(appearance_slots(worn_all), 72) && !has_slot(appearance_slots(worn_all), 73));
    // Sum of the parts: 17 dressed + 4 weapons and 5 tools held separately = 26
    // of 41 worn slots reach an appearance list; the other 15 are excluded
    // outright. The held list carries every tool slot, the 10 not worn as 0.
    const auto held_all = items::held_item_appearance(full);
    assert(held_slots(weapons(held_all)) == (std::vector<uint8_t>{15, 16, 17, 18}));
    assert_tools(held_all, {26, 29, 33, 35, 38}, 0x1000);
    assert(held_all.size() == 4 + 15);
    assert(worn_all.size() + weapons(held_all).size() + 5 == 26);
    assert(all_slots.size() == 41);
    // Ascending slot order over the whole list.
    for (size_t i = 1; i < held_all.size(); ++i) assert(held_all[i - 1].equip_slot < held_all[i].equip_slot);

    // ---- the same snapshot with the visibility toggles ----------------------
    const auto no_helmet_list = items::equipment_appearance(full, no_helmet);
    assert(appearance_slots(no_helmet_list)
        == (std::vector<uint8_t>{2, 3, 4, 5, 6, 7, 8, 9, 23, 24, 25, 71, 74, 79, 80, 81}));
    assert(no_helmet_list.size() == 16);
    for (const auto& e : no_helmet_list) assert(e.record_guid == 0x1000ULL + e.equip_slot);
    const auto no_cape_list = items::equipment_appearance(full, no_cape);
    assert(appearance_slots(no_cape_list)
        == (std::vector<uint8_t>{1, 2, 3, 4, 5, 6, 7, 9, 23, 24, 25, 71, 74, 80, 81}));
    assert(no_cape_list.size() == 15);   // Back 8 and CloakCosmetic 79 go
    for (const auto& e : no_cape_list) assert(e.record_guid == 0x1000ULL + e.equip_slot);
    const auto neither_list = items::equipment_appearance(full, neither);
    assert(appearance_slots(neither_list)
        == (std::vector<uint8_t>{2, 3, 4, 5, 6, 7, 9, 23, 24, 25, 71, 74, 80, 81}));
    assert(neither_list.size() == 14);
    // The default argument is the both-visible struct.
    assert(items::equipment_appearance(full) == worn_all);
    assert(items::equipment_appearance(full, items::AppearanceVisibility{}) == worn_all);
    assert(items::equipment_appearance(full, both) == worn_all);
    // The toggles only ever remove the slots hides() names: with both hidden the
    // list is the default minus Helmet 1, Back 8 and CloakCosmetic 79.
    for (const uint8_t s : all_slots) {
        const bool hidden = s == 1 || s == 8 || s == 79;
        const bool in_default = has_slot(appearance_slots(worn_all), s);
        const bool in_neither = has_slot(appearance_slots(neither_list), s);
        assert(in_default == in_neither + hidden);
    }
    // Each toggle removes exactly what it names and nothing else.
    for (const uint8_t s : all_slots) {
        const bool in_default = has_slot(appearance_slots(worn_all), s);
        assert(has_slot(appearance_slots(no_helmet_list), s) == in_default - (s == 1));
        assert(has_slot(appearance_slots(no_cape_list), s) == in_default - (s == 8 || s == 79));
    }

    // ---- the boundaries of each rule in one snapshot ------------------------
    // One slot on either side of every range edge: 14/15, 18/19, 21/22, 25/26,
    // 39/40, 41/42, 74/75, 78/79. Held: 15, 18, 26, 39, 41, 75, 78; jewelry:
    // 14; artisan: 19, 21. The rest are dressed, in ascending order.
    InventorySnapshot edges = empty_snapshot();
    for (const uint8_t s : std::vector<uint8_t>{14, 15, 18, 19, 21, 22, 25, 26, 39, 40, 41, 42, 74, 75, 78, 79})
        equip(edges, s, 0x1000u + s);
    const auto edge_list = items::equipment_appearance(edges);
    assert(appearance_slots(edge_list) == (std::vector<uint8_t>{22, 25, 40, 42, 74, 79}));
    assert(edge_list.size() == 6);
    assert(edge_list[0] == (world::AppearanceEntry{0x1016ULL, items::kItemDesignTypeId, 0, 22}));
    assert(edge_list[5] == (world::AppearanceEntry{0x104fULL, items::kItemDesignTypeId, 0, 79}));
    // Only 26 and 39 come from the 26-39 range and 41 from the lone 41; 40 and
    // 42 are dressed, and 25 and 74 are not held but are not jewelry either.
    assert(!items::held_item_slot(40) && !items::held_item_slot(42));
    // The toggles still name their slots inside this snapshot.
    const auto edge_no_cape = items::equipment_appearance(edges, no_cape);
    assert(appearance_slots(edge_no_cape) == (std::vector<uint8_t>{22, 25, 40, 42, 74}));
    const auto edge_no_helmet = items::equipment_appearance(edges, no_helmet);
    assert(appearance_slots(edge_no_helmet) == (std::vector<uint8_t>{22, 25, 40, 42, 74, 79}));

    // ---- nothing equipped, or only owned items ------------------------------
    const InventorySnapshot nothing = empty_snapshot();
    assert(items::equipment_appearance(nothing).empty());
    assert(items::equipment_appearance(nothing, neither).empty());
    // Nothing worn: no weapon, and every tool slot as 0 -- retail's sf45 sends
    // the slots it does not fill the same way.
    assert(weapons(items::held_item_appearance(nothing)).empty());
    assert_tools(items::held_item_appearance(nothing), {});
    InventorySnapshot carried = empty_snapshot();
    carried.backpack.emplace(2u, ItemInstance{"pack", ItemVariant{0x5429e44aa9aa0326ULL, 0}});
    carried.backpack.emplace(0u, ItemInstance{"pack2", ItemVariant{0x5429e44aa9aa0327ULL, 0}});
    assert(items::equipment_appearance(carried).empty());   // owned, not worn
    assert(weapons(items::held_item_appearance(carried)).empty());
    assert_tools(items::held_item_appearance(carried), {});
    // Tools and weapon skins are worn but held, never dressed. The fishing
    // lure 74 sits between the held ranges (not 15-18, 26-39, 41 or 75-78) and
    // is not jewelry or artisan clothing, so it is the one held-looking slot
    // that does come through as a plain appearance entry.
    InventorySnapshot held_only = empty_snapshot();
    for (const uint8_t s : std::vector<uint8_t>{15, 16, 17, 18, 26, 29, 33, 35, 38, 41, 75, 76, 77, 78})
        equip(held_only, s, design_record(s));
    assert(items::equipment_appearance(held_only).empty());
    const auto held_only_list = items::held_item_appearance(held_only);
    assert(held_only_list.size() == 4 + 15);
    // Each weapon shows the skin worn in its own cosmetic slot, 60 above it:
    // 15 -> 75 (0x204b), 16 -> 76, 17 -> 77, 18 -> 78. The record in a hand is
    // never the weapon's own. The tools 26-38 and 41 show their own records,
    // the other tool slots 0, and the skins get no key of their own.
    assert(weapons(held_only_list) == (std::vector<world::HeldItemEntry>{
        {15, design_record(75), 0}, {16, design_record(76), 0},
        {17, design_record(77), 0}, {18, design_record(78), 0}}));
    assert_tools(held_only_list, {26, 29, 33, 35, 38, 41});
    // The fishing rod: what the client puts in the hand while sport fishing.
    assert(held_only_list[4 + 9] == (world::HeldItemEntry{35, design_record(35), 0}));
    for (const auto& e : held_only_list) assert(e.equip_slot < 75);
    equip(held_only, 74, design_record(74));
    const auto with_lure = items::equipment_appearance(held_only);
    assert(appearance_slots(with_lure) == (std::vector<uint8_t>{74}));
    assert(with_lure[0] == (world::AppearanceEntry{design_record(74), items::kItemDesignTypeId, 0, 74}));
    assert(!items::held_item_slot(74) && !items::jewelry_slot(74) && !items::artisan_clothing_slot(74));

    // ---- held_item_appearance: one entry per worn weapon --------------------
    // The skin in the matching cosmetic slot (60 above) is shown in the hand
    // instead of the weapon's own record.
    InventorySnapshot skinned = empty_snapshot();
    equip(skinned, 15, design_record(15));
    equip(skinned, 75, design_record(75));
    const auto one_skin = weapons(items::held_item_appearance(skinned));
    assert(one_skin.size() == 1);
    assert(one_skin[0] == (world::HeldItemEntry{15, design_record(75), 0}));   // 0x204b, not 0x200f
    // A worn weapon whose slot is not 15 gets the skin 60 above it, and only
    // that one: 18 -> 78.
    equip(skinned, 18, design_record(18));
    equip(skinned, 78, design_record(78));
    equip(skinned, 76, design_record(76));   // skins 16, which is not worn
    const auto two_skins = weapons(items::held_item_appearance(skinned));
    assert_tools(items::held_item_appearance(skinned), {});
    assert(two_skins.size() == 2);
    assert(two_skins[0] == (world::HeldItemEntry{15, design_record(75), 0}));
    assert(two_skins[1] == (world::HeldItemEntry{18, design_record(78), 0}));
    for (const auto& e : two_skins) {
        assert(e.enchantment_level == 0);            // no enchantment modeled yet
        assert(items::weapon_slot(e.equip_slot));    // the entry names the weapon slot
        assert(e.record_guid == design_record(static_cast<uint8_t>(e.equip_slot + 60)));   // the skin's own record
        assert(e.equip_slot < 83);
    }
    // Without the skin the weapon's own record is what the hand shows, exactly
    // 60 slots' worth of record below the skinned case above.
    InventorySnapshot bare_weapon = empty_snapshot();
    equip(bare_weapon, 15, design_record(15));
    equip(bare_weapon, 16, design_record(16));
    equip(bare_weapon, 17, design_record(17));
    equip(bare_weapon, 18, design_record(18));
    const auto bare = weapons(items::held_item_appearance(bare_weapon));
    assert(held_slots(bare) == (std::vector<uint8_t>{15, 16, 17, 18}));
    assert(bare == (std::vector<world::HeldItemEntry>{
        {15, design_record(15), 0}, {16, design_record(16), 0},
        {17, design_record(17), 0}, {18, design_record(18), 0}}));
    assert(bare[0].record_guid == design_record(75) - 60);   // 0x204b - 60 = 0x200f
    assert(bare[3] == (world::HeldItemEntry{18, design_record(18), 0}));
    // "A skin replaces what a hand shows and never conjures a weapon of its
    // own, so an empty weapon set stays empty however many skins are worn."
    InventorySnapshot skins_only = empty_snapshot();
    for (const uint8_t s : std::vector<uint8_t>{75, 76, 77, 78, 71, 79})
        equip(skins_only, s, 0x4000u + s);
    assert(weapons(items::held_item_appearance(skins_only)).empty());
    assert_tools(items::held_item_appearance(skins_only), {});
    assert(items::equipment_appearance(skins_only).size() == 2);   // Costume 71, Cloak 79
    // A worn mount skin adds no appearance entry and no held entry.
    for (const uint8_t s : std::vector<uint8_t>{70, 72, 73}) equip(skins_only, s, 0x4000u + s);
    assert(appearance_slots(items::equipment_appearance(skins_only)) == (std::vector<uint8_t>{71, 79}));
    assert(weapons(items::held_item_appearance(skins_only)).empty());
    assert_tools(items::held_item_appearance(skins_only), {});
    // Mixed: a skin on one weapon only, the others show their own records.
    InventorySnapshot mixed = empty_snapshot();
    equip(mixed, 15, design_record(15));
    equip(mixed, 16, design_record(16));
    equip(mixed, 77, design_record(77));
    const auto mixed_held = weapons(items::held_item_appearance(mixed));
    assert(mixed_held.size() == 2);
    assert(mixed_held[0] == (world::HeldItemEntry{15, design_record(15), 0}));
    assert(mixed_held[1] == (world::HeldItemEntry{16, design_record(16), 0}));
    // The skin's slot is itself excluded from the appearance list (75-78 are
    // held items), so the two lists never name the same slot.
    InventorySnapshot both_lists = empty_snapshot();
    equip(both_lists, 2, design_record(2));
    equip(both_lists, 15, design_record(15));
    equip(both_lists, 75, design_record(75));
    const auto dressed = items::equipment_appearance(both_lists);
    const auto held_both = weapons(items::held_item_appearance(both_lists));
    assert(appearance_slots(dressed) == (std::vector<uint8_t>{2}));
    assert(held_slots(held_both) == (std::vector<uint8_t>{15}));
    assert(dressed[0] == (world::AppearanceEntry{design_record(2), items::kItemDesignTypeId, 0, 2}));
    assert(held_both[0] == (world::HeldItemEntry{15, design_record(75), 0}));
    // Adding a second weapon adds exactly one entry, and the order follows the
    // slot numbers.
    equip(both_lists, 17, design_record(17));
    equip(both_lists, 77, design_record(77));
    const auto held_grown = weapons(items::held_item_appearance(both_lists));
    assert(held_slots(held_grown) == (std::vector<uint8_t>{15, 17}));
    assert(held_grown[1] == (world::HeldItemEntry{17, design_record(77), 0}));
    assert(items::equipment_appearance(both_lists).size() == 1);

    // ---- the validate() throws the two builders inherit ----------------------
    // A dressed item with no design record cannot be sent: the entry validate()
    // rejects a zero record_guid (world/appearance.h).
    bool rejected = false;
    try {
        InventorySnapshot no_record = empty_snapshot();
        equip(no_record, 2, 0);                       // ItemVariant::item_id stays 0
        (void)items::equipment_appearance(no_record);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected);
    // The client's hard limit: the equip slot must be below 83.
    rejected = false;
    try {
        InventorySnapshot bad_slot = empty_snapshot();
        equip(bad_slot, 83, 0x1083);
        (void)items::equipment_appearance(bad_slot);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected);
    // 82 is the last slot the client accepts, and it is not a held, jewelry or
    // artisan slot, so it is dressed.
    InventorySnapshot last_slot = empty_snapshot();
    equip(last_slot, 82, 0x1082);
    const auto last = items::equipment_appearance(last_slot);
    assert(last.size() == 1);
    assert(last[0] == (world::AppearanceEntry{0x1082ULL, items::kItemDesignTypeId, 0, 82}));
    // The held list is different: a record of 0 there is an empty slot, which
    // retail sends for every held slot it does not fill (sf45), so a weapon
    // worn with no record shows nothing rather than throwing.
    {
        InventorySnapshot no_record_weapon = empty_snapshot();
        equip(no_record_weapon, 15, 0);
        const auto held = items::held_item_appearance(no_record_weapon);
        assert(weapons(held) == (std::vector<world::HeldItemEntry>{{15, 0, 0}}));
    }
    // A rod taken off: slot 35 goes to 0, so the client's map loses the stale
    // record instead of keeping it.
    {
        InventorySnapshot rod = empty_snapshot();
        equip(rod, 35, design_record(35));
        assert(tools(items::held_item_appearance(rod))[9] == (world::HeldItemEntry{35, design_record(35), 0}));
        rod.equipment.erase(EquipSlot::FishingRod);
        assert(tools(items::held_item_appearance(rod))[9] == (world::HeldItemEntry{35, 0, 0}));
    }
    assert(items::tool_slot(26) && items::tool_slot(35) && items::tool_slot(39) && items::tool_slot(41));
    assert(!items::tool_slot(25) && !items::tool_slot(40) && !items::tool_slot(42) && !items::tool_slot(18));
    for (int s = 0; s < 83; ++s)
        if (items::tool_slot(static_cast<uint8_t>(s))) assert(items::held_item_slot(static_cast<uint8_t>(s)));

    // docs/enchanting.md section 8: replicated appearance entries carry the
    // item's level; a skin changes the shown id, not the weapon's level.
    for (const uint32_t level : {6u, 12u, 20u, 300u}) {
        InventorySnapshot enchanted = empty_snapshot();
        equip(enchanted, 15, design_record(15));
        enchanted.equipment.at(EquipSlot::Primary).enchantment = level;
        const auto held = weapons(items::held_item_appearance(enchanted));
        assert(held.size() == 1);
        assert(held[0] == (world::HeldItemEntry{15, design_record(15),
            static_cast<uint8_t>(level > 255 ? 255 : level)}));
    }
    {
        InventorySnapshot enchanted = empty_snapshot();
        equip(enchanted, 2, design_record(2));
        enchanted.equipment.at(EquipSlot::Chest).enchantment = 12;
        const auto appearance = items::equipment_appearance(enchanted);
        assert(appearance.size() == 1);
        assert(appearance[0] == (world::AppearanceEntry{design_record(2), items::kItemDesignTypeId, 12, 2}));
        enchanted.equipment.at(EquipSlot::Chest).enchantment = 300;
        assert(items::equipment_appearance(enchanted)[0].enchantment_level == 255);
    }
    {
        InventorySnapshot enchanted = empty_snapshot();
        equip(enchanted, 15, design_record(15));
        equip(enchanted, 75, design_record(75));
        enchanted.equipment.at(EquipSlot::Primary).enchantment = 12;
        enchanted.equipment.at(EquipSlot::PrimaryCosmetic).enchantment = 20;
        const auto held = weapons(items::held_item_appearance(enchanted));
        assert(held == (std::vector<world::HeldItemEntry>{{15, design_record(75), 12}}));
    }
    {
        InventorySnapshot enchanted = empty_snapshot();
        equip(enchanted, 35, design_record(35));
        enchanted.equipment.at(EquipSlot::FishingRod).enchantment = 12;
        const auto held = tools(items::held_item_appearance(enchanted));
        assert(held[9] == (world::HeldItemEntry{35, design_record(35), 12}));
    }

    std::cout << "appearance rules: 20 of 41 worn slots dressed, 4 weapons held, every tool slot held, "
              << "held-item slots 15-18/26-39/41/75-78\n";
    return 0;
}
