#pragma once
// What Character Select is told about the gear a character wears
// (docs/character-select-equipment.md).
//
// The lobby's character record (ics_xclient.GetCharactersReply.characters_raw,
// one message per character) carries the worn gear in its field 101. The
// client's own descriptors (game client, the embedded
// ics-protos/aoc-character and aoc-items files) name it:
//
//   101  aoc_character.Inventory   1 character_id  string
//                                  2 equipment     aoc_items.ItemList (optional)
//        aoc_items.ItemList        1 items         repeated aoc_items.ItemData
//        aoc_items.ItemData        1 slot_index int32      2 item_record int64
//                                  3 node_id_purchased_from int64
//                                  4 quantity int32        5 quality int32
//                                  6 enchantment_level     7 tempering_value
//                                  8 socketed_gem_list     9 durability float
//                                  10 item_guid string    11 creation_time string
//                                  12 is_stolen           13 crate_guid string
//                                  14 lock_expiration      15 persisted_stat_list
//                                  16 persisted_item_unique_data_list
//                                  17 synchronized_timestamp double
//                                  18 item_data_version int32
//
// The saved Show/Hide Helmet and Cape choice is carried the way retail
// carries it: the two flags (bIsHelmetVisible, bIsCapeVisible) inside the
// customization JSON of field 100.1 are rewritten to the saved choice, and
// the item list still names every worn piece, hidden or not. Retail's hide
// and show captures change only CharacterCustomization and leave the worn
// items alone (docs/helmet-and-cape-visibility.md), so the client hides the
// piece from the flag. (The world omits a hidden piece from the AppearanceIDs
// list instead, items::AppearanceVisibility, because this server does not
// replicate CharacterCustomization there; the lobby does own the blob.)
//
// Not sent: dyes and appearance overrides (no field of ItemData carries
// one, and no capture shows one), sockets, stats and unique data (the
// server holds none for worn gear).
#include "items/appearance_rules.h"
#include "items/inventory.h"

#include <cstdint>
#include <optional>
#include <string>

namespace aoc::protocol::emit {

/// What the lobby needs to draw one character: its saved gear and its
/// saved Show/Hide Helmet and Cape choice.
struct CharacterListLook {
    std::optional<items::InventorySnapshot> inventory;  ///< nullopt: nothing stored yet
    items::AppearanceVisibility visibility;             ///< both visible when never toggled
};

class CharacterListEquipmentCodec {
public:
    /// aoc_items.ItemList: one ItemData per worn item, in ascending slot order.
    static std::string item_list(const items::InventorySnapshot& inventory);

    /// The ItemData of one worn item.
    static std::string item_data(items::EquipSlot slot, const items::ItemInstance& item);

    /// Field 101's payload (aoc_character.Inventory): the character id and,
    /// when anything is worn, the item list.
    static std::string inventory_field(const std::string& character_id, const CharacterListLook& look);

    /// The customization wrapper of field 100.1 (aoc_common.JsonBlobMap)
    /// with bIsHelmetVisible / bIsCapeVisible of its CustomizationDataKey
    /// JSON set to `visibility`. Anything it cannot read comes back unchanged.
    static std::string with_visibility(const std::string& wrapper, items::AppearanceVisibility visibility);

    /// aoc_items.ItemData.creation_time: "YYYY.MM.DD-HH.MM.SS" of an
    /// ItemCreationState tick count (100 ns since 0001-01-01), empty before 1970.
    static std::string creation_time_text(uint64_t creation_ticks);
};

}  // namespace aoc::protocol::emit
