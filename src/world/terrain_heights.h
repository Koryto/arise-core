#pragma once
// The ground under a point: the main landscape's own heights, as
// `tools/pak --terrain` cuts them out of the game's World Partition cells
// (docs/open-defects.md, "Creatures do not chase").
//
// Nothing here is invented. Each component's heightmap is UE's own 16-bit
// height, red * 256 + green, at every other vertex of its 510 quads -- a
// sample each 2 m -- and world z is origin z + (h - 32768) / 128 * scale z,
// the landscape's own transform. Read that way, the ground under the player
// the live test stood by Lionhold comes to 8002.9 cm, 74.7 cm under the
// player's reported 8077.6: the middle of a character's capsule.
//
// So a creature is not stood *on* this ground -- its origin is the middle of
// its capsule, and capsules differ -- but moved *along* it: from one point to
// another it rises by what the ground rises (`rise`), and keeps the height it
// stood at above it.
//
// The file is the game's data cut down, some 280 MB, and lives beside the
// runtime rather than in this repository. A component's heights are read the
// first time a point on it is asked for, so a server only holds the ground
// its creatures have walked on. A missing or foreign file is an empty
// terrain, which answers nothing -- the flat ground the server had before.
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

class TerrainHeights {
public:
    static constexpr char kMagic[9] = "AOCTERR1";
    static constexpr uint32_t kVersion = 1;

    /// How far under a character's reported z (the middle of its capsule) the
    /// ground is: the 74.7 cm the live test by Lionhold measured (the header
    /// comment). What a GM command that stands something on the ground falls
    /// back on where the heights file has no ground for the place.
    static constexpr double kCapsuleMiddleAboveGroundCm = 74.7;

    /// The header and the component table; `problem()` says why a file that
    /// exists was not read. Heights come later, a component at a time.
    static TerrainHeights load(const std::filesystem::path& file);

    bool empty() const { return components_.empty(); }
    size_t size() const { return components_.size(); }
    const std::string& problem() const { return problem_; }

    /// The ground at (x, y), in world cm: bilinear between the four samples
    /// around it. Nothing off the landscape, or where its heights could not
    /// be read.
    std::optional<double> ground(double x, double y) const;

    /// What the ground rises by from one point to another: what a creature
    /// moved between them rises by, so it keeps the height it stood at above
    /// the ground. Nothing unless both are on the landscape.
    std::optional<double> rise(double from_x, double from_y, double to_x, double to_y) const;

private:
    // One component's samples, read on first use. The map's nodes do not
    // move, so a pointer to one stays good. Not safe from two threads at
    // once: the server asks only under `client_mu_`.
    const std::vector<uint16_t>* heights_at(uint64_t offset) const;

    std::filesystem::path file_;
    double origin_[3] = {}, scale_[3] = {};
    uint32_t quads_ = 0, step_ = 0, samples_ = 0;
    std::map<std::pair<int32_t, int32_t>, uint64_t> components_;   // section base -> where its heights start
    std::string problem_;
    mutable std::map<uint64_t, std::vector<uint16_t>> loaded_;   // by where its heights start
};

}  // namespace aoc::world
