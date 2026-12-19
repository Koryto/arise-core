#pragma once
// The node towns' own landscapes point by point: terrain/node-platform-heights.bin (design generator,
// from the client's Landscape_Platforms levels, tools/pak blueprint_export --platform-heights; docs/terrain-heights.md).
//
// A typed node stands its town on a level of its own, placed at the node o the layout's landscape prop (docs/navmesh.md
// "Node platforms"). The main landscape there is the bowl the level fills, and config/world/node-platforms.json has each
// 63 m component's lowest and highest point only (world/creature_ground.h `NodePlatforms`). This has the level's own
// heights, each 1 m, as the client's: world z is node z + prop z + origin z + (h - 32768) / 128 * scale z.
//
// The file is the levels' heights and a table of which node stands on which, written by the tool above; its layout is
// in the tool's comment. Only a level asked for is read, the first time it is asked (about 2 MB), so a server holds the
// towns a cast has asked about. A missing or foreign file is empty, which answers nothing.
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::world {

class PlatformHeights {
public:
    static constexpr char kMagic[9] = "AOCPLAT1";
    static constexpr uint32_t kVersion = 1;

    /// The header and the two tables; `problem()` says why a file that exists was not read.
    static PlatformHeights load(const std::filesystem::path& file);

    bool empty() const { return nodes_.empty(); }
    size_t levels() const { return levels_.size(); }
    size_t nodes() const { return nodes_.size(); }
    const std::string& problem() const { return problem_; }

    /// The height over the node's own z of node `guid`'s landscape at (x, y) in the node's frame (the world point less
    /// the node's location, turned back by its yaw), on the landscape's own triangles (a quad split along (0,0)-(1,1),
    /// as UE splits it). Nothing for a node the file does not hold, off its level, or where its heights could not be
    /// read. Not safe from two threads at once, as TerrainHeights: the server asks only under `client_mu_`.
    std::optional<double> over_node(int64_t guid, double x, double y) const;

private:
    struct Level {
        std::string name;
        double origin[3] = {}, scale[3] = {};
        uint32_t columns = 0, rows = 0;
        uint64_t offset = 0;   // where its heights start
    };
    struct Node {
        uint32_t level = 0;
        double prop[3] = {};   // the layout's landscape prop's translation
    };
    const std::vector<uint16_t>* heights_of(uint32_t level) const;

    std::filesystem::path file_;
    std::vector<Level> levels_;
    std::unordered_map<int64_t, Node> nodes_;
    std::string problem_;
    mutable std::map<uint32_t, std::vector<uint16_t>> loaded_;   // by level
};

}  // namespace aoc::world
