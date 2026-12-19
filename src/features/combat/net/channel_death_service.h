#pragma once
// Service that tracks active targeted continual (channeled) abilities and terminates
// them when their target dies or becomes invalid.
//
// Retail ground truth (design/ability-branches.json, the anim_branch_id rows at lines 9584 and 10092;
// docs/abilities.md):
// Continual abilities with required targets (AbilityActivationInput::Continual and
// TargetActivationRequirement::Always) that check target validity (bCheckTargetValidity: true,
// ApplicableLifeStates: 1 Living) have a conditional branch on OwnerHits:
// when IsDead(GetActiveTarget(GetInstigator(), Harm)) is true, the montage jumps to its Exit section
// (AnimBranch 0x5429e8dd15bb7647 for Disintegrate, design/ability-branches.json:9584;
// 0x5429e8dd1b698b44 for SuppressionRay, :10092).
//
// Wire protocol (docs/re/client-end-ability/retail-ability-component-blocks-tank-165606.txt:273-276):
// When a channel ends early due to target death:
//  1. ReplicatedActiveAbilities sends a jump to the Exit section (mpos = Exit section time,
//     bMayJumpToPosition: 1, AnimationCounter incremented).
//  2. Remaining queued ticks/hits are dropped.
//  3. The active ability is ended on the wire (ActiveAbilityCodec::ability_ended) and observers notified.
//  4. ClientEndAbility(instance) is sent to the caster.
//  5. Cost and cooldown settle through use_receipt.h's settlement rules (settle_cancel).
//
// Specific parity requirement (2026-10-14 addendum):
// "Void Silence then Disintegrate: a cast no longer ends when your first ever target dies."
// Each channel tracks the specific target actor it is currently channeling on, never a stale
// first target. Target A dying does not end a channel on Target B.

#include "abilities/targeting_catalog.h"

#include <cstdint>
#include <map>
#include <string>

namespace aoc::net {

/// Sink through which ChannelDeathService triggers server-side and wire-side actions
/// when an active channel's target dies or becomes invalid.
class IChannelDeathSink {
public:
    virtual ~IChannelDeathSink() = default;

    /// Called when an active channel must terminate due to target death or invalidity.
    /// The sink will:
    ///  - Jump the montage to the Exit section via send_cast_jump
    ///  - Drop remaining pending hits/sweeps
    ///  - Settle receipt via settle_cancel (cooldown/refund)
    ///  - End ability via end_ability and send_client_end_ability
    ///  - Clear hold and busy locks
    virtual void end_channel_on_target_death(const std::string& caster_key,
                                             uint64_t ability_id,
                                             int32_t instance,
                                             uint64_t target_actor,
                                             int animation) = 0;
};

struct ActiveChannel {
    std::string caster_key;
    uint64_t ability_id = 0;
    int32_t instance = 0;
    uint64_t target_actor = 0;
    int animation = 0;
};

class ChannelDeathService {
public:
    explicit ChannelDeathService(const aoc::abilities::TargetingCatalog& targeting,
                                 IChannelDeathSink& sink);

    /// Registers a channel as actively running on target_actor.
    /// Tracks only a continual ability that requires a living target (TargetingCatalog::requires_living_target).
    void start_channel(const std::string& caster_key,
                       uint64_t ability_id,
                       int32_t instance,
                       uint64_t target_actor,
                       int animation = 0);

    /// Stops tracking an active channel (e.g. normal completion, interrupt, or cancel).
    /// If instance is 0, any active channel for ability_id is stopped.
    void stop_channel(const std::string& caster_key, uint64_t ability_id, int32_t instance = 0);

    /// Clears any active channels for a caster (e.g. disconnect, death).
    void clear_channels_for_caster(const std::string& caster_key);

    /// Invoked whenever an actor (NPC or player) dies.
    /// Terminates any channel currently targeting that actor.
    void on_target_died(uint64_t dead_actor);

    /// Invoked when a target is found to be missing or invalid while hits are pending.
    /// If target_actor is non-zero, it must match the channel's active target.
    void on_target_invalid(const std::string& caster_key,
                           uint64_t ability_id,
                           int32_t instance,
                           uint64_t target_actor = 0);

private:
    const aoc::abilities::TargetingCatalog& targeting_;
    IChannelDeathSink& sink_;
    // caster_key -> ActiveChannel
    std::map<std::string, ActiveChannel> channels_by_caster_;
};

} // namespace aoc::net
