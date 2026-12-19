// The ground under a point (world/terrain_heights.h), on a small terrain
// written here in the file's own shape: two 6-quad components sampled every
// 2 quads, one rising a local unit a sample along x and one flat.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/terrain_heights.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>

using aoc::world::TerrainHeights;

namespace {

template <class T>
void put(std::ofstream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof value);
}

// The header, as `tools/pak --terrain` writes a landscape's: origin (1000,
// 2000, 500) cm and scale (100, 100, 150), then the grid -- quads a
// component, a sample every `step` quads, samples a side -- and how many
// components follow.
void put_header(std::ofstream& out, uint32_t components, uint32_t quads = 6, uint32_t step = 2,
                uint32_t samples = 4) {
    out.write(TerrainHeights::kMagic, 8);
    put<uint32_t>(out, TerrainHeights::kVersion);
    for (const double v : {1000.0, 2000.0, 500.0, 100.0, 100.0, 150.0}) put(out, v);
    for (const uint32_t v : {quads, step, samples, components}) put(out, v);
}

// Two components, based at quad (0, 0), rising one local unit a sample along
// x, and at (6, 0), flat at local 2.
std::filesystem::path write_terrain(const std::filesystem::path& file, bool cut_short = false) {
    std::ofstream out(file, std::ios::binary);
    put_header(out, 2);
    put<int32_t>(out, 0);
    put<int32_t>(out, 0);
    put<int32_t>(out, 6);
    put<int32_t>(out, 0);
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) put<uint16_t>(out, static_cast<uint16_t>(32768 + 128 * i));
    for (int k = 0; k < (cut_short ? 8 : 16); ++k) put<uint16_t>(out, static_cast<uint16_t>(32768 + 256));
    return file;
}

bool close(double value, double expected) { return std::abs(value - expected) < 1e-6; }

}  // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path();
    {
        const auto terrain = TerrainHeights::load(write_terrain(dir / "aoc-terrain-test.bin"));
        assert(terrain.problem().empty() && terrain.size() == 2);
        // Sample i of the first component is at x = 1000 + 200 i and local z
        // i: world z 500 + 150 i.
        assert(close(*terrain.ground(1000, 2000), 500));
        assert(close(*terrain.ground(1200, 2000), 650));
        // Between samples, between their heights: quad 5.9 is sample 2.95.
        assert(close(*terrain.ground(1100, 2050), 575));
        assert(close(*terrain.ground(1590, 2300), 500 + 2.95 * 150));
        assert(close(*terrain.ground(1599, 2599), 500 + 2.995 * 150));   // quad 5.99, the far corner
        // Quad 6 is the second component's, flat at local 2.
        assert(close(*terrain.ground(1600, 2000), 800));
        assert(close(*terrain.ground(1650, 2100), 800));
        // Off the landscape: before its origin, past its last component, and
        // off to the side.
        assert(!terrain.ground(900, 2000) && !terrain.ground(2300, 2000) && !terrain.ground(1100, 1500));
        assert(!terrain.ground(NAN, 2000) && !terrain.ground(1000, INFINITY));
        // A creature moved from (1000, 2000) to (1400, 2000) rises 300 cm,
        // and nothing is said about a move off the landscape.
        assert(close(*terrain.rise(1000, 2000, 1400, 2000), 300));
        assert(close(*terrain.rise(1000, 2000, 1650, 2100), 300));
        assert(!terrain.rise(1000, 2000, 900, 2000));
        {
            std::ofstream out(dir / "aoc-terrain-zero.bin", std::ios::binary);
            put_header(out, 0);
        }
        const auto zero = TerrainHeights::load(dir / "aoc-terrain-zero.bin");
        assert(zero.empty() && zero.problem().empty());
        std::cout << "Heights and rises read as the landscape's transform says\n";
    }
    {
        // A missing file, a foreign one and one cut short are an empty
        // terrain, which answers nothing.
        assert(TerrainHeights::load(dir / "aoc-no-such-terrain.bin").empty());
        std::ofstream(dir / "aoc-terrain-foreign.bin") << "not a terrain file at all";
        const auto foreign = TerrainHeights::load(dir / "aoc-terrain-foreign.bin");
        assert(foreign.empty() && !foreign.problem().empty() && !foreign.ground(1000, 2000));
        const auto cut = TerrainHeights::load(write_terrain(dir / "aoc-terrain-cut.bin", true));
        assert(cut.empty() && cut.problem() == "its heights are cut short");
        // A grid past any landscape's is refused before it is sized: at
        // 0xffffffff quads a sample a quad, samples-per-side wraps to 0.
        {
            std::ofstream out(dir / "aoc-terrain-huge.bin", std::ios::binary);
            put_header(out, 0, 0xffffffffu, 1, 0);
        }
        const auto huge = TerrainHeights::load(dir / "aoc-terrain-huge.bin");
        assert(huge.empty() && huge.problem() == "its grid does not hold together");
        std::cout << "A missing, foreign, cut-short or oversized file answers nothing\n";
    }
    for (const auto* name : {"aoc-terrain-test.bin", "aoc-terrain-foreign.bin", "aoc-terrain-cut.bin", "aoc-terrain-huge.bin", "aoc-terrain-zero.bin"})
        std::filesystem::remove(dir / name);
    std::cout << "terrain_heights: all checks passed\n";
    return 0;
}
