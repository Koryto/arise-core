#pragma once
// How high a creature's own capsule stands it above the ground, and the
// handful of places that number decides: a GM spawn standing on its own
// floor, a chase aiming at the floor its target stands on, a population
// creature at rest, and a walk closing on the height its goal stands at
// (docs/open-defects.md, "A GM goblin stands lower than the world's own").
// Each of them asks the landscape only about something standing on it
// (`on_landscape`): a town's floor sits some 50 m over the landscape's own
// ground, and a creature fighting there went under it by following that
// ground (docs/open-defects.md, "A creature fighting on a town's floor
// sinks under it").
// Pure functions over plain numbers (and one over a WorldGround), so a test
// can check the arithmetic without a GameServer. net/game_server/npc_movement.inl and
// net/game_server/monster_population.inl call these at runtime;
// world/monster_catalog.h calls `standing_height_cm` itself, once per
// resolved class, to fill in `MonsterDefinition::standing_height_cm`.
#include "world/monster_definition.h"
#include "world/npc_walk.h"
#include "world/terrain_heights.h"
#include "world/world_ground.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>

namespace aoc::world {

// How close to the landscape's own ground something's feet have to be before
// that ground means anything to it (`on_landscape`): a GM a spawn stands
// beside, the player a chase runs at, the creature a walk moves. Chosen, not
// read: nothing in the game's files says how far off the ground a GM -- or
// a floor, a bridge deck, a dungeon, none of which `TerrainHeights` knows
// about at all -- may sit before its landscape stops meaning anything to
// them. 300 cm is generous enough for a slope, a crouch or a jump, nowhere
// near enough for a floor (docs/open-defects.md, "A GM goblin stands lower
// than the world's own"). Measured from the feet, not the ground, it does
// take the highest captured jump: the Falling move of
// test_packed_character_move.cpp at z 16108.8 stood 320.5 cm over the
// heights file's ground, its feet 222.5 (docs/open-defects.md, "A creature
// fighting on a town's floor sinks under it").
inline constexpr double kGmOnLandscapeBandCm = 300.0;

/// A creature's standing height above the ground: its own
/// `CapsuleComponent::CapsuleHalfHeight`, scaled, plus the clearance every
/// capsule leaves above the ground. For a 1.5-scale goblin with no override
/// of its own, 1.5 x 96.0 + 2.0 = 146.0 cm -- retail's captured Sickly
/// Goblin's own figure.
inline double standing_height_cm(double capsule_half_height_cm, double scale) {
    return capsule_half_height_cm * scale + kGroundClearanceCm;
}

/// `definition`'s own standing height, or a player's when there is none to
/// ask: a roster NPC, or an archetype nothing in the catalog resolves.
inline double standing_height_of(const std::shared_ptr<const MonsterDefinition>& definition) {
    return definition ? definition->standing_height_cm : kPlayerStandingHeightCm;
}

/// Where `z_cm` puts a player's own feet, with `own_standing_height_cm`
/// standing there instead of a player's: the height a class of a different
/// standing height would occupy at whatever floor `z_cm` sits on. Only
/// right when `z_cm` really is measured at that floor -- a jump, a mount, a
/// crouch can all put it somewhere else -- so this is the fallback for once
/// the heights file has been asked about the actual floor and had nothing
/// to say: no cell there, or a landscape the player does not stand on
/// (`on_landscape`) -- never the first choice.
inline double floor_height_cm(double z_cm, double own_standing_height_cm) {
    return z_cm - kPlayerStandingHeightCm + own_standing_height_cm;
}

/// Whether something `own_standing_height_cm` tall stands on the landscape
/// at `z_cm`, closely enough for the ground under it to mean anything: its
/// feet -- its z less its own standing height -- within
/// `kGmOnLandscapeBandCm` of the heights file's ground there. A player
/// (a GM, a chase's target) stands `kPlayerStandingHeightCm` tall; a
/// creature its own, off a lineage's `CapsuleHalfHeight`, which reaches
/// 600 cm in config/monsters/blueprints -- so a band measured from the
/// ground itself would never count the tallest creatures as on the
/// landscape at all. No ground there (off the landscape, or no heights
/// file) is not on it either.
inline bool on_landscape(double z_cm, std::optional<double> ground_cm, double own_standing_height_cm) {
    return ground_cm.has_value() && std::abs(z_cm - own_standing_height_cm - *ground_cm) <= kGmOnLandscapeBandCm;
}

/// Where a GM spawn should stand in z: the landscape's own ground at the
/// spawn point plus the spawned class's own standing height, whenever the
/// GM is themselves standing on the landscape closely enough to trust it
/// there (`on_landscape`) and the heights file has a cell at the spawn
/// point too -- never the GM's own z in that case, since a GM mid-jump or
/// on a mount is not standing at their reported z either, and the
/// landscape's own ground does not care what either of them is doing
/// (docs/open-defects.md, "A GM goblin stands lower than the world's own").
/// `floor_height_cm` off the GM's own z is all that is left to stand a
/// spawn on once the landscape is not trusted, or has nothing to say at the
/// spawn point.
inline double gm_spawn_height_cm(double gm_z_cm, std::optional<double> ground_under_gm_cm,
                                 std::optional<double> ground_at_spawn_cm, double own_standing_height_cm) {
    if (on_landscape(gm_z_cm, ground_under_gm_cm, kPlayerStandingHeightCm) && ground_at_spawn_cm.has_value())
        return *ground_at_spawn_cm + own_standing_height_cm;
    return floor_height_cm(gm_z_cm, own_standing_height_cm);
}

/// Where a chase aims its walk in z: the landscape's own ground under the
/// target plus the chasing creature's own standing height, wherever the
/// target stands on the landscape (`on_landscape`, the same test a GM spawn
/// makes of the GM) -- never the target's own reported z there, which a
/// jump, a mount, or a rock the heights file does not model can all make
/// wrong for as long as the chase lasts, and which used to be read directly
/// (docs/open-defects.md, "A GM goblin stands lower than the world's own").
/// Anywhere else -- a town's floor some 50 m over the landscape's own
/// ground, or no heights cell under the target at all -- `floor_height_cm`
/// off the target's own z, the floor they stand on: trusting the ground
/// under a town's floor sank a goblin fighting on it out of sight
/// (docs/open-defects.md, "A creature fighting on a town's floor sinks
/// under it").
inline double chase_goal_z_cm(double target_z_cm, std::optional<double> ground_at_target_cm,
                              double own_standing_height_cm) {
    if (on_landscape(target_z_cm, ground_at_target_cm, kPlayerStandingHeightCm))
        return *ground_at_target_cm + own_standing_height_cm;
    return floor_height_cm(target_z_cm, own_standing_height_cm);
}

/// How far over the heights file's ground a SnapToGround placement's feet
/// may be authored and still be taken for a creature standing on that
/// ground (`population_rest_height_cm`): 300 cm, the same band
/// `on_landscape` uses, chosen rather than read. The population rows that
/// snap (config/monsters/populations/*.json against
/// design/population-snapping.json) show no gap in feet-above-ground to put
/// a lower cutoff in: of the 41,683 with a heights cell, 13,498 stand 0-300
/// cm over it and 7,770 stand higher, every 100 cm bucket from 0 to 600
/// holding hundreds and the tail running past 50 m (docs/open-defects.md,
/// "A GM goblin stands lower than the world's own").
inline constexpr double kPopulationSnapBandCm = kGmOnLandscapeBandCm;

/// A creature at rest, stood on the heights file's ground plus its own
/// standing height: lifted when the placement is at or a little under that
/// height (`0 <= placement - ground < standing height`). A placement the
/// heightmap reads as *below* its ground, by any amount, is left alone: that
/// is an interior a heightmap of the outdoor landscape does not model (a
/// cave, a tomb, a dungeon), not a creature standing a little short of the
/// surface. So is one where the heights file has no cell, and one already at
/// or over its standing height (a rock, a floor), which is all a GM's own
/// `at` point -- a bridge two metres up, an authored `!event` row -- may
/// ask of it: `lower` false.
///
/// `lower` true is for an authored population placement whose instance
/// snaps (`PopulationSnappingCatalog::snaps_to_ground`): the way the
/// client's spawner puts a SnapToGround instance on Land on the ground, it
/// is lowered too when its feet -- `placement - ground - standing height` --
/// are no more than `kPopulationSnapBandCm` over the ground. Further up is a
/// rock, a bridge or a town's floor 50 m over the landscape, and kept
/// (docs/open-defects.md, "A GM goblin stands lower than the world's own").
inline double population_rest_height_cm(double placement_z_cm, std::optional<double> ground_cm,
                                        double own_standing_height_cm, bool lower) {
    if (!ground_cm.has_value()) return placement_z_cm;
    const double offset = placement_z_cm - *ground_cm;
    if (offset < 0) return placement_z_cm;
    if (offset >= own_standing_height_cm &&
        (!lower || offset - own_standing_height_cm > kPopulationSnapBandCm))
        return placement_z_cm;
    return *ground_cm + own_standing_height_cm;
}

/// Where an authored object with no standing height of its own rests (a
/// quest object, GameServer::quest_object_rest_z): `population_rest_height_cm`
/// over the floor a line dropped from its point meets first
/// (`WorldGround::settle`) -- the landscape, or a structure's floor over it.
/// The heights file alone does not do: it is the landscape under a paved
/// courtyard, and lowering onto it buried The Root of the Problem's
/// corrupted root at Warhelm 94 cm under SM_Aela_Floor_02 (#164: row z
/// 21268.7, landscape 21057.2, the floor's top 21151.7, collision_probe
/// --floors on verra-collision.bin). Without a collision file `settle` falls
/// onto the landscape alone, the rule as it was.
inline double object_rest_height_cm(const WorldGround& ground, double x_cm, double y_cm, double placement_z_cm,
                                    bool lower) {
    const auto floor = ground.settle(x_cm, y_cm, placement_z_cm);
    return population_rest_height_cm(placement_z_cm, floor ? std::optional<double>(floor->z) : std::nullopt, 0.0,
                                     lower);
}

/// Where a walking step leaves a creature's height, once the terrain says
/// how the ground under it behaved. A sloping walk (a chase or a walk home,
/// `NpcWalk::slope`) closes its height above the ground on the *goal's* own
/// height above the ground, by the fraction of the room left before the
/// walk's own stop-short point that this step covered
/// (`interpolate_height_cm`, world/npc_walk.h -- the one rule `step_walk`
/// itself closes its own no-terrain slope by, so the two can never
/// disagree). A walk that does not slope (`!nudge`, `!walk`) keeps whatever
/// height above the ground it had. Both need only the step's own two ends
/// to have a heights cell; a sloping walk whose *goal* has none still
/// follows the plain rise, since it has nothing else left to close on.
/// `walk`'s own no-terrain z (`walk.z`) stands in where the step's own two
/// ends -- where it started, where it ended -- do not both have one, and
/// wherever the creature, `own_standing_height_cm` tall, does not stand on
/// the landscape where the step began (`on_landscape`): on a town's floor
/// some 50 m over it, or in a dungeon under it, the landscape's rise is not
/// the floor's. There a `!walk` keeps its height, and a chase across the
/// floor or a walk home to a spawn point on it closes on its goal in a
/// straight line (docs/open-defects.md, "A creature fighting on a town's
/// floor sinks under it").
inline double settled_height_cm(double z_cm, const NpcWalk& walk, const TerrainHeights& terrain,
                                double from_x, double from_y, double own_standing_height_cm) {
    const auto ground_from = terrain.ground(from_x, from_y);
    const auto ground_to = terrain.ground(walk.x, walk.y);
    if (!ground_from.has_value() || !ground_to.has_value()) return walk.z;
    if (!on_landscape(z_cm, ground_from, own_standing_height_cm)) return walk.z;
    const double risen = z_cm + (*ground_to - *ground_from);
    if (!walk.slope) return risen;
    const auto ground_goal = terrain.ground(walk.goal_x, walk.goal_y);
    if (!ground_goal.has_value()) return risen;
    const double before_offset = z_cm - *ground_from;
    const double goal_offset = walk.goal_z - *ground_goal;
    const double room_before = std::hypot(walk.goal_x - from_x, walk.goal_y - from_y) - walk.stop_short_cm;
    const double room_after = std::hypot(walk.goal_x - walk.x, walk.goal_y - walk.y) - walk.stop_short_cm;
    return *ground_to + interpolate_height_cm(before_offset, goal_offset, room_before, room_after);
}

}  // namespace aoc::world
