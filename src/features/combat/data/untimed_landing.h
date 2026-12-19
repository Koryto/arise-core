#pragma once
// A use with no montage hit must not borrow a hit delivered by an effect's
// reaction. Reflect arms that reaction; the incoming blow fires it.
#include <cstdint>

namespace aoc::abilities {
class DamageCatalog;
class ReactionCatalog;
struct ProjectileHit;
using HitRow = ProjectileHit;

const HitRow* untimed_enemy_landing(uint64_t ability, const DamageCatalog& damage,
                                    const ReactionCatalog& reactions);
}  // namespace aoc::abilities
