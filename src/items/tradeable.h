#pragma once
#include "items/design_catalogs.h"
#include "items/inventory.h"

namespace aoc::items {

/// Whether `item` is an item whose record is not Tradeable: ItemDefinition::untradeable, set from design/untradeable-items.json (design generator,
/// read in design_catalogs.cpp). An instance whose record the catalog has no definition of is not untradeable by this: nothing says that it is not Tradeable.
/// The one rule of it: the player trade's settle refuses such an item (docs/player-trade.md section 14, "The settle", decided 2026-10-24), and so does the
/// marketplace's listing. Pure.
bool is_untradeable(const DesignCatalogs& catalogs, const ItemInstance& item);

}  // namespace aoc::items
