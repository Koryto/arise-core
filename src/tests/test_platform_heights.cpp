// The node towns' own heights file (world/platform_heights.h, design generator): its reader and its
// refusals, the landscape's triangles, the prop's translation, and NodePlatforms::landscape turning a world point into
// it. The file itself, against the shipped data, is test_water_in_towns.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "platform_heights_file.h"
#include "world/creature_ground.h"
#include "world/platform_heights.h"

#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

using aoc::tests::PlatformHeightsLevel;
using aoc::tests::PlatformHeightsNode;
using aoc::world::PlatformHeights;

namespace {

bool close(double a, double b, double within = 1e-6) { return std::abs(a - b) <= within; }

// A level of 3 x 3 vertices 100 cm apart at origin (-100, -100, 5), one height unit a cm (scale z 128): a quad whose
// heights are 0 at (0, 0), 10 at (1, 0), 20 at (0, 1), 40 at (1, 1), and flat at 7 elsewhere.
PlatformHeightsLevel a_level() {
    PlatformHeightsLevel level;
    level.name = "Landscape_Test";
    level.origin = {-100.0, -100.0, 5.0};
    level.scale = {100.0, 100.0, 128.0};
    level.columns = 3;
    level.rows = 3;
    const auto h = [](int z) { return static_cast<uint16_t>(32768 + z); };
    level.heights = {h(0), h(10), h(7), h(20), h(40), h(7), h(7), h(7), h(7)};
    return level;
}

}  // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path();
    const auto file = dir / "aoc-platform-heights-test.bin";

    // ---- The reader --------------------------------------------------------------------------------------------------
    {
        // No file: empty, and nothing to say about it. Not one: says why.
        const auto none = PlatformHeights::load(dir / "aoc-platform-heights-no-such-file.bin");
        assert(none.empty() && none.problem().empty() && !none.over_node(1, 0, 0));
        {
            std::ofstream out(file, std::ios::binary);
            out << "AOCTERR1 this is the other file";
        }
        const auto foreign = PlatformHeights::load(file);
        assert(foreign.empty() && !foreign.problem().empty());

        aoc::tests::write_platform_heights(file, {a_level()}, {{7, {0.0, 0.0, 0.0}, 0}, {8, {100.0, -50.0, 30.0}, 0}});
        const auto heights = PlatformHeights::load(file);
        assert(heights.problem().empty() && heights.levels() == 1 && heights.nodes() == 2);
        // At the vertices: origin z + (h - 32768) / 128 * scale z.
        assert(close(*heights.over_node(7, -100, -100), 5));
        // On the landscape's own triangles, split along (0,0)-(1,1) as UE's, not bilinear (which gives 5 + 17.5 at the
        // quad's middle): tx >= ty is 0-10-40, tx < ty is 0-20-40.
        assert(close(*heights.over_node(7, -50, -50), 5 + 20));
        assert(close(*heights.over_node(7, -25, -75), 5 + 0.75 * 10 + 0.25 * 30));
        assert(close(*heights.over_node(7, -75, -25), 5 + 0.75 * 20 + 0.25 * 20));
        // The layout's prop: the level stands moved by it.
        assert(close(*heights.over_node(8, 0, -150), 30 + 5));
        // A node it does not hold; a point off the level (the last vertex has no quad to its far side); nonsense.
        assert(!heights.over_node(9, 0, 0));
        assert(!heights.over_node(7, -101, 0) && !heights.over_node(7, 0, -101));
        assert(!heights.over_node(7, 100, 0) && !heights.over_node(7, 0, 100));
        assert(heights.over_node(7, 99, 99));
        assert(!heights.over_node(7, NAN, 0) && !heights.over_node(7, 0, INFINITY));

        // 0 is "no component holds that vertex": a quad touching one answers nothing, the others still do.
        auto holed = a_level();
        holed.heights[0] = 0;
        aoc::tests::write_platform_heights(file, {holed}, {{7, {0.0, 0.0, 0.0}, 0}});
        const auto missing = PlatformHeights::load(file);
        assert(!missing.over_node(7, -50, -50) && missing.over_node(7, 50, 50));

        // A file whose tables or heights do not hold together is refused whole, and says why.
        auto cut = a_level();
        cut.heights.resize(5);
        aoc::tests::write_platform_heights(file, {cut}, {{7, {0.0, 0.0, 0.0}, 0}});
        auto bad = PlatformHeights::load(file);
        assert(bad.empty() && bad.problem().find("cut short") != std::string::npos);
        aoc::tests::write_platform_heights(file, {a_level()}, {{7, {0.0, 0.0, 0.0}, 3}});
        bad = PlatformHeights::load(file);
        assert(bad.empty() && bad.problem().find("does not hold") != std::string::npos);
        auto flat = a_level();
        flat.columns = 1;
        aoc::tests::write_platform_heights(file, {flat}, {{7, {0.0, 0.0, 0.0}, 0}});
        bad = PlatformHeights::load(file);
        assert(bad.empty() && bad.problem().find("hold together") != std::string::npos);
    }

    // ---- In NodePlatforms: a world point into the node's frame -------------------------------------------------------
    {
        aoc::tests::write_platform_heights(file, {a_level()}, {{7, {0.0, 0.0, 30.0}, 0}});
        aoc::world::PlatformLayout layout;
        layout.guid = 1;
        layout.name = "Layout_Test";
        layout.x0 = -100;
        layout.y0 = -100;
        layout.component_cm = 200;
        layout.columns = 1;
        layout.rows = 1;
        layout.z = {{0.0, 40.0}};
        aoc::world::PlatformNode node;
        node.x = 1000;
        node.y = 2000;
        node.z = 300;
        node.yaw_deg = 180;   // a world point 50 cm east and north of the node is 50 cm west and south in its frame
        node.layout = 1;
        node.guid = 7;
        aoc::world::NodePlatforms platforms({node}, {layout});
        // No heights given: nothing, and the component as ever.
        assert(!platforms.landscape(1050, 2050));
        assert(platforms.cell(1050, 2050) && close(platforms.cell(1050, 2050)->top, 340));
        platforms.use_heights(PlatformHeights::load(file));
        // The node's z, the prop's z, the level's origin z, the height at (-50, -50) in the node's frame.
        assert(close(*platforms.landscape(1050, 2050), 300 + 30 + 5 + 20));
        // Off the footprint: nothing, though the level has a height there.
        assert(!platforms.landscape(1101, 2050));
        // A node the file does not hold, standing in a footprint.
        node.guid = 9;
        aoc::world::NodePlatforms other({node}, {layout});
        other.use_heights(PlatformHeights::load(file));
        assert(other.cell(1050, 2050) && !other.landscape(1050, 2050));
    }
    std::filesystem::remove(file);

    std::cout << "test_platform_heights: ok\n";
    return 0;
}
