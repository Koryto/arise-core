#pragma once

// Fixed points -- the sites of a world-object list, which never move once loaded -- by square cell, so "which of them
// stand near here" does not walk every one of them for every connection (docs/load-test.md: the quest objects and the
// lifts were 230 ms of every 5 s at 600 swarm bots, all of it distances to sites half a map away).
//
// Built for one list: `ensure` builds it again when it is handed another (a reload replaces the vector: other storage,
// or another size). `for_each_near` gives every point whose cell the square of `radius_cm` round (x, y) touches, in no order:
// a superset of the points within `radius_cm` in the plane, which the caller still measures as it did.
// (Named `for_each_near` rather than `near`, which Windows `<minwindef.h>` defines as an empty macro.)

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::util {

class PointGrid {
public:
    // `position(i)` gives point i's (x, y) in cm, for i in [0, count).
    template <class Position>
    void ensure(const void* list, size_t count, double cell_cm, Position&& position) {
        if (list == list_ && count == count_ && cell_cm == cell_cm_) return;
        list_ = list;
        count_ = count;
        cell_cm_ = cell_cm > 0 ? cell_cm : 1.0;
        cells_.clear();
        for (size_t i = 0; i < count; ++i) {
            const auto [x, y] = position(i);
            cells_[key(cell(x), cell(y))].push_back(i);
        }
    }

    template <class Fn>
    void for_each_near(double x, double y, double radius_cm, Fn&& fn) const {
        const auto x0 = cell(x - radius_cm), x1 = cell(x + radius_cm);
        const auto y0 = cell(y - radius_cm), y1 = cell(y + radius_cm);
        for (auto cx = x0; cx <= x1; ++cx)
            for (auto cy = y0; cy <= y1; ++cy) {
                const auto found = cells_.find(key(cx, cy));
                if (found == cells_.end()) continue;
                for (const auto i : found->second) fn(i);
            }
    }

private:
    int32_t cell(double v) const { return static_cast<int32_t>(std::floor(v / cell_cm_)); }
    static uint64_t key(int32_t cx, int32_t cy) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
    }

    const void* list_ = nullptr;
    size_t count_ = 0;
    double cell_cm_ = 0;
    std::unordered_map<uint64_t, std::vector<size_t>> cells_;
};

}  // namespace aoc::util
