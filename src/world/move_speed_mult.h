#pragma once
// The `MoveSpeedMult` stat's own share of a creature's run speed
// (docs/open-defects.md, "An effect that slows by lowering the
// MoveSpeedMult stat" -- and the review that found the base was wrong and an
// endless one would freeze a creature for life).
//
// `MoveSpeedMult` (design/stat-definitions.json:27130, id 0x6357c09a5679) is
// additive, not folded (`multiply_stat_mods` false, :27136), so
// `NpcCombatWorld::move_stat` keeps a plain running sum of what effects hold
// on it in `NpcCombatant::effect_stats` -- the delta from the base every
// creature starts at, not the stat itself (world/npc_combat.h's own file
// comment: "a stat nobody has moved is zero"). That base is not 1: the
// design's own chain for a creature (`NPC_Base` then `NPC_Elite_Scalar`,
// `NpcStatCatalog::stat`, world/npc_stats.h) starts the running total at the
// definition's own base expression -- `1 + fighterMomentumMult *
// fighterForm`, both zero off a creature, so 1 -- and `NPC_Elite_Scalar`
// then multiplies it by `1.05 + 0.1 * GetNpcEliteRank(GetSelf())`
// unconditionally (design/stat-initializers.json:3536-3537), at rank zero
// too: `world/npc_stats.h`'s own file comment says the scalar applies to an
// ordinary mob for exactly this reason. So an ordinary creature's own
// MoveSpeedMult is 1.05, not 1, and a rank-two elite's is 1.25 --
// `move_speed_mult_scale`, below, takes that resolved base as a parameter
// rather than assuming one, and `GameServer::move_speed_mult_base`
// (net/game_server/npc_movement.inl) is what resolves it.
//
// `UAoCCharacterMovement::GetMaxSpeed` (protocol notes)
// multiplies the client's own cache of this stat -- `mult`, `owner->vfunc
// +0xCD0`, a plain field read of the character's *current*, already-resolved
// value, not a delta -- into the character's base speed for its movement
// mode, and the snare's own factor (client_routine.txt) into the same product
// two multiplications later, unconditionally, whatever the movement mode.
// So the two combine as a plain product, and `tick_npc_movement`
// (net/game_server/npc_movement.inl) folds them the same way
// (`combined_run_speed_scale`, below).
//
// Not a verified retail clamp: `move_speed_mult_scale` holds the result to
// `low`/`high` when the caller has them (`MoveSpeedMult`'s own `value_min`/
// `value_max`, design/stat-definitions.json:27142, :27144, read through
// `stats::literal_bound` in `GameServer::move_speed_mult_bounds`) -- but that
// is this server's own floor and ceiling, not something these sources show
// retail enforcing on this particular stat. `bClampStatFinalValue`
// (`clamp_final_value`) is false for `MoveSpeedMult` (:27135), and the one
// clamp this repository has read in the client's own stat-mod accumulator
// (protocol notes, the ValueMin/ValueMax `maxss`/`minss` at
// its ll. 86-87) sits behind that same flag in the surrounding protocol analysis,
// so whether retail clamps an unclamped stat's own total the same way is not
// settled by these sources -- `client_routine.txt` shows no clamp of its own
// either. Held anyway, since something has to keep a share sane and nothing
// here contradicts a floor at 0 or a ceiling at the stat's own maximum.
//
// Only an effect with a real end is counted: one with none stands but is not
// counted here, for the reason `world::standing_lock` (world/crowd_control.h)
// gives for a lock with none -- nothing would ever take it off, and counting
// it would hold (or, past the stat's floor, freeze) a creature at that share
// for the rest of its life. `Mage_MagmaField_Slow` (-0.6, no `duration` at
// all, only `infinite_duration`) and `Vehicle_Naval_Anchor`'s `Anchored`
// (-5.0, the same shape) are both real records with no end an effect engine
// would ever remove; `Tank_AncestralBolas_Snare` (-0.3) carries
// `infinite_duration` too but a real `duration`, "2", which `EffectEngine::
// put_on` reads as an end and takes precedence (net/effect_engine.h, "an
// entry that got a real end ... must be refreshed and extended like any
// other") -- so it ends in two seconds and is counted the whole time.
// `move_speed_mult_without_end`, below, is how a creature's own tick says an
// endless one was found, the way `lock_without_end` already does for a lock.
#include "world/status_effects.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// The share of a creature's own run speed that `MoveSpeedMult` leaves it:
/// `base` (the creature's own, before any effect -- see the file comment)
/// plus `effect_stats_delta` (what is currently standing on it,
/// `move_speed_mult_delta` below), held to `low`/`high` when the caller has
/// them. One is no modifier at all; `Tank_AncestralBolas_Snare`'s -0.3 on a
/// rank-zero creature's 1.05 is 0.75, three quarters of its whole speed.
float move_speed_mult_scale(float base, float effect_stats_delta,
                            std::optional<float> low = std::nullopt,
                            std::optional<float> high = std::nullopt);

/// The sum of what every effect currently standing on `effects` holds on
/// `MoveSpeedMult` -- effects with a real, still-future end only (see the
/// file comment for why one with none is left out). The same `expires` test
/// `world::standing_lock` (world/crowd_control.h) applies to a lock.
float move_speed_mult_delta(const std::vector<StatusEffect>& effects,
                            std::chrono::steady_clock::time_point now);

/// Whether `on` holds `MoveSpeedMult` and stands with no end -- the
/// `MoveSpeedMult` twin of `world::lock_without_end` (world/crowd_control.h):
/// `move_speed_mult_delta` above already leaves it out, so this counts
/// nothing and freezes nothing; a creature's own tick names it once so the
/// record is seen instead of silently never taking effect (the same reason
/// `lock_without_end` exists).
bool move_speed_mult_without_end(const StatusEffect& on);

/// The one product `tick_npc_movement` moves a creature at: the crowd-control
/// share (`world::movement_scale`) and the `MoveSpeedMult` share above,
/// multiplied the way `UAoCCharacterMovement::GetMaxSpeed` multiplies its own
/// two caches together (see the file comment). Pulled out of the tick so a
/// test pins this arithmetic instead of repeating it.
inline float combined_run_speed_scale(float crowd_control_scale, float move_speed_scale) {
    return crowd_control_scale * move_speed_scale;
}

}  // namespace aoc::world
