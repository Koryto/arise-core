#pragma once
// The jump of a branch the server takes onto another montage
// (net/game_server/game_server_abilities.inl `leave_on_server_branch`,
// `take_branch`, `send_cast_jump`; abilities/anim_branch_catalog.h).
//
// `Fighter_Whirlwind`'s conditional branch is not predicted on the owner's
// client, so the server picks the variant of `Fighter_Whirlwind_End` and
// sends it. With `Fighter_Passive_Whirlwind_Climactic` bought that variant is
// another montage, `ABLT_WhirlwindClimactic_Notify_Montage`, from its start:
// the jump names that asset (`branch_jump_item`). What the spin's own montage
// would still have landed past the jump is taken back by
// `drop_hits_past_branch` (net/connection/pending_hit_release.h), and the
// use ends on the new montage's clock by `end_use_on_branch`
// (net/connection/predicted_use_end.h).
//
// A free function, so test_whirlwind_climactic_branch encodes the very item
// `send_cast_jump` sends.
#include "protocol/emit/active_ability_codec.h"

#include <cstdint>
#include <utility>

namespace aoc::net {

/// The jump item of a branch the server took onto another montage: `jump` is
/// the use's own jump item (`GameServer::cast_jump_item`: its instance, its
/// instigator, its CastDuration, its PlayRate, its Targets), and this names
/// `montage` -- the branch record's asset, already exported to the connection
/// (`GameServer::montage_reference`; never empty here) -- from `position`, the
/// variant's section start in that montage's own seconds, with
/// `bMayJumpToPosition` and the next AnimationCounter. Retail's shape for a
/// server-side branch onto the branch record's own montage: Tank_Charge's item
/// again with `CM_M_ABLT_Charge_Proxy_Montage` at its LoopEnd 1.7319, jump 1,
/// counter 151 -> 152 (pcaps/captures.zip, aoc_tank_ability_rotation_20260203_165606
/// f3727; docs/re/client-end-ability/retail-ability-component-blocks-tank-165606.txt:213).
/// Conditional branches default to flag0. Charge's capped hold is predicted
/// locally and passes flag1, matching its captured cap update.
inline aoc::protocol::emit::ActiveAbility branch_jump_item(aoc::protocol::emit::ActiveAbility jump,
                                                           const aoc::protocol::emit::ObjectReference& montage,
                                                           float position, int32_t& animation_counter,
                                                           const aoc::protocol::emit::ObjectReference* event_instigator = nullptr,
                                                           bool branch_predicted = false) {
    jump.montage = montage;
    jump.montage_position = position;
    jump.may_jump = true;
    // Charge's native maximum hold is predicted by the autonomous client;
    // its cap update retains1. Server-only conditional branches keep0.
    jump.branch_predicted = branch_predicted;
    jump.animation_counter = ++animation_counter;
    // ReflectSuccess carries the attacking actor from the hit event:
    // retail tank165606 f4865, docs/re/client-end-ability/
    // retail-ability-component-blocks-tank-165606.txt:272.
    if (event_instigator) jump.instigator = *event_instigator;
    return jump;
}

}  // namespace aoc::net
