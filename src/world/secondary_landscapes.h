#pragma once
// Secondary (non-main) LandscapeStreamingProxy surfaces in Verra_World_Master
// (tools/pak --secondary-landscapes, AOCSLND1 v1): cave floors such as Ursine
// Caves (#916/#938, 16 components) plus the other two secondary landscapes on
// Verra (82 components total, ~661 KB raw). WorldGround layers these slabs
// alongside the main landscape and structure collision, and aoc_navbuild can
// append their triangles directly to Recast's NavSoup.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace aoc::world {

class SecondaryLandscapes {
public:
    static constexpr char kMagic[9] = "AOCSLND1";
    static constexpr uint32_t kVersion = 1;

    struct Sample {
        double z = 0.0;
        float normal_z = 1.0f;
    };

    struct Component {
        double origin[3] = {};
        double scale[3] = {};
        double yaw_deg = 0.0;
        double cos_yaw = 1.0;
        double sin_yaw = 0.0;
        double min_x = 0.0, max_x = 0.0, min_y = 0.0, max_y = 0.0;
        uint32_t quads = 0;
        uint32_t samples = 0;
        std::vector<uint16_t> heights;
        std::vector<uint8_t> holes;   // empty if no visibility holes painted
    };

    static SecondaryLandscapes load(const std::filesystem::path& file);

    bool empty() const { return components_.empty(); }
    size_t components() const { return components_.size(); }
    const std::string& problem() const { return problem_; }
    const std::vector<Component>& list() const { return components_; }

    /// Every secondary-landscape floor at (x, y) (outside visibility holes).
    /// Fast AABB reject makes this effectively free outside the 3 secondary landscapes.
    std::vector<Sample> samples(double x, double y) const;

private:
    std::vector<Component> components_;
    std::string problem_;
};

}  // namespace aoc::world
