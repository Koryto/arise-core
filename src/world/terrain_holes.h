#pragma once
// Where the main landscape is cut away: its visibility layer
// (tools/pak --terrain-holes, a bit per landscape vertex), painted over every
// node site under its platform and over cave mouths and sunken ruins
// (docs/navmesh.md, "Landscape holes"). The heights file has a height there
// like anywhere else; WorldGround and nav_build use this mask so cave mouths
// and carved town bowls stay open.
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

class TerrainHoles {
public:
    static constexpr char kMagic[9] = "AOCHOLE1";
    static constexpr uint32_t kVersion = 1;

    static TerrainHoles load(const std::filesystem::path& path);

    bool empty() const { return bits_.empty(); }
    const std::string& problem() const { return problem_; }
    size_t components() const { return bits_.size(); }
    /// Whether the landscape vertex nearest (x, y) is a hole.
    bool hole(double x, double y) const;

private:
    double origin_[2] = {}, scale_[2] = {};
    uint32_t quads_ = 0, side_ = 0;
    std::map<std::pair<int32_t, int32_t>, std::vector<uint8_t>> bits_;   // by section base (quads)
    std::string problem_;
};

}  // namespace aoc::world
