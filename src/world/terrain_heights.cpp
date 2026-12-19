// Holds the bodies moved out of terrain_heights.h.
// The header's own file comment explains the thing.
#include "world/terrain_heights.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace aoc::world {

TerrainHeights TerrainHeights::load(const std::filesystem::path& file) {
        TerrainHeights terrain;
        std::ifstream in(file, std::ios::binary);
        if (!in) return terrain;
        char magic[8];
        uint32_t version = 0, count = 0;
        in.read(magic, sizeof magic);
        in.read(reinterpret_cast<char*>(&version), sizeof version);
        in.read(reinterpret_cast<char*>(terrain.origin_), sizeof terrain.origin_);
        in.read(reinterpret_cast<char*>(terrain.scale_), sizeof terrain.scale_);
        in.read(reinterpret_cast<char*>(&terrain.quads_), sizeof terrain.quads_);
        in.read(reinterpret_cast<char*>(&terrain.step_), sizeof terrain.step_);
        in.read(reinterpret_cast<char*>(&terrain.samples_), sizeof terrain.samples_);
        in.read(reinterpret_cast<char*>(&count), sizeof count);
        if (!in || std::memcmp(magic, kMagic, sizeof magic) != 0 || version != kVersion) {
            terrain.problem_ = "not a version 1 terrain file";
            return terrain;
        }
        // Bounded first: a landscape component is at most 510 quads, and past
        // a few thousand `samples_` could wrap and the size check overflow.
        if (terrain.quads_ > 4096 || terrain.step_ == 0 || terrain.quads_ < terrain.step_ ||
            terrain.quads_ % terrain.step_ != 0 ||
            terrain.samples_ != terrain.quads_ / terrain.step_ + 1 || count > 1u << 20 ||
            !(terrain.scale_[0] > 0) || !(terrain.scale_[1] > 0)) {
            terrain.problem_ = "its grid does not hold together";
            return terrain;
        }
        std::vector<std::pair<int32_t, int32_t>> bases(count);
        for (auto& [x, y] : bases) {
            in.read(reinterpret_cast<char*>(&x), sizeof x);
            in.read(reinterpret_cast<char*>(&y), sizeof y);
        }
        if (!in) {
            terrain.problem_ = "its table is cut short";
            return terrain;
        }
        const uint64_t data = static_cast<uint64_t>(in.tellg());
        const uint64_t block = uint64_t{terrain.samples_} * terrain.samples_ * sizeof(uint16_t);
        std::error_code error;
        if (std::filesystem::file_size(file, error) < data + block * count || error) {
            terrain.problem_ = "its heights are cut short";
            return terrain;
        }
        for (uint32_t i = 0; i < count; ++i) terrain.components_.emplace(bases[i], data + block * i);
        terrain.file_ = file;
        return terrain;
}

std::optional<double> TerrainHeights::ground(double x, double y) const {
        if (empty()) return std::nullopt;
        const double qx = (x - origin_[0]) / scale_[0], qy = (y - origin_[1]) / scale_[1];
        if (!std::isfinite(qx) || !std::isfinite(qy)) return std::nullopt;
        const auto bx = static_cast<int32_t>(std::floor(qx / quads_)) * static_cast<int32_t>(quads_);
        const auto by = static_cast<int32_t>(std::floor(qy / quads_)) * static_cast<int32_t>(quads_);
        const auto it = components_.find({bx, by});
        if (it == components_.end()) return std::nullopt;
        const auto* heights = heights_at(it->second);
        if (!heights) return std::nullopt;
        const double u = (qx - bx) / step_, v = (qy - by) / step_;
        const uint32_t last = samples_ - 1;
        const uint32_t i = std::min(static_cast<uint32_t>(u), last - 1), j = std::min(static_cast<uint32_t>(v), last - 1);
        const double fu = std::min(std::max(u - i, 0.0), 1.0), fv = std::min(std::max(v - j, 0.0), 1.0);
        const auto at = [&](uint32_t a, uint32_t b) { return static_cast<double>((*heights)[b * samples_ + a]); };
        const double raw = at(i, j) * (1 - fu) * (1 - fv) + at(i + 1, j) * fu * (1 - fv) +
                           at(i, j + 1) * (1 - fu) * fv + at(i + 1, j + 1) * fu * fv;
        return origin_[2] + (raw - 32768.0) / 128.0 * scale_[2];
}

std::optional<double> TerrainHeights::rise(double from_x, double from_y, double to_x, double to_y) const {
        const auto from = ground(from_x, from_y), to = ground(to_x, to_y);
        if (!from || !to) return std::nullopt;
        return *to - *from;
}

const std::vector<uint16_t>* TerrainHeights::heights_at(uint64_t offset) const {
        if (const auto it = loaded_.find(offset); it != loaded_.end()) return &it->second;
        std::vector<uint16_t> heights(size_t{samples_} * samples_);
        std::ifstream in(file_, std::ios::binary);
        in.seekg(static_cast<std::streamoff>(offset));
        in.read(reinterpret_cast<char*>(heights.data()), static_cast<std::streamsize>(heights.size() * sizeof(uint16_t)));
        if (!in) return nullptr;
        return &loaded_.emplace(offset, std::move(heights)).first->second;
}

}  // namespace aoc::world
