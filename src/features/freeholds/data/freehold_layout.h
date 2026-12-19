#pragma once
// Where the parts of a freehold stand, and whether its house does. The Blueprints BP_MvP_Freehold_01, _02 and _03 of the game
// archive (not in the repo; the paths below are under its extracted/json/AOC/Content/DesignAssets/System/PlayerHousing/) are each
// one rigid layout of about 100 x 60 m: the house, the well and the six fence posts are children of the actor at fixed offsets
// from its origin, with no scale of their own and no turn of their own but one: the large Blueprint's house is turned 90 degrees
// (BP_MvP_Freehold_03.json:476-480; the small and the medium house have no RelativeRotation, BP_MvP_Freehold_01.json:460-465,
// _02.json:460-465). The storage chest is a child too, at an offset of its own and with a turn of its own: yaw -90 in all three.
// The bed is a child of the house, not of the Blueprint, so its place is the house's composed with its own in the house
// (bed_offset), and in the large Blueprint the house's turn carries the bed with it. So where a freehold stands is its origin and
// its yaw, and a part is the origin plus the part's offset turned by the yaw, with the part's own yaw, where it has one, added to
// the origin's. Values and geometry only: no network, no database, no state.
//
// Of a freehold's parts the server opens the well, the storage chest and the bed themselves (each Blueprint draws its own house and
// its six fence posts, and the server opens the Blueprint only where house_stands holds), so theirs are the only offsets kept
// here. The house centre and the six posts of each Blueprint are what the generator placed the freeholds with
// (design generator has them with the lines of the archive, and design/freehold-estates.json, "layout",
// carries them); no server code reads them. The house's own place enters here only inside bed_offset, as the first half of the
// bed's composition.
//
// Besides the offsets the layout keeps two volumes, each one box in the Blueprint's frame: house_bounds, the solid structure of a
// Blueprint's house, and well_bounds, the well's mesh. They have one reader, the planting rules (freehold_plant_rules.h), which keep a
// plant out of them, and to_blueprint_frame brings a world point into the frame they are in (docs/freeholds.md, "Planting", "The
// house's volume").
//
// Which Blueprint an estate's freehold is, and where its origin and its yaw lie (design/freehold-estates.json,
// features/freeholds/data/freehold_estate_catalog.h), are this server's choices, not the client's: the client places no
// freehold, and no record, level or widget maps an estate's size to one of the three (docs/freeholds.md, "Placement").
//
// Whether the Blueprint is opened at all is for house_stands to say: the ground may spread at most kHouseSpreadLimitCm under the
// layout and, on a small or large estate, the house's ground decals must lie at least kHouseDecalDepthCm under the ground. An
// estate where it does not hold has its well alone. The live round of 2026-10-12 saw flat grey patches on the ground at estates
// nobody owns, where the fence stood, and a fence half under the ground at SquallsEnd_L_12 (docs/freeholds.md, "What stands" and
// "Ground decals").
#include <array>
#include <optional>
#include <string>

namespace aoc::freeholds {

/// Where a Blueprint, or a part of one, stands: centimetres, and the yaw in degrees. Unreal's turn: yaw 90 takes the
/// Blueprint's local +x to world +y. Where a part stands in the Blueprint's own frame (chest_offset) is one too: its
/// RelativeLocation and the yaw of its RelativeRotation.
struct FreeholdTransform {
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
};

/// The Blueprint an estate's freehold is: BP_MvP_Freehold_01, _02 or _03.
enum class FreeholdVariant { Freehold01, Freehold02, Freehold03 };

/// An axis-aligned box in a Blueprint's own frame, centimetres, `min <= p <= max` on every axis; z is relative to the Blueprint's
/// origin, as part_at's dz is.
struct FreeholdBox {
    std::array<double, 3> min{};
    std::array<double, 3> max{};

    /// How far (x, y) lies from the box seen from above: 0 inside it or on its edge, else the distance across the ground to the
    /// nearest point of its outline. z is not asked.
    double distance_xy(double x, double y) const;
};

class FreeholdLayout {
public:
    /// The well child ("ChildActor - Well_GEN_VARIABLE"), its RelativeLocation: BP_MvP_Freehold_01.json:517-521 (_02.json:517-521,
    /// _03.json:533-537). The well stands kWellZ above the ground under it.
    static constexpr double kWellX = 1000, kWellY = 500, kWellZ = 100;

    /// The most the ground may spread under the layout for a house to stand: 800 cm (EstatePlacement::spread). The user's decision
    /// of 2026-10-12, "Up to 8 m" (docs/freeholds.md, "What stands").
    static constexpr double kHouseSpreadLimitCm = 800;

    /// The least a small or large estate's house decals may lie under the ground for the house to stand: 25 cm
    /// (EstatePlacement::house_decal_depth). The user's decision of 2026-10-12: the house stays off the estates where its own
    /// decals come within 25 cm of the ground (docs/freeholds.md, "What stands" and "Ground decals").
    static constexpr double kHouseDecalDepthCm = 25;

    /// The part at (dx, dy, dz) in the Blueprint's frame, the Blueprint at `origin`: the offset turned by the origin's yaw and
    /// added to its position. The part keeps the Blueprint's yaw.
    static FreeholdTransform part_at(const FreeholdTransform& origin, double dx, double dy, double dz);

    /// The inverse of the four-number part_at: where the world point (x, y, z) lies in the Blueprint's own frame, the Blueprint at
    /// `origin`: the point less the origin's position, turned back by the origin's yaw. The result's yaw is 0, the Blueprint's own
    /// frame's. For an origin at yaw 270 the point (wx, wy) comes out at (oy - wy, wx - ox).
    static FreeholdTransform to_blueprint_frame(const FreeholdTransform& origin, double x, double y, double z);

    /// The storage chest child of `variant`'s Blueprint ("ChildActor - StorageChest_GEN_VARIABLE", the class
    /// Freehold_Interactable_Storage_Chest_01_C), in the Blueprint's frame: its RelativeLocation and the yaw of its
    /// RelativeRotation, which is -90 in all three. It hangs off SharedRoot, a SceneComponent with no transform of its own
    /// (BP_MvP_Freehold_01.json:857-868, :832 and :873 of _02 and _03), so the offset is from the Blueprint's origin. The lines of
    /// the RelativeLocation and the RelativeRotation: BP_MvP_Freehold_01.json:486-495, _02.json:486-495, _03.json:502-511.
    /// Throws std::invalid_argument for a variant that is none.
    static FreeholdTransform chest_offset(FreeholdVariant variant);

    /// The bed child ("Freeholds_Interactable_Bed_01", the class Freeholds_Interactable_Bed_01_C) of `variant`'s Blueprint, in the
    /// Blueprint's frame, as chest_offset gives the chest's: a RelativeLocation and a yaw. The bed is a child of the house
    /// (BP_MvP_House_01, _02 and _03_1 for S, M and L), the house a child of the Blueprint ("ChildActor - House"), and both hang off a
    /// SharedRoot with no transform of its own (the bed's SCS node is listed in the house's SharedRoot at BP_MvP_House_01.json:5744,
    /// _02.json:6134 and _03_1.json:12697, the house's in the Blueprint's at BP_MvP_Freehold_01.json:923, _02.json:902 and _03.json:939;
    /// SharedRoot's template has a Mobility and nothing else, BP_MvP_House_01.json:4646-4657), so the bed's place is the house's with
    /// the bed's in the house composed onto it, part_at(house, bed in the house): the bed's offset turned by the house's yaw and added
    /// to the house's position, the yaw the two yaws' sum. The lines of the two RelativeLocations and the RelativeRotations that carry
    /// a yaw: the house in BP_MvP_Freehold_01.json:460-464 (463.43903 high, no turn), _02.json:460-464 (300, no turn) and
    /// _03.json:471-480 (630, yaw 90); the bed in BP_MvP_House_01.json:3850-3859 (220, 670, -260, yaw 90), _02.json:4048-4057 (350,
    /// 670, -190, yaw 90) and _03_1.json:7550-7559 (723.8649, 612.31506, -133.43016, yaw 90). So S stands at (4220, 1170, 203.43903)
    /// and M at (4350, 1170, 110), both turned 90, while L's house is itself turned 90 and takes the bed's (723.8649, 612.31506) to
    /// (-612.31506, 723.8649) before its own (4000, 500) is added: (3387.68494, 1223.8649, 496.56984), turned 180. Without the house's
    /// turn L's bed would stand at (4723.8649, 1112.31506), turned 90, 13 m from where the client draws the house's own. Throws
    /// std::invalid_argument for a variant that is none.
    static FreeholdTransform bed_offset(FreeholdVariant variant);

    /// The part at `relative` in the Blueprint's frame (chest_offset), the Blueprint at `origin`: where part_at(origin, dx, dy,
    /// dz) puts its location, with the yaw the origin's plus the part's own, reduced modulo 360 (a Blueprint at yaw 270 turns its
    /// chest to 180; one at yaw 0, to 270). The four-number part_at keeps the Blueprint's yaw as it is, which is the well's: its
    /// child has a RelativeLocation and no RelativeRotation.
    static FreeholdTransform part_at(const FreeholdTransform& origin, const FreeholdTransform& relative);

    /// The Blueprint of an estate by its name "<Node>_<S|M|L>_<number>" ("_Revised" after the number on two; the node may hold
    /// an underscore itself): S is BP_MvP_Freehold_01, M _02 and L _03. This server's choice: nothing in the client maps a size to
    /// a Blueprint. Absent for a name of another shape.
    static std::optional<FreeholdVariant> variant_of(const std::string& estate_name);

    /// Whether the house of `variant` stands on an estate whose placement has this `spread_cm` and `decal_depth_cm`
    /// (EstatePlacement::spread, ::house_decal_depth). True when the spread is at most kHouseSpreadLimitCm and either the house is
    /// the medium one, Freehold02 -- which has none of the decals the depth measures, and whose RVTSkirt showed nothing in a
    /// client (docs/freeholds.md, "Ground decals"), so the spread alone decides it -- or the depth is at least
    /// kHouseDecalDepthCm. A small or large estate with no depth has no house. Where it is false the estate shows its well alone.
    static bool house_stands(FreeholdVariant variant, double spread_cm, std::optional<double> decal_depth_cm);

    /// The solid structure of `variant`'s house as one box in the Blueprint's frame: the union of the bounds of every house component
    /// that has collision -- walls, floors, beams and the roof -- rounded to the centimetre. The fence, the foliage, the props and the
    /// planes of ground decal tagged BlockAll are not structure and are left out (the large house's z would reach -515 with them).
    /// The RE pass of 2026-10-15 (docs/freeholds.md, "The house's volume"). A footprint that overlaps the box in x and y is inside the
    /// house, on it or under it, so the planting rules test x and y only. Throws std::invalid_argument for a variant that is none.
    static FreeholdBox house_bounds(FreeholdVariant variant);

    /// The well as one box in the Blueprint's frame: the ExtendedBounds of its mesh, the same definition as the house's boxes. The well
    /// child stands at (kWellX, kWellY, kWellZ) in all three Blueprints, so the box is the same in all three
    /// (docs/freeholds.md, "The house's volume").
    static FreeholdBox well_bounds();

    /// The fence-post rectangle of `variant`'s Blueprint in the Blueprint's own frame, centimetres: the min and max X/Y/Z
    /// of its six `HuKaelar_Props_N3_Post_Tall` posts (`design/freehold-estates.json` `layout.posts`, from
    /// `BP_MvP_Freehold_01..03.json`). Throws std::invalid_argument for a variant that is none.
    static FreeholdBox fence_bounds(FreeholdVariant variant);
};

}  // namespace aoc::freeholds
