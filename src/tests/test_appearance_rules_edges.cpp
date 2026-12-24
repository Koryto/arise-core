// Edge coverage for appearance_rules: refusal paths, skin substitution, isolated exclusion sets, and visibility boundaries.
#include "items/appearance_rules.h"
#include "items/inventory.h"
#include "world/appearance.h"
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

InventorySnapshot empty_snapshot() {
    InventorySnapshot inv;
    inv.owner_id = "bard";
    inv.class_name = "Bard";
    inv.backpack_capacity = 70;
    return inv;
}

void equip(InventorySnapshot& inv, uint8_t index, uint64_t item_id) {
    inv.equipment.emplace(static_cast<EquipSlot>(index),
                          ItemInstance{std::string("item-") + std::to_string(index), ItemVariant{item_id, 0}});
}

// held_item_appearance sends the weapon slots worn, then every held tool slot (26-39, 41) with 0 when empty, as
// retail's PlayerInfo.HeldItems does (fixture sf45). The weapon checks look at the weapon slots alone.
std::vector<world::HeldItemEntry> held_weapons(const InventorySnapshot& inv) {
    auto held = items::held_item_appearance(inv);
    std::erase_if(held, [](const world::HeldItemEntry& e) { return e.equip_slot < 15 || e.equip_slot > 18; });
    return held;
}

std::vector<world::HeldItemEntry> held_tools(const InventorySnapshot& inv) {
    auto held = items::held_item_appearance(inv);
    std::erase_if(held, [](const world::HeldItemEntry& e) { return !items::tool_slot(e.equip_slot); });
    return held;
}

}  // namespace

int main() {
    // Direct refusal paths in AppearanceEntry::validate for missing IDs and equip slot limits
    {
        bool threw = false;
        try {
            world::AppearanceEntry{0, items::kItemDesignTypeId, 0, 1}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            world::AppearanceEntry{100, 0, 0, 1}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            world::AppearanceEntry{0, 0, 0, 1}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            world::AppearanceEntry{100, items::kItemDesignTypeId, 0, 83}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            world::AppearanceEntry{100, items::kItemDesignTypeId, 0, 84}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            world::AppearanceEntry{100, items::kItemDesignTypeId, 0, 255}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Just inside limits: slot 82 and slot 0 do not throw when record and type are non-zero
        world::AppearanceEntry{100, items::kItemDesignTypeId, 0, 82}.validate();
        world::AppearanceEntry{100, items::kItemDesignTypeId, 0, 0}.validate();
    }

    // HeldItemEntry::validate: a record of 0 is an empty held slot, as retail sends every held slot it does not
    // fill (fixture sf45: 23 elements, 15 of them 0); only the slot limit refuses.
    {
        world::HeldItemEntry{15, 0, 0}.validate();

        bool threw = false;
        try {
            world::HeldItemEntry{83, 100, 0}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            world::HeldItemEntry{84, 100, 0}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            world::HeldItemEntry{255, 100, 0}.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Just inside limits: slot 82 and slot 0 with valid record do not throw
        world::HeldItemEntry{82, 100, 0}.validate();
        world::HeldItemEntry{0, 100, 0}.validate();
    }

    // Skinned weapon whose skin has record 0: an empty held entry (record 0 is a valid empty slot now), not a refusal
    {
        // Weapon 15 has valid record, but matching skin 75 has item_id == 0
        InventorySnapshot zero_skin = empty_snapshot();
        equip(zero_skin, 15, 0x1015);
        equip(zero_skin, 75, 0);
        const auto zero_skinned = held_weapons(zero_skin);
        assert(zero_skinned.size() == 1);
        assert((zero_skinned[0] == world::HeldItemEntry{15, 0, 0}));

        // Conversely, weapon 15 with item_id == 0 skinned by a valid non-zero skin 75 succeeds
        InventorySnapshot valid_skin = empty_snapshot();
        equip(valid_skin, 15, 0);
        equip(valid_skin, 75, 0x2075);
        const auto skinned_ok = held_weapons(valid_skin);
        assert(skinned_ok.size() == 1);
        assert((skinned_ok[0] == world::HeldItemEntry{15, 0x2075, 0}));
    }

    // Weapon and cosmetic slot bijection: mismatched skin slots are never applied
    {
        // Primary (15) with SecondaryCosmetic (76): skin 76 ignored, shows 15's record
        InventorySnapshot mismatch1 = empty_snapshot();
        equip(mismatch1, 15, 0x1015);
        equip(mismatch1, 76, 0x2076);
        const auto res1 = held_weapons(mismatch1);
        assert(res1.size() == 1);
        assert((res1[0] == world::HeldItemEntry{15, 0x1015, 0}));

        // Secondary (16) with PrimaryCosmetic (75): skin 75 ignored, shows 16's record
        InventorySnapshot mismatch2 = empty_snapshot();
        equip(mismatch2, 16, 0x1016);
        equip(mismatch2, 75, 0x2075);
        const auto res2 = held_weapons(mismatch2);
        assert(res2.size() == 1);
        assert((res2[0] == world::HeldItemEntry{16, 0x1016, 0}));

        // Ranged (17) with RangedOffHandCosmetic (78): skin 78 ignored, shows 17's record
        InventorySnapshot mismatch3 = empty_snapshot();
        equip(mismatch3, 17, 0x1017);
        equip(mismatch3, 78, 0x2078);
        const auto res3 = held_weapons(mismatch3);
        assert(res3.size() == 1);
        assert((res3[0] == world::HeldItemEntry{17, 0x1017, 0}));

        // RangedOffHand (18) with RangedCosmetic (77): skin 77 ignored, shows 18's record
        InventorySnapshot mismatch4 = empty_snapshot();
        equip(mismatch4, 18, 0x1018);
        equip(mismatch4, 77, 0x2077);
        const auto res4 = held_weapons(mismatch4);
        assert(res4.size() == 1);
        assert((res4[0] == world::HeldItemEntry{18, 0x1018, 0}));

        // Individual single-weapon matching for 16 and 17
        InventorySnapshot single16 = empty_snapshot();
        equip(single16, 16, 0x1016);
        equip(single16, 76, 0x2076);
        const auto res16 = held_weapons(single16);
        assert(res16.size() == 1);
        assert((res16[0] == world::HeldItemEntry{16, 0x2076, 0}));

        InventorySnapshot single17 = empty_snapshot();
        equip(single17, 17, 0x1017);
        equip(single17, 77, 0x2077);
        const auto res17 = held_weapons(single17);
        assert(res17.size() == 1);
        assert((res17[0] == world::HeldItemEntry{17, 0x2077, 0}));
    }

    // Dynamic skin transitions through sequential equipment changes
    {
        InventorySnapshot live = empty_snapshot();
        equip(live, 15, 0x1015);
        equip(live, 18, 0x1018);
        auto step = held_weapons(live);
        assert(step.size() == 2);
        assert((step[0] == world::HeldItemEntry{15, 0x1015, 0}));
        assert((step[1] == world::HeldItemEntry{18, 0x1018, 0}));

        // Skin weapon 15
        equip(live, 75, 0x2075);
        step = held_weapons(live);
        assert(step.size() == 2);
        assert((step[0] == world::HeldItemEntry{15, 0x2075, 0}));
        assert((step[1] == world::HeldItemEntry{18, 0x1018, 0}));

        // Skin weapon 18
        equip(live, 78, 0x2078);
        step = held_weapons(live);
        assert(step.size() == 2);
        assert((step[0] == world::HeldItemEntry{15, 0x2075, 0}));
        assert((step[1] == world::HeldItemEntry{18, 0x2078, 0}));

        // Remove skin 75: weapon 15 reverts to bare record
        live.equipment.erase(EquipSlot::PrimaryCosmetic);
        step = held_weapons(live);
        assert(step.size() == 2);
        assert((step[0] == world::HeldItemEntry{15, 0x1015, 0}));
        assert((step[1] == world::HeldItemEntry{18, 0x2078, 0}));

        // Remove skin 78: weapon 18 reverts to bare record
        live.equipment.erase(EquipSlot::RangedOffHandCosmetic);
        step = held_weapons(live);
        assert(step.size() == 2);
        assert((step[0] == world::HeldItemEntry{15, 0x1015, 0}));
        assert((step[1] == world::HeldItemEntry{18, 0x1018, 0}));

        // Remove weapon 15
        live.equipment.erase(EquipSlot::Primary);
        step = held_weapons(live);
        assert(step.size() == 1);
        assert((step[0] == world::HeldItemEntry{18, 0x1018, 0}));

        // Remove weapon 18
        live.equipment.erase(EquipSlot::RangedOffHand);
        step = held_weapons(live);
        assert(step.empty());
    }

    // Non-weapon slots with zero IDs are bypassed before validation in held_item_appearance
    {
        InventorySnapshot non_weapons = empty_snapshot();
        equip(non_weapons, 1, 0);       // Helmet
        equip(non_weapons, 10, 0);      // RingRight
        equip(non_weapons, 14, 0);      // EarLeft
        equip(non_weapons, 19, 0);      // Shirt
        equip(non_weapons, 26, 0);      // Pickaxe
        equip(non_weapons, 41, 0);      // Tool 41
        equip(non_weapons, 74, 0);      // FishingLure
        equip(non_weapons, 75, 0);      // PrimaryCosmetic (no weapon 15 worn)
        equip(non_weapons, 82, 0);      // Last valid slot
        equip(non_weapons, 16, 0x1016); // Only weapon
        const auto res = held_weapons(non_weapons);
        assert(res.size() == 1);
        assert((res[0] == world::HeldItemEntry{16, 0x1016, 0}));
        // Every held tool slot goes out, 0 when empty or worn with record 0 (retail's HeldItems, fixture sf45).
        const auto tools = held_tools(non_weapons);
        assert(tools.size() == 15);
        for (const auto& tool : tools) assert(tool.record_guid == 0);
    }

    // A fishing rod in its slot (35) is a held entry with its own record, the rest of the tools 0
    {
        InventorySnapshot rod = empty_snapshot();
        equip(rod, 35, 0x5429e6e32ee30019ULL);  // Journeyman Fishing Pole (sf45's slot 35)
        const auto tools = held_tools(rod);
        assert(tools.size() == 15);
        const auto held_rod = std::find_if(tools.begin(), tools.end(),
                                           [](const world::HeldItemEntry& e) { return e.equip_slot == 35; });
        assert(held_rod != tools.end() && held_rod->record_guid == 0x5429e6e32ee30019ULL);
        assert(std::count_if(tools.begin(), tools.end(),
                             [](const world::HeldItemEntry& e) { return e.record_guid != 0; }) == 1);
        assert(held_weapons(rod).empty());
    }

    // Excluded slots with zero IDs are bypassed before validation in equipment_appearance
    {
        InventorySnapshot zero_excluded = empty_snapshot();
        equip(zero_excluded, 15, 0);  // Primary (held)
        equip(zero_excluded, 26, 0);  // Pickaxe (held)
        equip(zero_excluded, 41, 0);  // Tool 41 (held)
        equip(zero_excluded, 75, 0);  // Weapon skin (held)
        equip(zero_excluded, 10, 0);  // RingRight (jewelry)
        equip(zero_excluded, 14, 0);  // EarLeft (jewelry)
        equip(zero_excluded, 19, 0);  // Shirt (artisan)
        equip(zero_excluded, 21, 0);  // ToolBelt (artisan)
        equip(zero_excluded, 1, 0);   // Helmet (hidden by toggle)
        equip(zero_excluded, 8, 0);   // Back (hidden by toggle)
        equip(zero_excluded, 79, 0);  // CloakCosmetic (hidden by toggle)
        equip(zero_excluded, 2, 0x2002); // Chest (dressed)
        equip(zero_excluded, 3, 0x2003); // Wrists (dressed)
        const auto res = items::equipment_appearance(zero_excluded, items::AppearanceVisibility{false, false});
        assert(res.size() == 2);
        assert((res[0] == world::AppearanceEntry{0x2002, items::kItemDesignTypeId, 0, 2}));
        assert((res[1] == world::AppearanceEntry{0x2003, items::kItemDesignTypeId, 0, 3}));
    }

    // Out-of-bounds slot rejection in equipment_appearance for slots above 83
    {
        bool threw = false;
        try {
            InventorySnapshot inv = empty_snapshot();
            equip(inv, 84, 0x1084);
            (void)items::equipment_appearance(inv);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            InventorySnapshot inv = empty_snapshot();
            equip(inv, 255, 0x1255);
            (void)items::equipment_appearance(inv);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // Isolated exclusion sets produce empty appearance and held-item vectors
    {
        // Pure jewelry (10..14)
        InventorySnapshot jewelry_only = empty_snapshot();
        for (uint8_t s = 10; s <= 14; ++s) equip(jewelry_only, s, 0x3000 + s);
        assert(items::equipment_appearance(jewelry_only).empty());
        assert(held_weapons(jewelry_only).empty());

        // Pure artisan clothing (19..21)
        InventorySnapshot artisan_only = empty_snapshot();
        for (uint8_t s = 19; s <= 21; ++s) equip(artisan_only, s, 0x3000 + s);
        assert(items::equipment_appearance(artisan_only).empty());
        assert(held_weapons(artisan_only).empty());

        // Pure non-weapon tools (26, 29, 33, 35, 38, 41)
        InventorySnapshot tools_only = empty_snapshot();
        for (uint8_t s : std::vector<uint8_t>{26, 29, 33, 35, 38, 41}) equip(tools_only, s, 0x3000 + s);
        assert(items::equipment_appearance(tools_only).empty());
        assert(held_weapons(tools_only).empty());

        // Pure weapon skins without weapons (75..78)
        InventorySnapshot skins_only = empty_snapshot();
        for (uint8_t s = 75; s <= 78; ++s) equip(skins_only, s, 0x3000 + s);
        assert(items::equipment_appearance(skins_only).empty());
        assert(held_weapons(skins_only).empty());

        // Pure mount cosmetics (70, 72, 73): they dress the mount, not the rider, and retail's "equip costume mount" sends no appearance block
        // (3e81bdab, docs/mounts.md "Mount cosmetics"; test_appearance_replication_codec pins the same rule), and they are not held either
        InventorySnapshot mounts_only = empty_snapshot();
        for (uint8_t s : std::vector<uint8_t>{70, 72, 73}) equip(mounts_only, s, 0x3000 + s);
        assert(items::equipment_appearance(mounts_only).empty());
        assert(held_weapons(mounts_only).empty());

        // Pure worn non-held cosmetics that are not mount cosmetics (71, 80, 81): dressed, not held
        InventorySnapshot cosmetics_only = empty_snapshot();
        for (uint8_t s : std::vector<uint8_t>{71, 80, 81}) equip(cosmetics_only, s, 0x3000 + s);
        const auto cos_app = items::equipment_appearance(cosmetics_only);
        assert(cos_app.size() == 3);
        assert(held_weapons(cosmetics_only).empty());
    }

    // Minimal orthogonal visibility toggling and immunity of non-toggle slots
    {
        const items::AppearanceVisibility vis_both{true, true};
        const items::AppearanceVisibility vis_no_helm{false, true};
        const items::AppearanceVisibility vis_no_cape{true, false};
        const items::AppearanceVisibility vis_neither{false, false};

        // Helmet (1) alone
        InventorySnapshot helmet_inv = empty_snapshot();
        equip(helmet_inv, 1, 0x1001);
        assert(items::equipment_appearance(helmet_inv, vis_both).size() == 1);
        assert(items::equipment_appearance(helmet_inv, vis_no_helm).empty());
        assert(items::equipment_appearance(helmet_inv, vis_no_cape).size() == 1);
        assert(items::equipment_appearance(helmet_inv, vis_neither).empty());

        // Back (8) alone
        InventorySnapshot back_inv = empty_snapshot();
        equip(back_inv, 8, 0x1008);
        assert(items::equipment_appearance(back_inv, vis_both).size() == 1);
        assert(items::equipment_appearance(back_inv, vis_no_helm).size() == 1);
        assert(items::equipment_appearance(back_inv, vis_no_cape).empty());
        assert(items::equipment_appearance(back_inv, vis_neither).empty());

        // CloakCosmetic (79) alone
        InventorySnapshot cloak_inv = empty_snapshot();
        equip(cloak_inv, 79, 0x1079);
        assert(items::equipment_appearance(cloak_inv, vis_both).size() == 1);
        assert(items::equipment_appearance(cloak_inv, vis_no_helm).size() == 1);
        assert(items::equipment_appearance(cloak_inv, vis_no_cape).empty());
        assert(items::equipment_appearance(cloak_inv, vis_neither).empty());

        // Feet (6) alone: unaffected under all four combinations
        InventorySnapshot feet_inv = empty_snapshot();
        equip(feet_inv, 6, 0x1006);
        assert(items::equipment_appearance(feet_inv, vis_both).size() == 1);
        assert(items::equipment_appearance(feet_inv, vis_no_helm).size() == 1);
        assert(items::equipment_appearance(feet_inv, vis_no_cape).size() == 1);
        assert(items::equipment_appearance(feet_inv, vis_neither).size() == 1);
    }

    // AppearanceVisibility::hides exact boundaries against adjacent slots
    {
        const items::AppearanceVisibility no_helm{false, true};
        assert(no_helm.hides(EquipSlot::Helmet));
        assert(!no_helm.hides(static_cast<EquipSlot>(0)));
        assert(!no_helm.hides(EquipSlot::Chest));
        assert(!no_helm.hides(EquipSlot::Back));
        assert(!no_helm.hides(EquipSlot::CloakCosmetic));

        const items::AppearanceVisibility no_cape{true, false};
        assert(no_cape.hides(EquipSlot::Back));
        assert(no_cape.hides(EquipSlot::CloakCosmetic));
        assert(!no_cape.hides(EquipSlot::Shoulders));
        assert(!no_cape.hides(EquipSlot::Belt));
        assert(!no_cape.hides(EquipSlot::RangedOffHandCosmetic));
        assert(!no_cape.hides(EquipSlot::CaravanCosmetic));
        assert(!no_cape.hides(EquipSlot::Helmet));
    }

    // Insertion order independence: reverse order insertion produces ascending output
    {
        InventorySnapshot rev_app = empty_snapshot();
        const std::vector<uint8_t> rev_slots{81, 74, 71, 25, 23, 9, 6, 2};
        for (uint8_t s : rev_slots) equip(rev_app, s, 0x4000 + s);
        const auto app_out = items::equipment_appearance(rev_app);
        assert(app_out.size() == 8);
        assert(app_out[0].equip_slot == 2);
        assert(app_out[1].equip_slot == 6);
        assert(app_out[2].equip_slot == 9);
        assert(app_out[3].equip_slot == 23);
        assert(app_out[4].equip_slot == 25);
        assert(app_out[5].equip_slot == 71);
        assert(app_out[6].equip_slot == 74);
        assert(app_out[7].equip_slot == 81);

        InventorySnapshot rev_held = empty_snapshot();
        for (uint8_t s : std::vector<uint8_t>{18, 17, 16, 15}) equip(rev_held, s, 0x5000 + s);
        const auto held_out = held_weapons(rev_held);
        assert(held_out.size() == 4);
        assert(held_out[0].equip_slot == 15);
        assert(held_out[1].equip_slot == 16);
        assert(held_out[2].equip_slot == 17);
        assert(held_out[3].equip_slot == 18);
    }

    // Mathematical partition and edge relations across full uint8_t domain 0..255
    {
        int held_count = 0;
        int jewelry_count = 0;
        int artisan_count = 0;
        int mount_count = 0;
        for (int s = 0; s <= 255; ++s) {
            const auto slot = static_cast<uint8_t>(s);
            const bool held = items::held_item_slot(slot);
            const bool weapon = items::weapon_slot(slot);
            const bool jewelry = items::jewelry_slot(slot);
            const bool artisan = items::artisan_clothing_slot(slot);
            const bool mount = items::mount_cosmetic_slot(slot);

            const bool expected_held = (slot >= 15 && slot <= 18) || (slot >= 26 && slot <= 39)
                || slot == 41 || (slot >= 75 && slot <= 78);
            const bool expected_weapon = slot >= 15 && slot <= 18;
            const bool expected_jewelry = slot >= 10 && slot <= 14;
            const bool expected_artisan = slot >= 19 && slot <= 21;
            const bool expected_mount = slot == 70 || slot == 72 || slot == 73;

            assert(held == expected_held);
            assert(weapon == expected_weapon);
            assert(jewelry == expected_jewelry);
            assert(artisan == expected_artisan);
            assert(mount == expected_mount);

            // Subsumption and mutual exclusivity
            if (weapon) assert(held);
            assert((held ? 1 : 0) + (jewelry ? 1 : 0) + (artisan ? 1 : 0) + (mount ? 1 : 0) <= 1);

            if (slot <= 82) {
                if (held) ++held_count;
                if (jewelry) ++jewelry_count;
                if (artisan) ++artisan_count;
                if (mount) ++mount_count;
            } else {
                assert(!held && !weapon && !jewelry && !artisan && !mount);
            }
        }
        // Exact slot budget in the valid range 0..82: 4+14+1+4 = 23 held, 5 jewelry, 3 artisan, 3 mount cosmetics = 34 total
        assert(held_count == 23);
        assert(jewelry_count == 5);
        assert(artisan_count == 3);
        assert(mount_count == 3);
        assert(held_count + jewelry_count + artisan_count + mount_count == 34);
    }

    // Value semantics and inequality properties of AppearanceEntry and HeldItemEntry
    {
        const world::AppearanceEntry base_a{100, items::kItemDesignTypeId, 0, 5};
        assert((base_a == world::AppearanceEntry{100, items::kItemDesignTypeId, 0, 5}));
        assert(!(base_a == world::AppearanceEntry{101, items::kItemDesignTypeId, 0, 5}));
        assert(!(base_a == world::AppearanceEntry{100, items::kItemDesignTypeId + 1, 0, 5}));
        assert(!(base_a == world::AppearanceEntry{100, items::kItemDesignTypeId, 1, 5}));
        assert(!(base_a == world::AppearanceEntry{100, items::kItemDesignTypeId, 0, 6}));

        const world::HeldItemEntry base_h{15, 200, 0};
        assert((base_h == world::HeldItemEntry{15, 200, 0}));
        assert(!(base_h == world::HeldItemEntry{16, 200, 0}));
        assert(!(base_h == world::HeldItemEntry{15, 201, 0}));
        assert(!(base_h == world::HeldItemEntry{15, 200, 1}));

        const world::AppearanceEntry default_a;
        assert(default_a.record_guid == 0 && default_a.type_id == 0 && default_a.enchantment_level == 0 && default_a.equip_slot == 0);

        const world::HeldItemEntry default_h;
        assert(default_h.equip_slot == 0 && default_h.record_guid == 0 && default_h.enchantment_level == 0);
    }

    // Head-only Costume cosmetic (Festive Elf Hat): dresses Helmet (1) via its proxy while preserving all body armor!
    {
        InventorySnapshot inv = empty_snapshot();
        equip(inv, static_cast<uint8_t>(EquipSlot::Helmet), 0x1001);
        equip(inv, static_cast<uint8_t>(EquipSlot::Chest), 0x1002);
        inv.equipment.at(EquipSlot::Chest).enchantment = 3;
        equip(inv, static_cast<uint8_t>(EquipSlot::Costume), items::kElfHatCosmeticItemId);

        const auto shown = items::equipment_appearance(inv, {true, true});
        assert(shown.size() == 2);
        assert((shown[0] == world::AppearanceEntry{items::kElfHatHeadProxyItemId, items::kItemDesignTypeId, 0,
                                                   static_cast<uint8_t>(EquipSlot::Helmet)}));
        assert((shown[1] == world::AppearanceEntry{0x1002, items::kItemDesignTypeId, 3,
                                                   static_cast<uint8_t>(EquipSlot::Chest)}));

        const auto hidden_helm = items::equipment_appearance(inv, {false, true});
        assert(hidden_helm.size() == 1);
        assert((hidden_helm[0] == world::AppearanceEntry{0x1002, items::kItemDesignTypeId, 3,
                                                         static_cast<uint8_t>(EquipSlot::Chest)}));
    }

    std::cout << "test_appearance_rules_edges: refusal paths, skin substitution, isolated exclusions, and visibility boundaries verified\n";
    return 0;
}
