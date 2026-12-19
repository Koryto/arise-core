#pragma once
#include "items/inventory.h"
#include "items/set_bonus_catalog.h"
#include "items/item_definition_catalog.h"
#include "items/starting_equipment_json.h"
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace aoc::items {
// The design data a server needs for equipment: the per-class starter records
// and the item definitions. Definitions that record their equip slots (read
// from the client's ItemRecord.EquipSlots) extend the starter rules so that
// non-starter items can be equipped, independently of the class.
struct DesignCatalogs {
    StartingEquipmentCatalog equipment;
    ItemDefinitionCatalog definitions;
    // design/set-bonuses.json, loaded by load(); empty from the from_json builders.
    SetBonusCatalog set_bonuses;

    static DesignCatalogs from_json(const nlohmann::json& equipment_document,
                                    const nlohmann::json& definitions_document);
    // Reads starting-equipment.json and starting-item-definitions.json from a
    // directory, plus item-definitions.json (the export of every equippable
    // item, design generator export), stat-definitions.json (which
    // item stats display as percentages and keep fractional values), item-equipped-effects.json
    // (the effects each item lists and their rarity gates), quest-items.json (which of
    // them are quest items, design generator), untradeable-items.json
    // (which are not tradeable, design generator), unvendorable-items.json
    // (which no vendor buys, design generator), crafting-recipes.json
    // (what a processed resource is made from, for the bag order),
    // item-inventory-filters.json (each item's InventoryFilterType,
    // design generator), item-resource-tags.json (which go to
    // the worn bags, design generator) and set-bonuses.json (the gear set
    // bonuses) when they are there. Without
    // untradeable-items.json nothing is untradeable and `NO UNTRADEABLE ITEMS`
    // is logged: the trade settle refuses nothing for it.
    static DesignCatalogs load(const std::filesystem::path& directory);
    static DesignCatalogs from_json(const nlohmann::json& equipment_document, const nlohmann::json& definitions_document,
                                    const nlohmann::json& all_definitions_document);
};
}
