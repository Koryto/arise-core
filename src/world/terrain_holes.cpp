#include "world/terrain_holes.h"

#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace aoc::world {

TerrainHoles TerrainHoles::load(const std::filesystem::path& path) {
    TerrainHoles out;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        out.problem_ = path.string() + ": not found";
        return out;
    }
    std::ifstream in(path, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // "AOCHOLE1", version, origin x y z, scale x y z (doubles), quads, vertices a side, count (tools/pak/Program.cs).
    constexpr size_t kHeader = 8 + 4 + 48 + 12;
    if (raw.size() < kHeader || std::memcmp(raw.data(), kMagic, 8) != 0) {
        out.problem_ = path.string() + " is not a tools/pak --terrain-holes file";
        return out;
    }
    uint32_t version = 0, count = 0;
    double origin[3], scale[3];
    std::memcpy(&version, raw.data() + 8, 4);
    std::memcpy(origin, raw.data() + 12, sizeof origin);
    std::memcpy(scale, raw.data() + 36, sizeof scale);
    std::memcpy(&out.quads_, raw.data() + 60, 4);
    std::memcpy(&out.side_, raw.data() + 64, 4);
    std::memcpy(&count, raw.data() + 68, 4);
    if (version != kVersion || out.quads_ == 0 || out.side_ == 0 || out.scale_[0] < 0 ||
        !(scale[0] > 0) || !(scale[1] > 0) || !std::isfinite(origin[0]) || !std::isfinite(origin[1])) {
        out.problem_ = path.string() + " has an invalid header";
        return out;
    }
    out.origin_[0] = origin[0], out.origin_[1] = origin[1], out.scale_[0] = scale[0], out.scale_[1] = scale[1];
    const size_t bytes = (static_cast<size_t>(out.side_) * out.side_ + 7) / 8;
    size_t at = kHeader;
    for (uint32_t k = 0; k < count; ++k) {
        if (at + 8 + bytes > raw.size()) {
            out.problem_ = path.string() + " is cut short";
            out.bits_.clear();
            return out;
        }
        int32_t base[2];
        std::memcpy(base, raw.data() + at, 8);
        out.bits_[{base[0], base[1]}].assign(raw.data() + at + 8, raw.data() + at + 8 + bytes);
        at += 8 + bytes;
    }
    return out;
}

bool TerrainHoles::hole(double x, double y) const {
    if (bits_.empty() || !std::isfinite(x) || !std::isfinite(y)) return false;
    const auto qx = static_cast<int64_t>(std::llround((x - origin_[0]) / scale_[0]));
    const auto qy = static_cast<int64_t>(std::llround((y - origin_[1]) / scale_[1]));
    const int64_t q = quads_;
    const auto bx = static_cast<int32_t>((qx >= 0 ? qx : qx - q + 1) / q * q);
    const auto by = static_cast<int32_t>((qy >= 0 ? qy : qy - q + 1) / q * q);
    const auto it = bits_.find({bx, by});
    if (it == bits_.end()) return false;
    const int64_t lx = qx - bx, ly = qy - by;
    if (lx < 0 || ly < 0 || lx >= static_cast<int64_t>(side_) || ly >= static_cast<int64_t>(side_)) return false;
    const auto k = static_cast<size_t>(ly * side_ + lx);
    return (k >> 3) < it->second.size() && ((it->second[k >> 3] >> (k & 7)) & 1) != 0;
}

}  // namespace aoc::world
