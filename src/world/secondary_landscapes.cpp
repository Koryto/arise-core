#include "world/secondary_landscapes.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace aoc::world {

namespace {

constexpr double kPi = 3.14159265358979323846;

bool is_hole(const SecondaryLandscapes::Component& c, uint32_t ix, uint32_t iy) {
    if (c.holes.empty() || ix >= c.samples || iy >= c.samples) return false;
    const size_t k = static_cast<size_t>(iy) * c.samples + ix;
    return (k >> 3) < c.holes.size() && ((c.holes[k >> 3] >> (k & 7)) & 1) != 0;
}

bool eval_component(const SecondaryLandscapes::Component& c, double x, double y, double& z_out) {
    if (x < c.min_x || x > c.max_x || y < c.min_y || y > c.max_y) return false;
    const double dx = x - c.origin[0], dy = y - c.origin[1];
    const double lx = (c.cos_yaw * dx + c.sin_yaw * dy) / c.scale[0];
    const double ly = (-c.sin_yaw * dx + c.cos_yaw * dy) / c.scale[1];
    if (lx < 0.0 || ly < 0.0 || lx > static_cast<double>(c.quads) || ly > static_cast<double>(c.quads)) return false;
    if (!c.holes.empty()) {
        const auto rx = static_cast<uint32_t>(std::clamp<long long>(std::llround(lx), 0, c.quads));
        const auto ry = static_cast<uint32_t>(std::clamp<long long>(std::llround(ly), 0, c.quads));
        if (is_hole(c, rx, ry)) return false;
    }
    const uint32_t ix = std::min(static_cast<uint32_t>(std::floor(lx)), c.quads - 1);
    const uint32_t iy = std::min(static_cast<uint32_t>(std::floor(ly)), c.quads - 1);
    const double fx = lx - ix, fy = ly - iy;
    const double h00 = c.heights[static_cast<size_t>(iy) * c.samples + ix];
    const double h10 = c.heights[static_cast<size_t>(iy) * c.samples + ix + 1];
    const double h01 = c.heights[static_cast<size_t>(iy + 1) * c.samples + ix];
    const double h11 = c.heights[static_cast<size_t>(iy + 1) * c.samples + ix + 1];
    const double h = (h00 * (1.0 - fx) + h10 * fx) * (1.0 - fy) + (h01 * (1.0 - fx) + h11 * fx) * fy;
    z_out = c.origin[2] + (h - 32768.0) / 128.0 * c.scale[2];
    return true;
}

}  // namespace

SecondaryLandscapes SecondaryLandscapes::load(const std::filesystem::path& file) {
    SecondaryLandscapes out;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        out.problem_ = file.string() + ": not found";
        return out;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        out.problem_ = file.string() + ": cannot open";
        return out;
    }
    auto rd = [&](auto& v) -> bool {
        in.read(reinterpret_cast<char*>(&v), sizeof(v));
        return static_cast<bool>(in);
    };
    char magic[8] = {};
    uint32_t version = 0, count = 0;
    in.read(magic, 8);
    if (!rd(version) || !rd(count) || std::memcmp(magic, kMagic, 8) != 0 || version != kVersion || count > 10000) {
        out.problem_ = file.string() + " is not an AOCSLND1 v1 secondary-landscapes file";
        return out;
    }
    out.components_.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        Component c;
        uint8_t has_holes = 0;
        for (double& v : c.origin)
            if (!rd(v)) { out.problem_ = file.string() + " is cut short"; out.components_.clear(); return out; }
        for (double& v : c.scale)
            if (!rd(v)) { out.problem_ = file.string() + " is cut short"; out.components_.clear(); return out; }
        if (!rd(c.yaw_deg) || !rd(c.quads) || !rd(c.samples) || !rd(has_holes) ||
            c.quads == 0 || c.samples != c.quads + 1 || c.samples > 1025 ||
            !(c.scale[0] > 0) || !(c.scale[1] > 0) || !std::isfinite(c.yaw_deg)) {
            out.problem_ = file.string() + " has an invalid component header";
            out.components_.clear();
            return out;
        }
        const size_t n = static_cast<size_t>(c.samples) * c.samples;
        c.heights.resize(n);
        in.read(reinterpret_cast<char*>(c.heights.data()), static_cast<std::streamsize>(n * sizeof(uint16_t)));
        if (has_holes != 0) {
            const size_t nb = (n + 7) / 8;
            c.holes.resize(nb);
            in.read(reinterpret_cast<char*>(c.holes.data()), static_cast<std::streamsize>(nb));
        }
        if (!in) {
            out.problem_ = file.string() + " is cut short";
            out.components_.clear();
            return out;
        }
        const double rad = c.yaw_deg * kPi / 180.0;
        c.cos_yaw = std::cos(rad);
        c.sin_yaw = std::sin(rad);
        c.min_x = c.min_y = std::numeric_limits<double>::infinity();
        c.max_x = c.max_y = -std::numeric_limits<double>::infinity();
        const double span_x = c.quads * c.scale[0], span_y = c.quads * c.scale[1];
        for (const double lx : {0.0, span_x})
            for (const double ly : {0.0, span_y}) {
                const double wx = c.origin[0] + c.cos_yaw * lx - c.sin_yaw * ly;
                const double wy = c.origin[1] + c.sin_yaw * lx + c.cos_yaw * ly;
                c.min_x = std::min(c.min_x, wx);
                c.max_x = std::max(c.max_x, wx);
                c.min_y = std::min(c.min_y, wy);
                c.max_y = std::max(c.max_y, wy);
            }
        out.components_.push_back(std::move(c));
    }
    return out;
}

std::vector<SecondaryLandscapes::Sample> SecondaryLandscapes::samples(double x, double y) const {
    std::vector<Sample> out;
    if (components_.empty() || !std::isfinite(x) || !std::isfinite(y)) return out;
    for (const auto& c : components_) {
        double z = 0.0;
        if (!eval_component(c, x, y, z)) continue;
        float normal_z = 1.0f;
        double ze = 0, zw = 0, zn = 0, zs = 0;
        if (eval_component(c, x + 50.0, y, ze) && eval_component(c, x - 50.0, y, zw) &&
            eval_component(c, x, y + 50.0, zn) && eval_component(c, x, y - 50.0, zs)) {
            const double gx = (ze - zw) / 100.0, gy = (zn - zs) / 100.0;
            normal_z = static_cast<float>(1.0 / std::sqrt(1.0 + gx * gx + gy * gy));
        }
        // Deduplicate shared edge between adjacent components of the same secondary landscape.
        bool dup = false;
        for (const auto& existing : out)
            if (std::abs(existing.z - z) < 1.0) {
                dup = true;
                break;
            }
        if (!dup) out.push_back({z, normal_z});
    }
    return out;
}

}  // namespace aoc::world
