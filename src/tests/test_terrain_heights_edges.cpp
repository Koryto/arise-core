// The edge cases, refusals and exact interpolation boundaries of world/terrain_heights.h:
// grid invariants, header bounds, negative tile coordinates, exact limits of the loaded area,
// saddle interpolation between samples, cache retention on partial files, and inverted transforms.
#include "world/terrain_heights.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string_view>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::world::TerrainHeights;

namespace {

template <class T>
void put(std::ofstream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof value);
}

void write_header(std::ofstream& out,
                  const char* magic = TerrainHeights::kMagic,
                  uint32_t version = TerrainHeights::kVersion,
                  double ox = 0.0, double oy = 0.0, double oz = 0.0,
                  double sx = 100.0, double sy = 100.0, double sz = 128.0,
                  uint32_t quads = 4, uint32_t step = 2, uint32_t samples = 3,
                  uint32_t count = 0) {
    out.write(magic, 8);
    put<uint32_t>(out, version);
    for (const double v : {ox, oy, oz, sx, sy, sz}) put<double>(out, v);
    for (const uint32_t v : {quads, step, samples, count}) put<uint32_t>(out, v);
}

bool close(double value, double expected) {
    return std::abs(value - expected) < 1e-6;
}

}  // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path();

    // ---- Group 0: Header constants and default-constructed state -----------
    {
        // Capsule middle above ground constant: Lionhold measurement 74.7 cm cited in header.
        assert(TerrainHeights::kCapsuleMiddleAboveGroundCm == 74.7);
        assert(std::string_view(TerrainHeights::kMagic) == "AOCTERR1");
        assert(TerrainHeights::kVersion == 1);

        // Default-constructed terrain is empty, has no problem, and answers nothing.
        TerrainHeights def;
        assert(def.empty());
        assert(def.size() == 0);
        assert(def.problem().empty());
        assert(!def.ground(0.0, 0.0));
        assert(!def.ground(-1000.0, 2000.0));
        assert(!def.rise(0.0, 0.0, 100.0, 100.0));
    }

    // ---- Group 1: Header size and version check refusals in load() ----------
    {
        // A file cut short inside the 76-byte header is refused as not version 1.
        const auto p_short = dir / "aoc-terrain-edge-hdr-short.bin";
        {
            std::ofstream out(p_short, std::ios::binary);
            std::vector<char> buf(40, 0);
            out.write(buf.data(), buf.size());
        }
        const auto t_short = TerrainHeights::load(p_short);
        std::filesystem::remove(p_short);
        assert(t_short.empty() && t_short.size() == 0 && t_short.problem() == "not a version 1 terrain file");

        // A full header with magic other than AOCTERR1 is refused as not version 1.
        const auto p_magic = dir / "aoc-terrain-edge-bad-magic.bin";
        {
            std::ofstream out(p_magic, std::ios::binary);
            write_header(out, "AOCTERR0", 1);
        }
        const auto t_magic = TerrainHeights::load(p_magic);
        std::filesystem::remove(p_magic);
        assert(t_magic.empty() && t_magic.size() == 0 && t_magic.problem() == "not a version 1 terrain file");

        // Valid magic with version 0 is refused as not version 1.
        const auto p_v0 = dir / "aoc-terrain-edge-ver0.bin";
        {
            std::ofstream out(p_v0, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 0);
        }
        const auto t_v0 = TerrainHeights::load(p_v0);
        std::filesystem::remove(p_v0);
        assert(t_v0.empty() && t_v0.size() == 0 && t_v0.problem() == "not a version 1 terrain file");

        // Valid magic with version 2 is refused as not version 1.
        const auto p_v2 = dir / "aoc-terrain-edge-ver2.bin";
        {
            std::ofstream out(p_v2, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 2);
        }
        const auto t_v2 = TerrainHeights::load(p_v2);
        std::filesystem::remove(p_v2);
        assert(t_v2.empty() && t_v2.size() == 0 && t_v2.problem() == "not a version 1 terrain file");
    }

    // ---- Group 2: Grid validation limit boundaries and refusals ------------
    {
        // Quads upper bound: 4097 is refused; 4096 is the exact inclusive upper limit.
        const auto p_qover = dir / "aoc-terrain-edge-quads-over.bin";
        {
            std::ofstream out(p_qover, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4097, 4097, 2, 0);
        }
        const auto t_qover = TerrainHeights::load(p_qover);
        std::filesystem::remove(p_qover);
        assert(t_qover.empty() && t_qover.problem() == "its grid does not hold together");

        const auto p_qlimit = dir / "aoc-terrain-edge-quads-limit.bin";
        {
            std::ofstream out(p_qlimit, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4096, 4096, 2, 0);
        }
        const auto t_qlimit = TerrainHeights::load(p_qlimit);
        std::filesystem::remove(p_qlimit);
        assert(t_qlimit.empty() && t_qlimit.problem().empty());

        // Step == 0 is refused.
        const auto p_s0 = dir / "aoc-terrain-edge-step-zero.bin";
        {
            std::ofstream out(p_s0, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4, 0, 3, 0);
        }
        const auto t_s0 = TerrainHeights::load(p_s0);
        std::filesystem::remove(p_s0);
        assert(t_s0.empty() && t_s0.problem() == "its grid does not hold together");

        // Quads < step is refused; quads == step is accepted.
        const auto p_qunder = dir / "aoc-terrain-edge-quads-under-step.bin";
        {
            std::ofstream out(p_qunder, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 2, 4, 1, 0);
        }
        const auto t_qunder = TerrainHeights::load(p_qunder);
        std::filesystem::remove(p_qunder);
        assert(t_qunder.empty() && t_qunder.problem() == "its grid does not hold together");

        const auto p_qeq = dir / "aoc-terrain-edge-quads-eq-step.bin";
        {
            std::ofstream out(p_qeq, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4, 4, 2, 0);
        }
        const auto t_qeq = TerrainHeights::load(p_qeq);
        std::filesystem::remove(p_qeq);
        assert(t_qeq.empty() && t_qeq.problem().empty());

        // Quads not divisible by step (quads % step != 0) is refused.
        const auto p_qmod = dir / "aoc-terrain-edge-quads-not-div.bin";
        {
            std::ofstream out(p_qmod, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 6, 4, 2, 0);
        }
        const auto t_qmod = TerrainHeights::load(p_qmod);
        std::filesystem::remove(p_qmod);
        assert(t_qmod.empty() && t_qmod.problem() == "its grid does not hold together");

        // Samples must equal quads / step + 1: both one too few and one too many are refused.
        const auto p_slow = dir / "aoc-terrain-edge-samples-low.bin";
        {
            std::ofstream out(p_slow, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4, 2, 2, 0);
        }
        const auto t_slow = TerrainHeights::load(p_slow);
        std::filesystem::remove(p_slow);
        assert(t_slow.empty() && t_slow.problem() == "its grid does not hold together");

        const auto p_shigh = dir / "aoc-terrain-edge-samples-high.bin";
        {
            std::ofstream out(p_shigh, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4, 2, 4, 0);
        }
        const auto t_shigh = TerrainHeights::load(p_shigh);
        std::filesystem::remove(p_shigh);
        assert(t_shigh.empty() && t_shigh.problem() == "its grid does not hold together");

        // Count exceeding (1u << 20) is refused immediately without checking file size.
        const auto p_cnt = dir / "aoc-terrain-edge-count-overflow.bin";
        {
            std::ofstream out(p_cnt, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4, 2, 3, (1u << 20) + 1);
        }
        const auto t_cnt = TerrainHeights::load(p_cnt);
        std::filesystem::remove(p_cnt);
        assert(t_cnt.empty() && t_cnt.problem() == "its grid does not hold together");

        // Scale[0] <= 0 or scale[1] <= 0 (zero or negative) is refused.
        const auto p_x0 = dir / "aoc-terrain-edge-scalex-zero.bin";
        {
            std::ofstream out(p_x0, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 0.0, 100.0, 128.0, 4, 2, 3, 0);
        }
        const auto t_x0 = TerrainHeights::load(p_x0);
        std::filesystem::remove(p_x0);
        assert(t_x0.empty() && t_x0.problem() == "its grid does not hold together");

        const auto p_xneg = dir / "aoc-terrain-edge-scalex-neg.bin";
        {
            std::ofstream out(p_xneg, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, -10.0, 100.0, 128.0, 4, 2, 3, 0);
        }
        const auto t_xneg = TerrainHeights::load(p_xneg);
        std::filesystem::remove(p_xneg);
        assert(t_xneg.empty() && t_xneg.problem() == "its grid does not hold together");

        const auto p_y0 = dir / "aoc-terrain-edge-scaley-zero.bin";
        {
            std::ofstream out(p_y0, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100.0, 0.0, 128.0, 4, 2, 3, 0);
        }
        const auto t_y0 = TerrainHeights::load(p_y0);
        std::filesystem::remove(p_y0);
        assert(t_y0.empty() && t_y0.problem() == "its grid does not hold together");

        const auto p_yneg = dir / "aoc-terrain-edge-scaley-neg.bin";
        {
            std::ofstream out(p_yneg, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100.0, -50.0, 128.0, 4, 2, 3, 0);
        }
        const auto t_yneg = TerrainHeights::load(p_yneg);
        std::filesystem::remove(p_yneg);
        assert(t_yneg.empty() && t_yneg.problem() == "its grid does not hold together");
    }

    // ---- Group 3: Table cut short and exact heights size boundary ----------
    {
        // Table cut short: count is 2 but only 1 base entry (8 bytes) is written before EOF.
        const auto p_tbl = dir / "aoc-terrain-edge-table-cut.bin";
        {
            std::ofstream out(p_tbl, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4, 2, 3, 2);
            put<int32_t>(out, 0);
            put<int32_t>(out, 0);
        }
        const auto t_tbl = TerrainHeights::load(p_tbl);
        std::filesystem::remove(p_tbl);
        assert(t_tbl.empty() && t_tbl.problem() == "its table is cut short");

        // Heights boundary: exactly one byte short of data + block * count is refused; exact size is accepted.
        const auto p_1short = dir / "aoc-terrain-edge-heights-1byte-short.bin";
        {
            std::ofstream out(p_1short, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 2, 2, 2, 1);
            put<int32_t>(out, 0);
            put<int32_t>(out, 0);
            for (int k = 0; k < 7; ++k) put<uint8_t>(out, 0);  // 7 bytes (1 byte short of 8)
        }
        const auto t_1short = TerrainHeights::load(p_1short);
        std::filesystem::remove(p_1short);
        assert(t_1short.empty() && t_1short.problem() == "its heights are cut short");

        const auto p_exact = dir / "aoc-terrain-edge-heights-exact.bin";
        {
            std::ofstream out(p_exact, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 2, 2, 2, 1);
            put<int32_t>(out, 0);
            put<int32_t>(out, 0);
            for (int k = 0; k < 4; ++k) put<uint16_t>(out, 32768);  // 8 bytes (exact required block)
        }
        const auto t_exact = TerrainHeights::load(p_exact);
        std::filesystem::remove(p_exact);
        assert(!t_exact.empty() && t_exact.size() == 1 && t_exact.problem().empty());
    }

    // ---- Group 4: Negative coordinates, corners, edges and saddle interpolation
    {
        // 4-component terrain with negative origin and anisotropic scale:
        // origin = (-1000, -2000, -500), scale = (50, 100, 256), quads = 4, step = 2, samples = 3.
        // Bases: {-4, -4}, {0, -4}, {-4, 0}, {0, 0}.
        const auto p_terrain = dir / "aoc-terrain-edge-4comp.bin";
        {
            std::ofstream out(p_terrain, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, -1000.0, -2000.0, -500.0, 50.0, 100.0, 256.0, 4, 2, 3, 4);

            // Bases table (4 entries)
            put<int32_t>(out, -4); put<int32_t>(out, -4);
            put<int32_t>(out, 0);  put<int32_t>(out, -4);
            put<int32_t>(out, -4); put<int32_t>(out, 0);
            put<int32_t>(out, 0);  put<int32_t>(out, 0);

            // Component 0: {-4, -4} strictly below 32768: raw(a, b) = 32256 + 64*a + 128*b
            for (int b = 0; b < 3; ++b) {
                for (int a = 0; a < 3; ++a) {
                    put<uint16_t>(out, static_cast<uint16_t>(32256 + 64 * a + 128 * b));
                }
            }

            // Component 1: {0, -4} flat at 32768 (ground -500)
            for (int k = 0; k < 9; ++k) put<uint16_t>(out, 32768);

            // Component 2: {-4, 0} saddle in cell (i=0, j=0): (1,1) is 33024 (+256), others 32768
            for (int b = 0; b < 3; ++b) {
                for (int a = 0; a < 3; ++a) {
                    const uint16_t raw = (a == 1 && b == 1) ? 33024 : 32768;
                    put<uint16_t>(out, raw);
                }
            }

            // Component 3: {0, 0} planar slope in both x and y: raw(a, b) = 32768 + 128*a + 64*b
            for (int b = 0; b < 3; ++b) {
                for (int a = 0; a < 3; ++a) {
                    put<uint16_t>(out, static_cast<uint16_t>(32768 + 128 * a + 64 * b));
                }
            }
        }

        const auto terrain = TerrainHeights::load(p_terrain);
        assert(terrain.size() == 4 && terrain.problem().empty() && !terrain.empty());

        // Non-finite coordinate guards in both axes.
        assert(!terrain.ground(NAN, -2000.0));
        assert(!terrain.ground(-1000.0, NAN));
        assert(!terrain.ground(INFINITY, -2000.0));
        assert(!terrain.ground(-INFINITY, -2000.0));
        assert(!terrain.ground(-1000.0, INFINITY));
        assert(!terrain.ground(-1000.0, -INFINITY));

        // Tile {0, 0}: exact corner (0, 0) at x = -1000, y = -2000 has raw 32768 -> ground -500.0 cm.
        assert(close(*terrain.ground(-1000.0, -2000.0), -500.0));

        // Tile {0, 0}: sample vertex (1, 0) at x = -900, y = -2000 has raw 32896 -> ground -244.0 cm.
        assert(close(*terrain.ground(-900.0, -2000.0), -244.0));

        // Tile {0, 0}: sample vertex (0, 1) at x = -1000, y = -1800 has raw 32832 -> ground -372.0 cm.
        assert(close(*terrain.ground(-1000.0, -1800.0), -372.0));

        // Tile {0, 0}: cell center (0.5, 0.5) at x = -950, y = -1900 averages 4 corners -> ground -308.0 cm.
        assert(close(*terrain.ground(-950.0, -1900.0), -308.0));

        // Tile {0, 0}: second cell center (1.5, 1.5) at x = -850, y = -1700 -> ground 76.0 cm.
        assert(close(*terrain.ground(-850.0, -1700.0), 76.0));

        // Tile {0, 0}: point just inside far edge (qx=3.96, qy=2.0) at x = -802, y = -1800 -> ground 134.88 cm.
        assert(close(*terrain.ground(-802.0, -1800.0), 134.88));

        // Exactly on or past component {0, 0}'s outer boundary: {4, 0} and {0, 4} do not exist -> nullopt.
        assert(!terrain.ground(-800.0, -1800.0));
        assert(!terrain.ground(-900.0, -1600.0));
        assert(!terrain.ground(-800.0, -1600.0));

        // Negative quadrant {-4, -4}: corner at x = -1200, y = -2400 has raw 32256 -> ground -1524.0 cm.
        assert(close(*terrain.ground(-1200.0, -2400.0), -1524.0));

        // Negative quadrant {-4, -4}: point just outside left edge (x = -1200.05) and bottom edge (y = -2400.1).
        assert(!terrain.ground(-1200.05, -2400.0));
        assert(!terrain.ground(-1200.0, -2400.1));

        // Saddle in component {-4, 0}: cell center at x = -1150, y = -1900 has raw 32832 -> ground -372.0 cm.
        assert(close(*terrain.ground(-1150.0, -1900.0), -372.0));

        // Saddle: along edge fu = 0 (x = -1200) and edge fv = 0 (y = -2000) height is flat at ground -500.0 cm.
        assert(close(*terrain.ground(-1200.0, -1900.0), -500.0));
        assert(close(*terrain.ground(-1150.0, -2000.0), -500.0));

        // Saddle: asymmetric interior point (fu=0.25, fv=0.75) at x = -1175, y = -1850 -> ground -404.0 cm.
        assert(close(*terrain.ground(-1175.0, -1850.0), -404.0));

        // Continuity across component boundary between {-4, 0} and {0, 0} at qx = 0 (x = -1000.0).
        assert(close(*terrain.ground(-1000.0001, -2000.0), -500.0));
        assert(close(*terrain.ground(-1000.0, -2000.0), -500.0));

        // ---- Group 5: Rise mathematical properties and refusal cases -------
        const double ax = -1000.0, ay = -2000.0;  // ground = -500.0 cm
        const double bx = -900.0,  by = -2000.0;  // ground = -244.0 cm
        const double cx = -850.0,  cy = -1700.0;  // ground = 76.0 cm
        const double dx = -1200.0, dy = -2400.0;  // ground = -1524.0 cm

        // Idempotence: rise from a point to itself is exactly zero.
        assert(close(*terrain.rise(ax, ay, ax, ay), 0.0));

        // Antisymmetry: rise(A, B) == -rise(B, A), and their sum is zero.
        assert(close(*terrain.rise(ax, ay, bx, by), 256.0));
        assert(close(*terrain.rise(bx, by, ax, ay), -256.0));
        assert(close(*terrain.rise(ax, ay, bx, by) + *terrain.rise(bx, by, ax, ay), 0.0));

        // Sum of the parts (path independence): rise(A, B) + rise(B, C) == rise(A, C).
        assert(close(*terrain.rise(ax, ay, bx, by) + *terrain.rise(bx, by, cx, cy), *terrain.rise(ax, ay, cx, cy)));
        assert(close(*terrain.rise(ax, ay, cx, cy), 576.0));

        // Rise across components between negative and positive quadrants.
        assert(close(*terrain.rise(dx, dy, ax, ay), 1024.0));
        assert(close(*terrain.rise(ax, ay, dx, dy), -1024.0));

        // Rise refusals: from off landscape, to off landscape, both off, or non-finite.
        assert(!terrain.rise(-1300.0, -2500.0, ax, ay));
        assert(!terrain.rise(ax, ay, -1300.0, -2500.0));
        assert(!terrain.rise(-1300.0, -2500.0, 5000.0, 5000.0));
        assert(!terrain.rise(NAN, ay, ax, ay));
        assert(!terrain.rise(ax, ay, NAN, ay));

        std::filesystem::remove(p_terrain);
    }

    // ---- Group 6: Lazy loading cache retention when file is truncated ------
    {
        // 2 components: {0, 0} and {4, 0}, 18 bytes of samples each.
        const auto p_cache = dir / "aoc-terrain-edge-cache.bin";
        {
            std::ofstream out(p_cache, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4, 2, 3, 2);
            put<int32_t>(out, 0); put<int32_t>(out, 0);
            put<int32_t>(out, 4); put<int32_t>(out, 0);
            // Component 0: flat at 32768 (z = 0)
            for (int k = 0; k < 9; ++k) put<uint16_t>(out, 32768);
            // Component 1: flat at 32896 (z = 128)
            for (int k = 0; k < 9; ++k) put<uint16_t>(out, 32896);
        }

        const auto terrain = TerrainHeights::load(p_cache);
        assert(terrain.size() == 2 && terrain.problem().empty());

        // First query on Component 0 loads it into loaded_ cache.
        assert(close(*terrain.ground(100.0, 100.0), 0.0));

        // Truncate the file so Component 1's sample block is gone from disk.
        {
            std::ofstream trunc(p_cache, std::ios::binary | std::ios::trunc);
            write_header(trunc, TerrainHeights::kMagic, 1, 0, 0, 0, 100, 100, 128, 4, 2, 3, 2);
            put<int32_t>(trunc, 0); put<int32_t>(trunc, 0);
            put<int32_t>(trunc, 4); put<int32_t>(trunc, 0);
        }

        // Component 0 was cached: still answers ground 0.0 even though file is truncated.
        assert(close(*terrain.ground(100.0, 100.0), 0.0));

        // Component 1 was not cached: heights_at read fails on truncated file -> nullopt.
        assert(!terrain.ground(500.0, 100.0));

        std::filesystem::remove(p_cache);
    }

    // ---- Group 7: Negative Scale Z (Inverted vertical axis) -----------------
    {
        // origin = (0, 0, 1000), scale = (100, 100, -128)
        const auto p_inv = dir / "aoc-terrain-edge-inv-z.bin";
        {
            std::ofstream out(p_inv, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 1000.0, 100.0, 100.0, -128.0, 2, 2, 2, 1);
            put<int32_t>(out, 0); put<int32_t>(out, 0);
            put<uint16_t>(out, 32768);        // (0, 0): raw 32768 -> z = 1000.0 - 0.0 = 1000.0
            put<uint16_t>(out, 32768 + 128);  // (1, 0): raw 32896 -> z = 1000.0 - 128.0 = 872.0
            put<uint16_t>(out, 32768 + 256);  // (0, 1): raw 33024 -> z = 1000.0 - 256.0 = 744.0
            put<uint16_t>(out, 32768 + 384);  // (1, 1): raw 33152 -> z = 1000.0 - 384.0 = 616.0
        }

        const auto terrain = TerrainHeights::load(p_inv);
        assert(!terrain.empty() && terrain.size() == 1 && terrain.problem().empty());

        // Under negative scale_z, rising raw height yields descending world z. The file stays until the heights are read: a
        // component's heights come from it the first time a point on it is asked for.
        assert(close(*terrain.ground(0.0, 0.0), 1000.0));
        assert(close(*terrain.ground(199.0, 0.0), 1000.0 - (199.0 / 200.0) * 128.0));
        assert(close(*terrain.rise(0.0, 0.0, 199.0, 0.0), -(199.0 / 200.0) * 128.0));
        std::filesystem::remove(p_inv);
    }

    // ---- Group 8: Extreme 16-bit unsigned height values (0 and 65535) ------
    {
        // origin = (0, 0, 0), scale = (100, 100, 128)
        const auto p_ext = dir / "aoc-terrain-edge-extremes.bin";
        {
            std::ofstream out(p_ext, std::ios::binary);
            write_header(out, TerrainHeights::kMagic, 1, 0, 0, 0.0, 100.0, 100.0, 128.0, 2, 2, 2, 1);
            put<int32_t>(out, 0); put<int32_t>(out, 0);
            put<uint16_t>(out, 0);      // min uint16_t: (0 - 32768) / 128 * 128 = -32768.0
            put<uint16_t>(out, 65535);  // max uint16_t: (65535 - 32768) / 128 * 128 = 32767.0
            put<uint16_t>(out, 32768);
            put<uint16_t>(out, 32768);
        }

        const auto terrain = TerrainHeights::load(p_ext);
        assert(!terrain.empty() && terrain.size() == 1 && terrain.problem().empty());
        assert(close(*terrain.ground(0.0, 0.0), -32768.0));
        assert(close(*terrain.ground(199.0, 0.0), -32768.0 + (199.0 / 200.0) * (32767.0 - (-32768.0))));
        std::filesystem::remove(p_ext);
    }

    std::cout << "test_terrain_heights_edges: all checks passed\n";
    return 0;
}
