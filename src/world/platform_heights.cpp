// Holds the bodies for platform_heights.h; its file comment explains the thing.
#include "world/platform_heights.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace aoc::world {

namespace {
// Bounds on what a header may claim, before anything is multiplied: twelve levels and 26 nodes today, a level 1072
// vertices on a side.
constexpr uint32_t kMostLevels = 256, kMostNodes = 4096, kMostSide = 8192;
}  // namespace

PlatformHeights PlatformHeights::load(const std::filesystem::path& file) {
    PlatformHeights out;
    std::ifstream in(file, std::ios::binary);
    if (!in) return out;
    char magic[8];
    uint32_t version = 0, level_count = 0, node_count = 0, reserved = 0;
    in.read(magic, sizeof magic);
    in.read(reinterpret_cast<char*>(&version), sizeof version);
    in.read(reinterpret_cast<char*>(&level_count), sizeof level_count);
    in.read(reinterpret_cast<char*>(&node_count), sizeof node_count);
    in.read(reinterpret_cast<char*>(&reserved), sizeof reserved);
    if (!in || std::memcmp(magic, kMagic, sizeof magic) != 0 || version != kVersion) {
        out.problem_ = "not a version 1 node platform heights file";
        return out;
    }
    if (level_count == 0 || level_count > kMostLevels || node_count == 0 || node_count > kMostNodes) {
        out.problem_ = "its tables do not hold together";
        return out;
    }
    std::error_code error;
    const uint64_t size = std::filesystem::file_size(file, error);
    if (error) {
        out.problem_ = "its size could not be read";
        return out;
    }
    std::vector<Level> levels(level_count);
    for (auto& level : levels) {
        char name[64];
        in.read(name, sizeof name);
        in.read(reinterpret_cast<char*>(level.origin), sizeof level.origin);
        in.read(reinterpret_cast<char*>(level.scale), sizeof level.scale);
        in.read(reinterpret_cast<char*>(&level.columns), sizeof level.columns);
        in.read(reinterpret_cast<char*>(&level.rows), sizeof level.rows);
        in.read(reinterpret_cast<char*>(&level.offset), sizeof level.offset);
        if (!in) {
            out.problem_ = "its level table is cut short";
            return out;
        }
        level.name.assign(name, std::find(name, name + sizeof name, '\0'));
        if (level.columns < 2 || level.rows < 2 || level.columns > kMostSide || level.rows > kMostSide ||
            !(level.scale[0] > 0) || !(level.scale[1] > 0)) {
            out.problem_ = level.name + ": its grid does not hold together";
            return out;
        }
        const uint64_t block = uint64_t{level.columns} * level.rows * sizeof(uint16_t);
        if (level.offset > size || block > size - level.offset) {
            out.problem_ = level.name + ": its heights are cut short";
            return out;
        }
    }
    std::unordered_map<int64_t, Node> nodes;
    for (uint32_t i = 0; i < node_count; ++i) {
        int64_t guid = 0;
        Node node;
        uint32_t pad = 0;
        in.read(reinterpret_cast<char*>(&guid), sizeof guid);
        in.read(reinterpret_cast<char*>(node.prop), sizeof node.prop);
        in.read(reinterpret_cast<char*>(&node.level), sizeof node.level);
        in.read(reinterpret_cast<char*>(&pad), sizeof pad);
        if (!in) {
            out.problem_ = "its node table is cut short";
            return out;
        }
        if (node.level >= level_count) {
            out.problem_ = "a node names a level the file does not hold";
            return out;
        }
        nodes.emplace(guid, node);
    }
    out.levels_ = std::move(levels);
    out.nodes_ = std::move(nodes);
    out.file_ = file;
    return out;
}

std::optional<double> PlatformHeights::over_node(int64_t guid, double x, double y) const {
    const auto node = nodes_.find(guid);
    if (node == nodes_.end()) return std::nullopt;
    const auto& level = levels_[node->second.level];
    const double fx = (x - node->second.prop[0] - level.origin[0]) / level.scale[0];
    const double fy = (y - node->second.prop[1] - level.origin[1]) / level.scale[1];
    if (!std::isfinite(fx) || !std::isfinite(fy) || fx < 0 || fy < 0 || fx >= level.columns - 1.0 || fy >= level.rows - 1.0)
        return std::nullopt;
    const auto* heights = heights_of(node->second.level);
    if (!heights) return std::nullopt;
    const auto vx = static_cast<uint32_t>(fx), vy = static_cast<uint32_t>(fy);
    const double tx = fx - vx, ty = fy - vy;
    const auto at = [&](uint32_t a, uint32_t b) { return (*heights)[size_t{vy + b} * level.columns + (vx + a)]; };
    const uint16_t h00 = at(0, 0), h10 = at(1, 0), h01 = at(0, 1), h11 = at(1, 1);
    if (!h00 || !h10 || !h01 || !h11) return std::nullopt;   // 0: no component holds that vertex
    const double raw = tx >= ty ? h00 + tx * (h10 - h00) + ty * (h11 - h10) : h00 + ty * (h01 - h00) + tx * (h11 - h01);
    return node->second.prop[2] + level.origin[2] + (raw - 32768.0) / 128.0 * level.scale[2];
}

const std::vector<uint16_t>* PlatformHeights::heights_of(uint32_t index) const {
    if (const auto it = loaded_.find(index); it != loaded_.end()) return &it->second;
    const auto& level = levels_[index];
    std::vector<uint16_t> heights(size_t{level.columns} * level.rows);
    std::ifstream in(file_, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(level.offset));
    in.read(reinterpret_cast<char*>(heights.data()), static_cast<std::streamsize>(heights.size() * sizeof(uint16_t)));
    if (!in) return nullptr;
    return &loaded_.emplace(index, std::move(heights)).first->second;
}

}  // namespace aoc::world
