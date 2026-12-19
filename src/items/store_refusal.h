#pragma once
#include <string>

namespace aoc::items {

/// How a refusal of EquipmentService is read, by the words it threw (what `craft_items` or `craft_equipped` throw, or the dry run `craft_equipped_refusal` gives): the one reading of its no-room words,
/// so a reworded no-room string has one reader to change and one test (test_store_refusal) to say so. Its other words are not read here: "The equipment slot it goes into is taken"
/// (items/equipment_service.cpp:1023) has readers of its own (crafting/net/station_craft.cpp, net/game_server/crafting_stations.inl, net/game_server/story_quests.inl).
///
/// Whether the refusal is bags with no room: "room" or "full" in its words. EquipmentService throws them for a grant with no place: "Backpack full" and "Quest items full" (items/equipment_service.cpp:724,
/// :1030, :1032) and "No room in the worn resource bags", with or without " for that quantity" (:723, :752, :1031). "No resource bag with a known grid is worn" and "No worn resource bag accepts this item"
/// (:979-980) are not read as no room: no bag is worn that could take the item, which a plot craft tells as the station not packing it (net::store_refusal_callout) and a crate sale tells as no room
/// for the payout (commodity_crates::payout_refusal_callout, which adds "resource bag" to this reading). Callers: a plot craft (StationCraft::finish), `net::store_refusal_callout`, the world's fast craft
/// (GameServer::settle_fast_craft), a processing station's claim and a crate sale's payout. Pure.
bool store_says_no_room(const std::string& what);

}  // namespace aoc::items
