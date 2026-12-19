#pragma once
#include "world/attributes.h"
#include <map>
#include <string>
#include <limits>
namespace aoc::world {
// Flat, whole attribute points, keyed by stable equipment/buff source. A
// source may lower an attribute: design/item-definitions.json's
// StatTesting_Torso carries -10 on all six, and refusing it failed its
// wearer's whole equipment update, appearance included. A total below zero
// is zero -- every attribute's `value_min` is "0"
// (design/stat-definitions.json), the floor the stat sheet applies as well
// (stats/stat_sheet.h, docs/stat-system.md).
// Sources add together; setting the same source/attribute replaces its value.
// Ordered storage makes accumulation independent of insertion order.
class AttributeModifiers {
public:
    bool set(const std::string& source, Attribute attribute, float value);
    bool remove(const std::string& source) { validate_source(source); return sources_.erase(source) != 0; }
    bool empty() const { return sources_.empty(); }
    AttributeSet apply(const AttributeSet& base) const;
private:
    static void validate_source(const std::string& source);
    std::map<std::string,std::array<float,6>> sources_;
};
}