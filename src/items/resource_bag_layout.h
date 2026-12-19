#pragma once
#include "items/item_definition_catalog.h"
#include <stdexcept>
#include <vector>

namespace aoc::items {
// Cell occupancy of a UResourceStorageComponent's grid: a worn resource bag,
// or a warehouse material tab (WarehouseService::plan_claim). A slot index
// addresses the cell (slot % width, slot / width); an item anchored there
// covers its footprint to the right and downwards. The client lays items out
// the same way and only asks the server to confirm a placement
// (docs/resource-bag-wire.md).
class ResourceBagLayout {
public:
    /* The body moved to resource_bag_layout.cpp; the initializer list that
       went with it reads:
        : width_(static_cast<uint32_t>(grid.width)), height_(static_cast<uint32_t>(grid.height)), cells_(grid.capacity(), false), blocked_(grid.capacity(), false) {
    */
    explicit ResourceBagLayout(ResourceBagDefinition grid);
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    // True when the footprint anchored at `slot` lies inside the grid and on free cells.
    bool fits(uint32_t slot, ItemFootprint footprint) const;
    // Occupies the footprint; throws when it does not fit.
    void place(uint32_t slot, ItemFootprint footprint);
    // Marks the cells the footprint anchored at `slot` covers inside the grid
    // as taken, whatever they held, and never refuses: the cells past an edge
    // are clipped, a slot past the grid is ignored. The client builds its
    // matrix so (protocol-ref writes each covered cell), so stacks that already
    // overlap, or run past the edge, still count for the cells they do cover.
    // `place` stays the strict one.
    void occupy(uint32_t slot, ItemFootprint footprint);
    void release(uint32_t slot, ItemFootprint footprint);
private:
    uint32_t width_, height_;
    std::vector<bool> cells_, blocked_; // blocked cells stay occupied for good
};
}