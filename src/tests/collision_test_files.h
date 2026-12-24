#pragma once
// Small structure-collision and heights files in `tools/pak --collision`'s
// and `tools/pak --terrain`'s own shapes, for a test to write and load
// (world/structure_collision.h, world/terrain_heights.h), shared by
// test_structure_collision, test_creature_ground and test_line_of_sight.
#include "world/structure_collision.h"
#include "world/terrain_heights.h"
#include "world/terrain_holes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace aoc::test_files {

template <class T>
void put(std::ofstream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof value);
}

struct TestMesh {
    std::string name;
    std::vector<float> v;       // 3 a vertex
    std::vector<uint32_t> i;    // 3 a triangle, facing out
};

struct TestPlacement {
    uint32_t mesh, flags;
    std::array<float, 12> m;    // world = m * local + column 3, x and y from the tile's corner
};

struct TestTile {
    int32_t tx, ty;
    std::vector<TestPlacement> placements;
};

/// The box [-h, h]^3, every face looking out.
inline TestMesh box(const std::string& name, float h) {
    TestMesh m{name, {}, {}};
    for (int k = 0; k < 8; ++k) {
        m.v.push_back((k & 1) ? h : -h);
        m.v.push_back((k & 2) ? h : -h);
        m.v.push_back((k & 4) ? h : -h);
    }
    m.i = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};
    return m;
}

/// Placed at (x, y, z), scaled (sx, sy, sz).
inline std::array<float, 12> at(float x, float y, float z, float sx = 1, float sy = 1, float sz = 1) {
    return {sx, 0, 0, x, 0, sy, 0, y, 0, 0, sz, z};
}

/// `cut_at` > 0 truncates the file to that many bytes, for the loader's refusals.
inline void write_collision(const std::filesystem::path& file, const std::vector<TestMesh>& meshes,
                            const std::vector<TestTile>& tiles, double tile = 25600.0, size_t cut_at = 0) {
    using aoc::world::StructureCollision;
    std::ofstream out(file, std::ios::binary);
    out.write(StructureCollision::kMagic, 8);
    put<uint32_t>(out, StructureCollision::kVersion);
    put<uint32_t>(out, static_cast<uint32_t>(meshes.size()));
    put<uint32_t>(out, static_cast<uint32_t>(tiles.size()));
    put<uint32_t>(out, 0);
    put<double>(out, tile);
    for (int k = 0; k < 4; ++k) put<double>(out, 0.0);
    const auto patch = out.tellp();
    for (int k = 0; k < 4; ++k) put<uint64_t>(out, 0);
    std::vector<uint64_t> mesh_at, tile_at;
    std::vector<std::array<float, 6>> bounds;
    for (const auto& m : meshes) {
        std::array<float, 6> b = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
        for (size_t k = 0; k < m.v.size(); ++k) {
            b[k % 3] = std::min(b[k % 3], m.v[k]);
            b[3 + k % 3] = std::max(b[3 + k % 3], m.v[k]);
        }
        bounds.push_back(b);
        mesh_at.push_back(static_cast<uint64_t>(out.tellp()));
        for (size_t k = 0; k < m.v.size(); ++k) {
            const double span = double(b[3 + k % 3]) - b[k % 3];
            put<uint16_t>(out, static_cast<uint16_t>(span > 0 ? std::lround((m.v[k] - b[k % 3]) / span * 65535.0) : 0));
        }
        for (const auto i : m.i) put<uint16_t>(out, static_cast<uint16_t>(i));
    }
    for (const auto& t : tiles) {
        tile_at.push_back(static_cast<uint64_t>(out.tellp()));
        for (const auto& p : t.placements) {
            put(out, p.mesh);
            put(out, p.flags);
            for (const float f : p.m) put(out, f);
        }
    }
    const auto names_at = static_cast<uint64_t>(out.tellp());
    for (const auto& m : meshes) {
        put<uint16_t>(out, static_cast<uint16_t>(m.name.size()));
        out.write(m.name.data(), static_cast<std::streamsize>(m.name.size()));
    }
    const auto names_bytes = static_cast<uint64_t>(out.tellp()) - names_at;
    const auto mesh_table = static_cast<uint64_t>(out.tellp());
    for (size_t k = 0; k < meshes.size(); ++k) {
        put<uint64_t>(out, mesh_at[k]);
        put<uint32_t>(out, static_cast<uint32_t>(meshes[k].v.size() / 3));
        put<uint32_t>(out, static_cast<uint32_t>(meshes[k].i.size() / 3));
        for (const float f : bounds[k]) put(out, f);
        put<uint32_t>(out, 0);
        put<uint32_t>(out, 0);
    }
    const auto tile_table = static_cast<uint64_t>(out.tellp());
    for (size_t k = 0; k < tiles.size(); ++k) {
        put(out, tiles[k].tx);
        put(out, tiles[k].ty);
        put<uint64_t>(out, tile_at[k]);
        put<uint32_t>(out, static_cast<uint32_t>(tiles[k].placements.size()));
        put<uint32_t>(out, 0);
        std::array<float, 6> b = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
        for (const auto& p : tiles[k].placements) {
            const auto& mb = bounds[p.mesh];
            for (int c = 0; c < 8; ++c) {
                const float l[3] = {(c & 1) ? mb[3] : mb[0], (c & 2) ? mb[4] : mb[1], (c & 4) ? mb[5] : mb[2]};
                for (int r = 0; r < 3; ++r) {
                    const float w = p.m[4 * r] * l[0] + p.m[4 * r + 1] * l[1] + p.m[4 * r + 2] * l[2] + p.m[4 * r + 3];
                    b[r] = std::min(b[r], w);
                    b[3 + r] = std::max(b[3 + r], w);
                }
            }
        }
        for (const float f : b) put(out, f);
    }
    out.seekp(patch);
    put(out, mesh_table);
    put(out, tile_table);
    put(out, names_at);
    put(out, names_bytes);
    out.close();
    if (cut_at) std::filesystem::resize_file(file, cut_at);
}

/// A flat landscape at z 0 over [-50000, 50000]^2: one 1000-quad component
/// sampled every 500 quads, scale 100.
inline void write_flat_terrain(const std::filesystem::path& file) {
    using aoc::world::TerrainHeights;
    std::ofstream out(file, std::ios::binary);
    out.write(TerrainHeights::kMagic, 8);
    put<uint32_t>(out, TerrainHeights::kVersion);
    for (const double v : {-50000.0, -50000.0, 0.0, 100.0, 100.0, 100.0}) put(out, v);
    for (const uint32_t v : {1000u, 500u, 3u, 1u}) put(out, v);
    put<int32_t>(out, 0);
    put<int32_t>(out, 0);
    for (int k = 0; k < 9; ++k) put<uint16_t>(out, 32768);
}

inline constexpr double kPi = 3.14159265358979323846;

/// The landscape `write_ramp` writes: flat at 0 for x <= 0, a ramp at `slope_deg` from x 0 to x `length_cm`, flat at its top
/// past that.
inline double ramp_height(double x, double slope_deg, double length_cm = 1000.0) {
    return std::clamp(x, 0.0, length_cm) * std::tan(slope_deg * kPi / 180.0);
}

/// One landscape component over [-5000, 5000]^2 at 10 cm a quad, its heights every 10 quads (a metre): `tools/pak --terrain`'s
/// shape (terrain_heights.cpp), a ramp (`ramp_height`) at `slope_deg`. Written to the temp directory; the path comes back.
inline std::filesystem::path write_ramp(const std::string& name, double slope_deg, double length_cm = 1000.0) {
    using aoc::world::TerrainHeights;
    const auto file = std::filesystem::temp_directory_path() / name;
    std::ofstream out(file, std::ios::binary);
    out.write(TerrainHeights::kMagic, 8);
    put<uint32_t>(out, TerrainHeights::kVersion);
    for (const double v : {-5000.0, -5000.0, 0.0, 10.0, 10.0, 100.0}) put(out, v);
    for (const uint32_t v : {1000u, 10u, 101u, 1u}) put(out, v);
    put<int32_t>(out, 0);
    put<int32_t>(out, 0);
    for (int j = 0; j < 101; ++j)
        for (int i = 0; i < 101; ++i) {
            const double h = ramp_height(-5000.0 + 100.0 * i, slope_deg, length_cm);
            put<uint16_t>(out, static_cast<uint16_t>(std::lround(32768.0 + h / 100.0 * 128.0)));
        }
    return file;
}

/// One landscape component over [-50000, 50000]^2 at scale 100, its heights
/// sampled every 100 quads (10000 cm): `heights_cm[j * 11 + i]` is the ground
/// at (-50000 + 10000 i, -50000 + 10000 j), at most 25 m either way.
inline void write_terrain(const std::filesystem::path& file, const std::array<double, 121>& heights_cm) {
    using aoc::world::TerrainHeights;
    std::ofstream out(file, std::ios::binary);
    out.write(TerrainHeights::kMagic, 8);
    put<uint32_t>(out, TerrainHeights::kVersion);
    for (const double v : {-50000.0, -50000.0, 0.0, 100.0, 100.0, 100.0}) put(out, v);
    for (const uint32_t v : {1000u, 100u, 11u, 1u}) put(out, v);
    put<int32_t>(out, 0);
    put<int32_t>(out, 0);
    for (const double h : heights_cm)
        put<uint16_t>(out, static_cast<uint16_t>(std::lround(32768.0 + h / 100.0 * 128.0)));
}

/// A TerrainHoles file (AOCHOLE1) over the 1000-quad landscape `write_terrain` writes (origin -50000, -50000; scale 100): the quads
/// [qx0, qx1] x [qy0, qy1] are visibility holes. (x [-9000, -6000], y [-1000, 1000] is qx 410..440, qy 490..510.)
inline void write_holes(const std::filesystem::path& file, int qx0, int qx1, int qy0, int qy1) {
    const uint32_t ver = 1, quads = 1000, side = 1001, count = 1;
    const double origin[3] = {-50000.0, -50000.0, 0.0}, scale[3] = {100.0, 100.0, 100.0};
    const int32_t base[2] = {0, 0};
    std::vector<uint8_t> bits((static_cast<size_t>(side) * side + 7) / 8, 0);
    for (int y = qy0; y <= qy1; ++y)
        for (int x = qx0; x <= qx1; ++x) {
            const size_t k = static_cast<size_t>(y) * side + static_cast<size_t>(x);
            bits[k >> 3] |= static_cast<uint8_t>(1u << (k & 7));
        }
    std::ofstream out(file, std::ios::binary);
    out.write(aoc::world::TerrainHoles::kMagic, 8);
    out.write(reinterpret_cast<const char*>(&ver), 4);
    out.write(reinterpret_cast<const char*>(origin), sizeof origin);
    out.write(reinterpret_cast<const char*>(scale), sizeof scale);
    out.write(reinterpret_cast<const char*>(&quads), 4);
    out.write(reinterpret_cast<const char*>(&side), 4);
    out.write(reinterpret_cast<const char*>(&count), 4);
    out.write(reinterpret_cast<const char*>(base), sizeof base);
    out.write(reinterpret_cast<const char*>(bits.data()), static_cast<std::streamsize>(bits.size()));
}

/// An AOCSLND1 secondary cave landscape: one flat component of `quads` x `quads` quads (scale 100), no holes, its corner at
/// (x, y), flat at z.
inline void write_secondary_landscape(const std::filesystem::path& file, double x, double y, double z, uint32_t quads) {
    const uint32_t ver = 1, count = 1, samples = quads + 1;
    const double origin[3] = {x, y, z}, scale[3] = {100.0, 100.0, 100.0}, yaw = 0.0;
    const uint8_t has_holes = 0;
    std::ofstream out(file, std::ios::binary);
    out.write("AOCSLND1", 8);
    out.write(reinterpret_cast<const char*>(&ver), 4);
    out.write(reinterpret_cast<const char*>(&count), 4);
    out.write(reinterpret_cast<const char*>(origin), sizeof origin);
    out.write(reinterpret_cast<const char*>(scale), sizeof scale);
    out.write(reinterpret_cast<const char*>(&yaw), sizeof yaw);
    out.write(reinterpret_cast<const char*>(&quads), 4);
    out.write(reinterpret_cast<const char*>(&samples), 4);
    out.write(reinterpret_cast<const char*>(&has_holes), 1);
    const std::vector<uint16_t> heights(static_cast<size_t>(samples) * samples, 32768);
    out.write(reinterpret_cast<const char*>(heights.data()), static_cast<std::streamsize>(heights.size() * 2));
}

// A prism along y over [-300, 300] under a top profile of (x, z) points left
// to right, closed down to z -100: a chamfer between two flats, written in
// `tools/pak`'s shape (triangles facing out).
inline TestMesh profile_prism(const std::string& name, const std::vector<std::array<float, 2>>& top) {
    TestMesh m{name, {}, {}};
    const auto vert = [&](float x, float y, float z) {
        m.v.insert(m.v.end(), {x, y, z});
        return static_cast<uint32_t>(m.v.size() / 3 - 1);
    };
    // Edge a -> b of the profile, seen from -y with x right and z up and
    // going counter-clockwise, as a quad facing out.
    const auto edge = [&](std::array<float, 2> a, std::array<float, 2> b) {
        const auto a_lo = vert(a[0], -300, a[1]), a_hi = vert(a[0], 300, a[1]);
        const auto b_lo = vert(b[0], -300, b[1]), b_hi = vert(b[0], 300, b[1]);
        m.i.insert(m.i.end(), {a_lo, b_hi, b_lo, a_lo, a_hi, b_hi});
    };
    const float bottom = -100;
    const auto left = top.front(), right = top.back();
    edge({left[0], bottom}, {right[0], bottom});
    edge({right[0], bottom}, right);
    for (size_t k = top.size() - 1; k > 0; --k) edge(top[k], top[k - 1]);
    edge(left, {left[0], bottom});
    // The ends, y = -300 and y = 300: a trapezoid under each segment.
    for (size_t k = 0; k + 1 < top.size(); ++k) {
        const std::array<float, 2> p[4] = {{top[k][0], bottom}, {top[k + 1][0], bottom}, top[k + 1], top[k]};
        for (const float y : {-300.0f, 300.0f}) {
            uint32_t id[4];
            for (int j = 0; j < 4; ++j) id[j] = vert(p[j][0], y, p[j][1]);
            if (y < 0) m.i.insert(m.i.end(), {id[0], id[1], id[2], id[0], id[2], id[3]});
            else m.i.insert(m.i.end(), {id[0], id[2], id[1], id[0], id[3], id[2]});
        }
    }
    return m;
}

}  // namespace aoc::test_files
