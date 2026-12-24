#pragma once
#include "items/inventory.h"
#include "world/appearance.h"

namespace aoc::items {
// CL439850 CharacterAppearanceComponent.UpdateEquipmentAppearanceIds
// (protocol-ref) builds one FAppearanceId per eligible equipped item from the
// item record GUID, the Item design type, the low enchantment byte and the
// equip slot. It only runs with Actor.Role == Authority, so the server derives
// the same list here and replicates it (docs/equipment-appearance-live.md).
inline constexpr uint64_t kItemDesignTypeId = 0x244fc238c1d3a8b5ULL;

// Held-item slots. CL439850 static initializer protocol-ref fills the list the
// generator checks at protocol-ref when the console variable
// Appearance.HeldItemComponentEnabled is set (its default is 1): weapons 15-18,
// tools 26-39 and 41, and 75-78. Records whose first EquipSlot is listed are
// left to the HeldItemAppearanceComponent path and never enter AppearanceIDs.
inline bool held_item_slot(uint8_t slot) {
    return (slot >= 15 && slot <= 18) || (slot >= 26 && slot <= 39) || slot == 41
        || (slot >= 75 && slot <= 78);
}

// Equipped, non-held items only, in ascending slot order. The equipped slot
// stands in for the record's first EquipSlot, which the client compares; the
// two coincide for every starter item. The enchantment byte is the worn item's
// level, capped at 255. The per-record HideEquipAppearance flag
// (FItemRecordBase +0x1e9) needs design data the server does not hold yet,
// so such items are still sent.
// Weapon slots 15-18 shown on the body through PlayerInfo.HeldItems, and the
// tools (26-39, 41) beside them, which the client puts in the hand only for
// the work they do (the fishing rod, 35, while sport fishing or fishing:
// docs/held-items-wire.md "Tools"); the weapon skins (75-78) are held items
// too and travel with the weapon they skin.
// The worn cosmetics that are not weapon skins (costume, cloak and vehicle
// skins) are plain appearance entries. The three mount cosmetics are not:
// retail's "equip costume mount" (pcap_zip_all.zip) sends the move's storage
// events and the PlayerInfo's GroundMountCosmeticItemGuid and no appearance
// block at all -- a mount cosmetic dresses the mount, not the character
// (docs/mounts.md, "Mount cosmetics").
inline bool weapon_slot(uint8_t slot) { return slot >= 15 && slot <= 18; }
// The held tool slots: Pickaxe 26, Axe 29, Sickle 33, FishingRod 35,
// HuntingBow 38 and the rest of 26-39, and 41 -- the held-item list's middle.
inline bool tool_slot(uint8_t slot) { return (slot >= 26 && slot <= 39) || slot == 41; }
// GroundMountCosmetic (70), FlyingMountCosmetic (72), AquaticMountCosmetic (73).
inline bool mount_cosmetic_slot(uint8_t slot) { return slot == 70 || slot == 72 || slot == 73; }
// Rings, necklace and earrings (10-14) have no body appearance.
inline bool jewelry_slot(uint8_t slot) { return slot >= 10 && slot <= 14; }
// Artisan clothing (Shirt 19, Undergarment 20, ToolBelt 21;
// client type layout). `UpdateEquipmentAppearanceIds`
// (protocol-ref, docs/equipment-appearance-wire.md:181-205) decides per
// record, not per slot; rules 2 and 3 don't explain why none of the six
// captures carries an AppearanceIDs update for these slots
// (hide_equip_appearance is false for all 198 artisan records, and 19-21
// are not in the held-item list). The best explanation is rule 4, a null
// +0xef8 appearance reference, observed for three records:
// Gear_Artisan_Mining_Shirt_T2, Gear_Artisan_Mining_Pants_T0_Destiny and
// Gear_Artisan_Mining_ToolBelt_T3 (docs/inventory-domain.md). This slot
// rule stands in for that per-record rule 4 until a probe -- export or
// read ItemRecord+0xef8 for artisan records -- rules out an artisan record
// with a non-null reference that retail would dress and this excludes.
inline bool artisan_clothing_slot(uint8_t slot) { return slot >= 19 && slot <= 21; }
// One held-item entry per worn weapon, showing the skin worn in the matching
// cosmetic slot instead of the weapon's own record when there is one. Its
// enchantment byte still comes from the weapon. A skin replaces what a hand
// shows and never conjures a weapon of its own, so an
// empty weapon set stays empty however many skins are worn.
//
// Then one entry for every tool slot, worn or not: the tool's own record, or
// 0 for an empty slot, as retail sends them (fixture sf45, the Bucktail
// capture's PlayerInfo: all 15 tool slots, slot 35 the Journeyman Fishing
// Pole, the empty ones 0). The client draws HeldItems[35] in the hand while
// bIsSportFishing is set or a fishing ability runs (CL439850 protocol-ref,
// mode 3), so without it the rod was never in the hand (live 2026-10-03);
// and a rod taken off is a 0 there, not a stale record the client keeps.
std::vector<world::HeldItemEntry> held_item_appearance(const InventorySnapshot& inventory);

// What the character menu's two toggles hide. The flag itself lives in
// CharacterAppearanceComponent.CharacterCustomization, which this server does
// not replicate — an attempt to send just its two flag handles was refused by
// the live client (docs/equipment-appearance-wire.md) — so the only thing that
// carries the choice to the other clients is the appearance list itself: a
// hidden piece is left out of it,
// exactly as the client's own generator leaves out a record that sets
// HideEquipAppearance. The cape is the Back slot and the cloak skin that
// dresses it (docs/helmet-and-cape-visibility.md).
struct AppearanceVisibility {
    bool helmet = true;
    bool cape = true;
    bool hides(EquipSlot slot) const {
        if (!helmet && slot == EquipSlot::Helmet) return true;
        return !cape && (slot == EquipSlot::Back || slot == EquipSlot::CloakCosmetic);
    }
};

// Head-only cosmetics equipped in EquipSlot::Costume (71). Full costumes
// replace every armor slot when slot 71 enters AppearanceIDs, whereas a
// head-only cosmetic (e.g. Cosmetic_Costume_ElfHat) only dresses the head.
// Emitting its Helmet-slot appearance proxy under EquipSlot::Helmet (1) keeps
// all combat body armor visible while the player's real combat helmet and its
// stats stay in slot 1.
inline constexpr uint64_t kElfHatCosmeticItemId = 0x5429f10000010000ULL;
inline constexpr uint64_t kElfHatHeadProxyItemId = 0x5429f1000001001fULL;

inline uint64_t head_only_costume_appearance_id(uint64_t item_id) {
    return item_id == kElfHatCosmeticItemId ? kElfHatHeadProxyItemId : 0ULL;
}

inline bool is_head_only_costume(uint64_t item_id) {
    return head_only_costume_appearance_id(item_id) != 0ULL;
}

std::vector<world::AppearanceEntry> equipment_appearance(const InventorySnapshot& inventory,
                                                         AppearanceVisibility visible = {});
}
