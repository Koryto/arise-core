#pragma once
// The freehold estates of Verra_World_Master, from design/freehold-estates.json (design generator,
// from the client's CacheDB.dbc, its area map Verra_World_Master_FreeholdEstates and the captured GameState): the 244
// FFreeholdEstateRecord ids with their names, the ReplicationID each travels under in the GameState's EstateIDToOwnerGuid map
// (features/freeholds/wire/estate_owner_codec.h) and the box each fills in the world. What the world is, not who owns it:
// no network, no database, no state.
//
// A box is the outer bounds of the cells the area map paints an estate in (512 cm cubes), in centimetres, half open on every
// axis: a point p is inside when min <= p < max. It is not the estate's shape. The painted cells fill the whole box for 91 of
// the 235 painted estates of CL439850 and 87 % of it at the median (the generator prints the figures), so a point in a box
// can lie outside its estate. Nine estates are painted nowhere and have no box: a value that cannot be read is absent, not a
// box at the origin (docs/code-conventions.md, "Data").
//
// A placement is where this server stands an estate's freehold (features/freeholds/data/freehold_layout.h): the Blueprint's
// origin, its yaw and the height of its well, with two measurements of the ground there: the spread under the layout and how
// far under the ground the house's decals lie. It is the server's choice, made once by the generator from the estate's painted
// columns, the Blueprints' offsets and the landscape's ground (docs/freeholds.md, "Placement"); the client places nothing.
// 234 of the 235 boxed estates have one; an estate without one has nothing standing on it and can be owned all the same.
#include "world/name_match.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {
struct MonsterPopulation;
}

namespace aoc::freeholds {

/// An estate's box, centimetres, `min <= p < max` on every axis.
struct EstateBox {
    std::array<int64_t, 3> min{};
    std::array<int64_t, 3> max{};

    bool contains(double x, double y, double z) const {
        return x >= static_cast<double>(min[0]) && x < static_cast<double>(max[0]) &&
               y >= static_cast<double>(min[1]) && y < static_cast<double>(max[1]) &&
               z >= static_cast<double>(min[2]) && z < static_cast<double>(max[2]);
    }
};

/// Where an estate's freehold stands: the Blueprint's actor origin in the world, centimetres, and its turn.
struct EstatePlacement {
    double x = 0, y = 0;   // the origin's place; inside the estate's box
    double z = 0;          // the origin's height: the ground under the house centre (4000, 500 in the Blueprint's frame; the generator's HOUSE_CENTRE)
    double yaw = 0;        // degrees in [0, 360); Unreal's: yaw 90 takes the Blueprint's +x to world +y
    double well_z = 0;     // the well's height: the ground under it plus FreeholdLayout::kWellZ
    double spread = 0;     // cm, never below 0: the highest ground minus the lowest under the layout at this origin and yaw, over the 203 points the
                           // spots are ranked by (docs/freeholds.md, "Two measurements the file keeps")
    std::optional<double> house_decal_depth;  // cm: the ground minus the top of a house decal, the least over every decal and footprint point
                                              // (positive: all lie under the ground; negative: one stands above it); empty, a JSON null, on a
                                              // medium estate, whose house has none of those decals (docs/freeholds.md,
                                              // "Two measurements the file keeps")
};

struct FreeholdEstate {
    int64_t id = 0;               // the FFreeholdEstateRecord's guid: the Key of the owner map on the wire
    std::string name;             // e.g. "Miraleth_S_101": <Node>_<S|M|L>_<number>, "_Revised" after the number on two
    uint32_t replication_id = 0;  // 1..244: the ReplicationID retail's GameState sent the estate under
    std::optional<EstateBox> box; // absent when the area map paints the estate nowhere
    std::optional<EstatePlacement> placement;  // absent when no spot of the estate holds the layout: nothing stands there
};

class FreeholdEstateCatalog {
public:
    /// The record's name in the design directory.
    static constexpr const char* kFile = "freehold-estates.json";

    /// Throws std::runtime_error when the file cannot be read or is malformed: a record id or a ReplicationID twice; a
    /// record id that is not a positive hex number of 63 bits; a ReplicationID that is 0, negative, fractional or too
    /// big for 32 bits; a box that is empty, not three numbers a corner, or has a corner that is not a whole number of
    /// centimetres (0.5, "5", null). Such a value is refused, never cut or wrapped into another one.
    ///
    /// A record's "placement" is optional: absent or null, the estate has none. Present, it is an object of seven keys, every
    /// one of them there: the numbers x, y, z, yaw and well_z (any JSON number, finite; a string, a boolean, null or a missing
    /// key is refused), the yaw in [0, 360); "spread", a finite number of at least 0; and "house_decal_depth", a finite number
    /// or null (a string, a boolean, a list, an object or a missing key is refused), the two measurements of docs/freeholds.md,
    /// "Two measurements the file keeps". The estate has a box, with the origin (x, y) inside that box. The box's z is not asked:
    /// it spans the cells the area map paints, not the ground, and the ground under the house centre lies outside it for four
    /// estates.
    static FreeholdEstateCatalog load(const std::filesystem::path& path);
    static FreeholdEstateCatalog from_json(const std::string& text);

    size_t size() const { return estates_.size(); }
    bool empty() const { return estates_.empty(); }

    /// Every estate in ReplicationID order, the order the GameState sends the owner map in.
    const std::vector<FreeholdEstate>& estates() const { return estates_; }

    /// The estate with record id `id`, or nullptr.
    const FreeholdEstate* find(int64_t id) const;

    /// The estate a game master means by `typed`: a name exactly in any case and with underscores read as spaces, or else
    /// a fragment only one estate's name holds. A fragment several hold gives them all as candidates, for the caller to
    /// offer rather than guess between (world/name_match.h, the rule `!goto` names a shrine by).
    aoc::world::NameMatch<FreeholdEstate> matching(const std::string& typed) const;

    /// Every estate whose box holds (x, y, z), in ReplicationID order: none outside the estates, more than one only where
    /// boxes overlap. The caller decides between them.
    std::vector<const FreeholdEstate*> containing(double x, double y, double z) const;

    /// Loads the 2D/3D extents of the Harbinger corrupted zones (`HarbingerEvent_*_Harb` in `design/world-events.json`,
    /// referenced by `design/harbinger-rules.json` `regions[].location`). Returns empty when either file is absent.
    static std::vector<EstateBox> load_harbinger_zone_boxes(const std::filesystem::path& design_dir);

    /// Clears `placement` on every estate whose placement origin or painted box overlaps any of `zones` in X/Y so no
    /// freehold well or building spawns inside those zones and none can be purchased (#1888). All estates stay in
    /// the catalog in ReplicationID order so GameState field 25 (`EstateIDToOwnerGuid`) remains intact. Returns the number
    /// of placements cleared.
    size_t clear_placements_in_boxes(const std::vector<EstateBox>& zones);

    /// Convenience wrapper: loads `load_harbinger_zone_boxes(design_dir)` and calls `clear_placements_in_boxes`.
    size_t clear_placements_in_harbinger_zones(const std::filesystem::path& design_dir);

private:
    std::vector<FreeholdEstate> estates_;
};

struct FreeholdMobExclusion {
    size_t kept = 0;
    size_t removed = 0;
};

/// Maximum vertical distance (cm) between a population placement's Z and a buildable freehold estate's origin Z for
/// freehold clearance to apply. Covers the freehold house/fence vertical envelope ([-410..+1789] cm, ground spread
/// <= 800 cm) while keeping underground caves and ravines below a freehold (e.g. Grems 18.5-26.0 m under
/// Miraleth_L_25) untouched.
inline constexpr double kFreeholdMobExclusionVerticalCm = 1200.0;

/// Removes ordinary non-boss, non-rare population spawns whose (x_cm, y_cm) lies within `margin_cm` of any buildable
/// freehold estate's fence footprint (`estate.placement` present and `FreeholdLayout::house_stands` holds; #1908)
/// and whose `z_cm` lies within `kFreeholdMobExclusionVerticalCm` of the estate's origin Z.
/// Updates `population.alternatives` and `population.region_counts` the same way `thin_population` does. A negative or
/// non-finite `margin_cm` is a no-op (keeps every placement).
FreeholdMobExclusion exclude_population_near_freeholds(aoc::world::MonsterPopulation& population,
                                                       const FreeholdEstateCatalog& estates, double margin_cm);

}  // namespace aoc::freeholds
