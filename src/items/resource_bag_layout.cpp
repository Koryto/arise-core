// Holds the bodies moved out of resource_bag_layout.h.
// The header's own file comment explains the thing.
#include "items/resource_bag_layout.h"

#include <stdexcept>

namespace aoc::items {

ResourceBagLayout::ResourceBagLayout(ResourceBagDefinition grid)
    : width_(static_cast<uint32_t>(grid.width)), height_(static_cast<uint32_t>(grid.height)), cells_(grid.capacity(), false), blocked_(grid.capacity(), false) {
    grid.validate();
    for (uint32_t y=0; y<height_; ++y) for (uint32_t x=0; x<width_; ++x)
        if (grid.blocked(x,y)) cells_[y*width_+x]=blocked_[y*width_+x]=true;
}

bool ResourceBagLayout::fits(uint32_t slot, ItemFootprint footprint) const {
    if (!footprint.width || !footprint.height || slot>=cells_.size()) return false;
    const uint32_t x=slot%width_, y=slot/width_;
    if (x+footprint.width>width_ || y+footprint.height>height_) return false;
    for (uint32_t dy=0; dy<footprint.height; ++dy)
        for (uint32_t dx=0; dx<footprint.width; ++dx)
            if (cells_[(y+dy)*width_+x+dx]) return false;
    return true;
}

void ResourceBagLayout::place(uint32_t slot, ItemFootprint footprint) {
    if (!fits(slot,footprint)) throw std::invalid_argument("Item does not fit at that bag position");
    const uint32_t x=slot%width_, y=slot/width_;
    for (uint32_t dy=0; dy<footprint.height; ++dy)
        for (uint32_t dx=0; dx<footprint.width; ++dx) cells_[(y+dy)*width_+x+dx]=true;
}

void ResourceBagLayout::occupy(uint32_t slot, ItemFootprint footprint) {
    if (slot>=cells_.size()) return;
    const uint32_t x=slot%width_, y=slot/width_;
    for (uint32_t dy=0; dy<footprint.height; ++dy)
        for (uint32_t dx=0; dx<footprint.width; ++dx)
            if (y+dy<height_ && x+dx<width_) cells_[(y+dy)*width_+x+dx]=true;
}

void ResourceBagLayout::release(uint32_t slot, ItemFootprint footprint) {
    const uint32_t x=slot%width_, y=slot/width_;
    for (uint32_t dy=0; dy<footprint.height; ++dy)
        for (uint32_t dx=0; dx<footprint.width; ++dx)
            if (y+dy<height_ && x+dx<width_ && !blocked_[(y+dy)*width_+x+dx]) cells_[(y+dy)*width_+x+dx]=false;
}

}  // namespace aoc::items
