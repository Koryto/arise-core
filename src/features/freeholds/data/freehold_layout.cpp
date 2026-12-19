#include "features/freeholds/data/freehold_layout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace aoc::freeholds {

namespace {

constexpr double kPi = 3.14159265358979323846;

}  // namespace

FreeholdTransform FreeholdLayout::part_at(const FreeholdTransform& origin, double dx, double dy, double dz) {
    const double yaw = origin.yaw_deg * kPi / 180.0;
    const double c = std::cos(yaw);
    const double s = std::sin(yaw);
    return {origin.x_cm + dx * c - dy * s, origin.y_cm + dx * s + dy * c, origin.z_cm + dz, origin.yaw_deg};
}

FreeholdTransform FreeholdLayout::to_blueprint_frame(const FreeholdTransform& origin, double x, double y, double z) {
    // part_at turns an offset by the yaw and adds the origin; this takes the origin off and turns back by the yaw (the transpose of
    // that rotation), so part_at(origin, to_blueprint_frame(origin, p)) is p again.
    const double yaw = origin.yaw_deg * kPi / 180.0;
    const double c = std::cos(yaw);
    const double s = std::sin(yaw);
    const double rx = x - origin.x_cm;
    const double ry = y - origin.y_cm;
    return {rx * c + ry * s, -rx * s + ry * c, z - origin.z_cm, 0.0};
}

double FreeholdBox::distance_xy(double x, double y) const {
    // On each axis how far the point lies outside the box's span, 0 within it; the two are the legs of the distance across the ground.
    const double dx = std::max({min[0] - x, 0.0, x - max[0]});
    const double dy = std::max({min[1] - y, 0.0, y - max[1]});
    return std::hypot(dx, dy);
}

FreeholdTransform FreeholdLayout::chest_offset(FreeholdVariant variant) {
    // "ChildActor - StorageChest_GEN_VARIABLE", RelativeLocation (X, Y, Z) and RelativeRotation (Pitch 0, Yaw -90, Roll 0):
    // BP_MvP_Freehold_01.json:486-495, _02.json:486-495 and _03.json:502-511 of the game archive.
    switch (variant) {
    case FreeholdVariant::Freehold01: return {3644.194, 1076.8118, 205.4025, -90.0};
    case FreeholdVariant::Freehold02: return {3780.6052, 987.35394, 112.77925, -90.0};
    case FreeholdVariant::Freehold03: return {3195.4194, 985.21216, 104.72101, -90.0};
    }
    throw std::invalid_argument("unknown freehold variant");
}

FreeholdTransform FreeholdLayout::bed_offset(FreeholdVariant variant) {
    // The bed in its house, on top of the house in the Blueprint: part_at(house, bed in the house). The house child ("ChildActor -
    // House_GEN_VARIABLE") of the Blueprint: BP_MvP_Freehold_01.json:460-464, _02.json:460-464 and _03.json:471-480, the last with
    // the yaw 90 of its RelativeRotation. The bed child ("Freeholds_Interactable_Bed_01_GEN_VARIABLE") of the house, RelativeLocation
    // and the yaw of its RelativeRotation: BP_MvP_House_01.json:3850-3859, BP_MvP_House_02.json:4048-4057 and
    // BP_MvP_House_03_1.json:7550-7559 (the large Blueprint's house is BP_MvP_House_03_1; BP_MvP_House_03 is named by no freehold).
    switch (variant) {
    case FreeholdVariant::Freehold01: return part_at({4000.0, 500.0, 463.43903, 0.0}, {220.0, 670.0, -260.0, 90.0});
    case FreeholdVariant::Freehold02: return part_at({4000.0, 500.0, 300.0, 0.0}, {350.0, 670.0, -190.0, 90.0});
    case FreeholdVariant::Freehold03: return part_at({4000.0, 500.0, 630.0, 90.0}, {723.8649, 612.31506, -133.43016, 90.0});
    }
    throw std::invalid_argument("unknown freehold variant");
}

FreeholdTransform FreeholdLayout::part_at(const FreeholdTransform& origin, const FreeholdTransform& relative) {
    auto at = part_at(origin, relative.x_cm, relative.y_cm, relative.z_cm);
    // The child's world yaw is the Blueprint's plus its own, kept in [0, 360) as the catalog's yaws are: fmod keeps the sign of its
    // left side, so a sum below zero (a Blueprint at yaw 0 with a chest at -90) is brought up by a turn.
    double yaw = std::fmod(origin.yaw_deg + relative.yaw_deg, 360.0);
    if (yaw < 0) yaw += 360.0;
    at.yaw_deg = yaw;
    return at;
}

std::optional<FreeholdVariant> FreeholdLayout::variant_of(const std::string& estate_name) {
    std::string_view name = estate_name;
    constexpr std::string_view kRevised = "_Revised";
    if (name.size() > kRevised.size() && name.substr(name.size() - kRevised.size()) == kRevised)
        name.remove_suffix(kRevised.size());
    // "<Node>_<S|M|L>_<number>": the number after the last underscore, the size letter between the two before it, a node
    // name (one character at least) before that.
    const size_t number_at = name.rfind('_');
    if (number_at == std::string_view::npos || number_at + 1 == name.size()) return std::nullopt;
    for (size_t i = number_at + 1; i < name.size(); ++i)
        if (name[i] < '0' || name[i] > '9') return std::nullopt;
    if (number_at < 3 || name[number_at - 2] != '_') return std::nullopt;
    switch (name[number_at - 1]) {
    case 'S': return FreeholdVariant::Freehold01;
    case 'M': return FreeholdVariant::Freehold02;
    case 'L': return FreeholdVariant::Freehold03;
    default: return std::nullopt;
    }
}

bool FreeholdLayout::house_stands(FreeholdVariant variant, double spread_cm, std::optional<double> decal_depth_cm) {
    const bool flat_enough = spread_cm <= kHouseSpreadLimitCm;
    // The medium house has none of the decals the depth measures: the spread alone decides it.
    if (variant == FreeholdVariant::Freehold02) return flat_enough;
    return flat_enough && decal_depth_cm.has_value() && *decal_depth_cm >= kHouseDecalDepthCm;
}

FreeholdBox FreeholdLayout::house_bounds(FreeholdVariant variant) {
    // The union of the ExtendedBounds of the components of BP_MvP_House_01, _02 and _03_1 that have collision (walls, floors, beams
    // and the roof; not NoCollision, not the collision hulls), each placed in its Blueprint's frame through the house child
    // (4000, 500, z) of BP_MvP_Freehold_01 (z 463.43903), _02 (300) and _03 (630, turned 90), rounded to the centimetre: the RE pass of
    // 2026-10-15. docs/freeholds.md, "The house's volume", has the three boxes and what they leave out; the archive's lines for the
    // single components are not kept in the repo. The fence, the foliage (the hanging ivy), the props and the SM_RVTDecal_Shape1 planes
    // tagged BlockAll are left out of them.
    switch (variant) {
    case FreeholdVariant::Freehold01: return {{3294.0, -793.0, -211.0}, {4705.0, 2032.0, 1481.0}};
    case FreeholdVariant::Freehold02: return {{2835.0, -750.0, -123.0}, {4630.0, 1803.0, 1537.0}};
    case FreeholdVariant::Freehold03: return {{2774.0, -775.0, -167.0}, {5098.0, 1748.0, 1789.0}};
    }
    throw std::invalid_argument("unknown freehold variant");
}

FreeholdBox FreeholdLayout::well_bounds() {
    // The ExtendedBounds of the well's only mesh, HuKaelar_Props_N2_Well_01 (ENV/Races/HuKaelar/Props/Fountains/Meshes/
    // HuKaelar_Props_N2_Well_01.json:2004-2016 of the archive), in the Blueprint's frame: the mesh stands at (0, 0, -96) in the well
    // child (Freeholds_Interactable_Well.json:387-412), which stands at (kWellX, kWellY, kWellZ) with no turn and no scale in all
    // three Blueprints (BP_MvP_Freehold_01.json:501-523, _02.json:501-521, _03.json:517-537), so the mesh's origin is (1000, 500, 4)
    // there and its local bounds x -279.27..131.18, y -118.26..117.96, z -43.99..331.44 come out as below. The simple collision (eleven
    // convex hulls) is smaller, 849.65..1130.48 in x; the mesh is used as the house's boxes are (docs/freeholds.md, "The house's volume").
    return {{720.73, 381.74, -39.99}, {1131.18, 617.96, 335.44}};
}

FreeholdBox FreeholdLayout::fence_bounds(FreeholdVariant variant) {
    // Min/max over the six fence posts of BP_MvP_Freehold_01..03 (design/freehold-estates.json:11 layout.posts).
    switch (variant) {
    case FreeholdVariant::Freehold01: return {{-4457.1733, -2476.8198, -399.2638}, {5512.8267, 3463.1802, -399.2638}};
    case FreeholdVariant::Freehold02: return {{-4470.0, -2510.0, -370.0}, {5470.0, 3440.0, -370.0}};
    case FreeholdVariant::Freehold03: return {{-4460.0, -2520.0, -410.0}, {5470.0, 3460.0, -410.0}};
    }
    throw std::invalid_argument("unknown freehold variant");
}

}  // namespace aoc::freeholds
