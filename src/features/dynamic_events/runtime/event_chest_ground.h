#pragma once
// Where a world event's reward chest rests (M3; M3 SPEC 6 R4): an object with no standing height of its own, stood by
// the relay at this height (header-only, for the server and the tests; the runtime itself knows no ground).
//
//  * SnapToGround: the first floor under its point -- the landscape, or a structure's floor over it
//    (WorldGround::settle) -- however high it was placed, as a SnapToGround creature comes down (world/creature_ground.h
//    place_spawn) and as the generator's ground check reads such a point ("floating snaps": INFERRED to be retail's
//    snap). world::object_rest_height_cm lowers an object only within 3 m (kPopulationSnapBandCm), which is not enough
//    here: NCS_Base_Event_Reward stands at its place's origin, 4.5 m over the landscape at Anklebiters
//    (test_world_event_ground).
//  * ExactLocation: its point (Grem's, 4 cm over the landscape).
//  * A point under the landscape deeper than settle lifts (6.7 m) stays where it is. No chest of a scheduled event has
//    one since M4a (below): Arbor Overrun's, 7.8 m under at its place's origin, is stood from the landscape.
//
// M4a: an entry whose placement stands at its place's origin (anchor place_origin) is stood from the landscape under its
// own point, not from its authored height (`event_stand_from_z_cm`), a creature and a chest alike. A place's origin
// carries no ground height: every origin the M2 and M4a events stand a set at is a whole multiple of 256 cm in z (a
// level cell's; PROVEN from design/world-events.json `locations`), from 591 m over the landscape (The Eye of Kul'Kuu's)
// to 49 m under it (Iguana Steaks'). From the authored heights 7 of the M4a events' 27 chests stood on no floor (in the
// air, or under the landscape) and 9 of Carphin Blooms' 10 creatures in a hollow under it; from the landscape under each
// point every creature stands on a floor with its body clear and every chest on a floor (test_world_event_ground,
// m4a_on_the_ground). That a set's own frame sits on the ground at its place is INFERRED.
#include "features/dynamic_events/data/event_types.h"
#include "world/world_ground.h"

#include <cmath>
#include <optional>
#include <string_view>

namespace aoc::dynamic_events {

/// Underground cave pocket dungeons (`#1076`: Chamber of Guardians, Hall of Creation, Thieves Den, Communion Hall):
/// a place's `WorldLocation::origin` sits inside a cave (`*origin_land > origin.z + kUnderLandscapeMaxCm`) where a
/// standable structure floor lies within `SettleReach` of `origin.z` AND that cave floor's ceiling
/// (`f.z + f.headroom_cm`) lies strictly below the terrain slab (`*origin_land - kUnderLandscapeMaxCm`). Outdoor
/// buried origins (Siltbone Pass crater, The Gardenwatch hollow touching the terrain slab) have infinite headroom or a
/// ceiling at the terrain slab and return `std::nullopt`.
struct EventCaveBounds {
    double floor_z_cm = 0;
    double ceiling_z_cm = 0;
};

inline std::optional<EventCaveBounds> event_cave_bounds_cm(const world::WorldGround& ground,
                                                           const Vec3& place_origin_cm) {
    const auto origin_land = ground.landscape_z(place_origin_cm.x, place_origin_cm.y);
    if (!origin_land || *origin_land <= place_origin_cm.z + world::kUnderLandscapeMaxCm) return std::nullopt;
    const world::GroundAgent agent;
    const world::SettleReach reach;
    std::optional<world::GroundFloor> best;
    for (const auto& f : ground.floors(place_origin_cm.x, place_origin_cm.y)) {
        if (f.terrain || f.grounded) continue;
        if (!world::WorldGround::standable(f, agent)) continue;
        if (ground.under_landscape(f, place_origin_cm.x, place_origin_cm.y)) continue;
        const double dz = place_origin_cm.z - f.z;
        if (dz < -reach.rise_cm || dz > reach.down_cm) continue;
        if (!std::isfinite(f.headroom_cm)) continue;
        if (f.z + f.headroom_cm >= *origin_land - world::kUnderLandscapeMaxCm) continue;
        if (!best || std::abs(place_origin_cm.z - f.z) < std::abs(place_origin_cm.z - best->z)) best = f;
    }
    if (!best) return std::nullopt;
    return EventCaveBounds{best->z, best->z + best->headroom_cm};
}

/// The height an event entry is stood from (its middle, for a creature: `standing_cm` over its feet; 0 for a chest): its
/// authored point's, or the cave floor's when `on_landscape` and `cave_floor_cm` is present (`#1076`), or the
/// landscape's under it plus `standing_cm` when `on_landscape` and the heights file has the point.
inline double event_stand_from_z_cm(double authored_z_cm, std::optional<double> landscape_cm, bool on_landscape,
                                    double standing_cm, std::optional<double> cave_floor_cm = std::nullopt) {
    if (on_landscape && cave_floor_cm) return *cave_floor_cm + standing_cm;
    return on_landscape && landscape_cm ? *landscape_cm + standing_cm : authored_z_cm;
}

/// The height an event creature is stood from, over the world's ground (the relay's, and test_world_event_ground's):
/// as above, but a point whose feet are in the open further over the top floor under them than a fall reaches
/// (SettleReach::down_cm, 37 m) is stood from that floor, the one a trace straight down from the point meets.
/// M4b review issue 4: The Hills Have Knives' Group2 points carry a flat z of 18440 cm, 53-56 m over the landscape
/// there and nothing between; from that height `place_spawn` found no floor under them in reach and took the nearest
/// one to the side that was -- the crown of an ash tree 41 m up (the Captain, an Arsonist, a Raider) and a rock 27.6 m
/// up (a Raider), 1-8 m across. INFERRED: retail's SnapToGround traces down from the point, as `place_spawn` does
/// for a floor in reach. A point under the landscape keeps its height (`place_spawn` brings it up): Caravan Down's
/// goblins' points are 1.5-2 m under it, over another floor 40 m further down.
///
/// M4c review issue 3: an entry at its place's origin is stood from the landscape under its point unless a trace
/// straight down from its point meets a structure's floor over the landscape first (`event_deck_cm`): then from that
/// floor. `body_cm`: the creature's height (0: the navmesh agent's, 144 cm).
inline std::optional<double> event_deck_cm(const world::WorldGround& ground, double x_cm, double y_cm,
                                           double authored_z_cm, double landscape_cm, double standing_cm,
                                           double body_cm = 0);

inline double event_stand_from_z_cm(const world::WorldGround& ground, double x_cm, double y_cm, double authored_z_cm,
                                    std::optional<double> landscape_cm, bool on_landscape, double standing_cm,
                                    double body_cm = 0, std::optional<double> cave_floor_cm = std::nullopt) {
    if (on_landscape && cave_floor_cm) return *cave_floor_cm + standing_cm;
    if (on_landscape && landscape_cm) {
        if (const auto deck = event_deck_cm(ground, x_cm, y_cm, authored_z_cm, *landscape_cm, standing_cm, body_cm))
            return *deck + standing_cm;
        return *landscape_cm + standing_cm;
    }
    const double feet = authored_z_cm - standing_cm;
    if (landscape_cm && *landscape_cm > feet + world::WorldGround::kOnFloorCm) return authored_z_cm;
    std::optional<double> under;
    for (const auto& f : ground.floors(x_cm, y_cm)) {  // lowest first
        if (f.bottom_cm < feet && feet < f.z - world::WorldGround::kOnFloorCm) return authored_z_cm;  // in a solid
        if (f.z <= feet + world::WorldGround::kOnFloorCm) under = f.z;
    }
    if (under && feet - *under > world::SettleReach{}.down_cm) return *under + standing_cm;
    return authored_z_cm;
}

/// M4c review issue 3: Innocent Favor's "Secure the Bridge" stands its highwaymen at its place's origin, and six of the
/// twenty points lie over the deck of the bridge across the river (HuKae_Bridge_Middle_F, 11748-11897 cm; the points
/// 11945-12451); from the landscape under them they stood on the riverbed 13-20 m under it. The heights file has no
/// bridge. So, from the authored point -- its feet `standing_cm` under it -- a trace straight down, as SnapToGround's and
/// the branch above: the first floor it meets, or the top of the solid the feet are in when that is within a push up
/// (SettleReach::rise_cm, 7 m). That floor, when it is a structure's over the landscape (more than 5 cm) with open room
/// under its solid (not `grounded`: a deck, not a rock sunk into the ground, whose top `place_spawn` already finds from
/// the landscape -- out of it within 7 m, or beside it), within a fall (SettleReach::down_cm, 37 m) of the feet, not
/// steeper than a creature stands on (52 deg), with the body's room over it, and not a structure's floor inside the
/// ground. Otherwise nothing, and the landscape stands: a point under the landscape, or nothing between them.
/// INFERRED: retail stands them on the deck the event is about. Of the M4a, M4b and M4c events' stands only those six
/// meet such a floor; with `grounded` floors too, 13 of the M4a stands would move onto rocks, cliffs and an arch's top
/// 23 m up that their points' heights -- a level cell's multiple, no ground height -- do not vouch for
/// (test_world_event_ground).
inline std::optional<double> event_deck_cm(const world::WorldGround& ground, double x_cm, double y_cm,
                                           double authored_z_cm, double landscape_cm, double standing_cm,
                                           double body_cm) {
    const double feet = authored_z_cm - standing_cm;
    if (feet <= landscape_cm + world::WorldGround::kOnFloorCm) return std::nullopt;
    std::optional<world::GroundFloor> under;
    for (const auto& f : ground.floors(x_cm, y_cm)) {  // lowest first
        if (f.bottom_cm < feet && feet < f.z - world::WorldGround::kOnFloorCm) {  // in a solid: pushed out of its top
            if (f.z - feet <= world::SettleReach{}.rise_cm) under = f;
            else under.reset();
            break;
        }
        if (f.z <= feet + world::WorldGround::kOnFloorCm) under = f;
    }
    if (!under || under->terrain || under->grounded || under->z <= landscape_cm + world::WorldGround::kOnFloorCm)
        return std::nullopt;
    if (feet - under->z > world::SettleReach{}.down_cm) return std::nullopt;
    const world::GroundAgent agent;
    if (under->normal_z < std::cos(agent.max_slope_deg * 3.14159265358979323846 / 180.0)) return std::nullopt;
    if (under->headroom_cm < (body_cm > 0 ? body_cm : agent.height_cm)) return std::nullopt;
    if (ground.under_landscape(*under, x_cm, y_cm)) return std::nullopt;
    return under->z;
}

inline double event_chest_rest_height_cm(const world::WorldGround& ground, double x_cm, double y_cm, double z_cm,
                                         std::string_view snapping) {
    if (snapping != "SnapToGround") return z_cm;
    const auto floor = ground.settle(x_cm, y_cm, z_cm);
    return floor ? floor->z : z_cm;
}

/// How far across a snapping chest is moved off a floor too steep to stand on (M4a review issue 4).
inline constexpr double kEventChestNudgeCm = 100.0;
/// How far across a snapping chest with no floor in reach at its point is moved to the nearest one (M4b).
inline constexpr double kEventChestNoFloorCm = 500.0;

/// Where a reward chest rests: its point at `event_chest_rest_height_cm`, but for a SnapToGround one whose floor there
/// is steeper than a creature stands on (52 deg: a rock's face, Lambasted, Sandblasted!'s at 54 deg, 140 cm over the
/// flat landscape a metre west): the nearest floor that is not, within `kEventChestNudgeCm` across
/// (WorldGround::place). None there: where it was. INFERRED: a chest's SnapToGround on a rock face showed it tilted or
/// half in the air; nothing says retail moves it.
struct EventChestRest {
    double x_cm = 0, y_cm = 0, z_cm = 0;
    bool nudged = false;
};

inline EventChestRest event_chest_rest(const world::WorldGround& ground, double x_cm, double y_cm, double z_cm,
                                       std::string_view snapping) {
    EventChestRest out{x_cm, y_cm, event_chest_rest_height_cm(ground, x_cm, y_cm, z_cm, snapping), false};
    if (snapping != "SnapToGround") return out;
    const auto floor = ground.settle(x_cm, y_cm, z_cm);
    const world::GroundAgent agent;
    const double standable = std::cos(agent.max_slope_deg * 3.14159265358979323846 / 180.0);
    if (floor && floor->normal_z >= standable) return out;
    // M4b: no floor in reach at all -- the point inside a rock taller than `settle` lifts out of (7 m) -- looks
    // further for one (`kEventChestNoFloorCm`).
    const auto beside =
        ground.place(x_cm, y_cm, z_cm, agent, world::SettleReach{}, floor ? kEventChestNudgeCm : kEventChestNoFloorCm);
    if (!beside || beside->floor.normal_z < standable) return out;
    return {beside->x, beside->y, beside->floor.z, beside->x != x_cm || beside->y != y_cm};
}

}  // namespace aoc::dynamic_events
