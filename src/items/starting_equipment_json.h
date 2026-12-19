#pragma once
#include "items/inventory.h"
#include <charconv>
#include <nlohmann/json.hpp>
namespace aoc::items {
// Adapter for the verified design export. Never silently fall back to Mage or
// convert fractional/negative JSON values into IDs or slot numbers.
StartingEquipmentCatalog load_starting_equipment(const nlohmann::json& document);
}