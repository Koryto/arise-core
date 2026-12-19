#pragma once
// Summoner_DimensionalBolt's second press: the pet goes to what the bolt
// marked (design/ability-hits.json, design/effect-records.json,
// docs/re/teleport-records.json).
//
// The data: the first press fires the bolt (hit key 1), whose
// `Summoner_DimensionalBolt` debuff on the struck mob lasts
// `5 * SelectFloat(GetEffectCountByTag(GetInstigator(), "pet.summon") > 0, 1.0, 0.0)`
// -- five seconds with a pet out, none without. Inside it the client presses
// again with another AnimationIndex (emu-20261003-194059.log: 1, with the
// Spirit Guardian out; emu-20261011-101754.log: 2, with the Spirit Hunter
// out; the first press 0 in both), and the ability's two teleport hits are
// what those presses fire:
//
//   key 2  `_TeleportTarget` (Enemy) recurses into `_Teleport` (Ally only,
//          ApplicableTargets 4 -- never Self -- within 3500 cm, requirement
//          "the target is no Hunter"), whose teleport record
//          `Summoner_DimensionalBolt` moves its target to the Source, the
//          marked mob;
//   key 7  `_TeleportTarget_Behind` recurses into `_Teleport_Behind` at
//          `Default_TargetPet` (requirement "the target is a Hunter"), record
//          `Summoner_DimensionalBolt_Behind`.
//
// So the pet moves, not the Summoner: the ally hit takes no Self, and the
// mark lasts nothing without a pet. The two teleport scripts
// (BP_DimensionalBoltTeleportScript, `_Behind`) are not decoded, so where
// exactly at the mob is this server's choice: at its body's edge, on the
// pet's side, or for the Hunter on the far side from its owner.
#include <array>
#include <cmath>
#include <cstdint>

namespace aoc::world {

inline constexpr uint64_t kDimensionalBolt = 0x5429e83f2c52c718ULL;
/// `Summoner_DimensionalBolt_Teleport`'s valid_distance (design/ability-targeting.json).
inline constexpr double kBoltTeleportReachCm = 3500.0;

enum class BoltRecast { None, PetToMark, HunterBehindMark };

/// What a press of `ability` with this AnimationIndex asks: the plain bolt
/// (0, or any other ability), the pet to the mark (1), the Hunter behind it (2).
inline BoltRecast bolt_recast(uint64_t ability, int32_t animation_index) {
    if (ability != kDimensionalBolt) return BoltRecast::None;
    if (animation_index == 1) return BoltRecast::PetToMark;
    if (animation_index == 2) return BoltRecast::HunterBehindMark;
    return BoltRecast::None;
}

/// Where the pet lands at the mob standing at `mob` with body radius
/// `radius`: on the line from `from` (the pet, or for the Hunter its owner)
/// through the mob, `radius` short of its centre -- or past it, behind.
inline std::array<double, 3> bolt_landing(const std::array<double, 3>& from, const std::array<double, 3>& mob,
                                          double radius, bool behind) {
    double dx = mob[0] - from[0], dy = mob[1] - from[1];
    const double gap = std::sqrt(dx * dx + dy * dy);
    if (gap > 0) { dx /= gap; dy /= gap; } else { dx = 1; dy = 0; }
    const double along = behind ? radius : -radius;
    return {mob[0] + dx * along, mob[1] + dy * along, mob[2]};
}

/// The creature a first press of the bolt strikes. The bolt is a lock-on
/// strike at an enemy; a Summoner who has their own pet selected (to command
/// it) has no enemy selected, and the press landed nothing -- "later casts
/// often did nothing, most of all while your pet was selected" is the other
/// server's note, checked here against develop, where `strike_active_target`
/// found no creature behind the pet and refused. With the pet selected the
/// bolt goes to the creature the pet is fighting (`PetOrders::target`, 0 when
/// it fights none, and then the press has no target, as before). Any other
/// selection is the target as it was.
inline uint64_t bolt_victim(uint64_t selected, uint64_t own_pet_actor, uint64_t pet_target) {
    if (own_pet_actor != 0 && selected == own_pet_actor) return pet_target;
    return selected;
}

}  // namespace aoc::world
