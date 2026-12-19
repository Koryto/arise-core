#pragma once
// A terrain/node-platform-heights.bin written by hand for a test: the layout design generator writes
// and world/platform_heights.h reads.
#include "world/platform_heights.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace aoc::tests {

struct PlatformHeightsLevel {
    std::string name;
    std::array<double, 3> origin{}, scale{100.0, 100.0, 100.0};
    uint32_t columns = 0, rows = 0;
    std::vector<uint16_t> heights;   // row (y) by row
};

struct PlatformHeightsNode {
    int64_t guid = 0;
    std::array<double, 3> prop{};
    uint32_t level = 0;
};

inline std::filesystem::path write_platform_heights(const std::filesystem::path& file,
                                                    const std::vector<PlatformHeightsLevel>& levels,
                                                    const std::vector<PlatformHeightsNode>& nodes) {
    std::ofstream out(file, std::ios::binary);
    const auto put = [&](auto value) { out.write(reinterpret_cast<const char*>(&value), sizeof value); };
    out.write(aoc::world::PlatformHeights::kMagic, 8);
    put(aoc::world::PlatformHeights::kVersion);
    put(static_cast<uint32_t>(levels.size()));
    put(static_cast<uint32_t>(nodes.size()));
    put(uint32_t{0});
    uint64_t offset = 8 + 4 * 4 + levels.size() * (64 + 6 * 8 + 2 * 4 + 8) + nodes.size() * (8 + 3 * 8 + 2 * 4);
    for (const auto& level : levels) {
        std::array<char, 64> name{};
        level.name.copy(name.data(), name.size() - 1);
        out.write(name.data(), name.size());
        for (const auto v : level.origin) put(v);
        for (const auto v : level.scale) put(v);
        put(level.columns);
        put(level.rows);
        put(offset);
        offset += level.heights.size() * sizeof(uint16_t);
    }
    for (const auto& node : nodes) {
        put(node.guid);
        for (const auto v : node.prop) put(v);
        put(node.level);
        put(uint32_t{0});
    }
    for (const auto& level : levels)
        out.write(reinterpret_cast<const char*>(level.heights.data()),
                  static_cast<std::streamsize>(level.heights.size() * sizeof(uint16_t)));
    return file;
}

}  // namespace aoc::tests
