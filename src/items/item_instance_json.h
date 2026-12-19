#pragma once
// An items::ItemInstance as the JSON the database keeps whole: a ship's parts and fish (storage/postgres/stabled_ship_store.h, migration 57) and a killed player's
// pile item (storage/postgres/loot_pile_store.h, migration 133). inventory_items' field names, the 64-bit ids as "0x..." strings (the 64-bit numbers a JSON reader
// would round), the creation time as a decimal string, and a crate's origin and custom data when it has them.
#include "items/inventory.h"

#include <nlohmann/json.hpp>

namespace aoc::items {

/// `item` as the JSON object a store keeps it as; `item_from_json` reads it back to an item that compares equal.
nlohmann::json item_json(const ItemInstance& item);

/// The item `item_json` wrote. Throws (std::runtime_error, or nlohmann's own for a missing field) for a stored item that is incomplete or not an item.
ItemInstance item_from_json(const nlohmann::json& in);

}  // namespace aoc::items
