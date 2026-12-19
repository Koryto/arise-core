#pragma once
// The use's ReplicatedActiveAbilities item, as retail's server sends it for an AFK fishing session
// (docs/fishing.md "The wire"). Header-only, so fishing.inl and test_fishing_wire build the very same items:
//
//   confirmation  captured_fishing_confirm_tank_pkt93   predicted 1, CastDuration 0, PlayRate 1, the montage from 0
//   LoopEnd jump  captured_fishing_loopend_*            the same item, predicted 0, MontagePosition 11.166666, may jump
//   AbilityEnd    captured_fishing_abilityend_tank_pkt36682   as the jump, 23.805052
//   end           captured_fishing_end_null_tank_pkt36797     net::ServerCasts::ended: montage null, counter + 1
//
// CastDuration 0 is what keeps the client from branching by itself: the server alone decides when the bite comes.
// Each update carries AnimationCounter + 1 (retail 647, 648, 649, ... 675, 676).
#include "protocol/emit/active_ability_codec.h"
#include "world/fishing/fishing_ids.h"

namespace aoc::world::fishing {

/// The use's confirmation: the client's prediction bound (predicted 1), the montage from its start, no jump.
inline protocol::emit::ActiveAbility fishing_confirmation(int64_t server_instance,
                                                         const protocol::emit::ObjectReference& pawn,
                                                         const protocol::emit::ObjectReference& montage,
                                                         int32_t counter) {
    protocol::emit::ActiveAbility a;
    a.ability_id = kEconomyFishingCast;
    a.server_instance_id = server_instance;
    a.instigator = pawn;
    a.cast_duration = 0.0f;
    a.play_rate = 1.0f;
    a.branch_predicted = true;
    a.montage = montage;
    a.montage_position = 0.0f;
    a.may_jump = false;
    a.animation_counter = counter;
    return a;
}

/// The same item with the montage jumped by the server to a section (LoopEnd, AbilityEnd, CastFail).
inline protocol::emit::ActiveAbility fishing_jump(protocol::emit::ActiveAbility last, float position, int32_t counter) {
    last.branch_predicted = false;
    last.montage_position = position;
    last.may_jump = true;
    last.animation_counter = counter;
    return last;
}

}  // namespace aoc::world::fishing
