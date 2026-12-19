#pragma once
// How long an ability is unavailable, as the client learns it.
//
// `UAoCAbilityComponent::Cooldowns` is field 3 of the component's cache -- the
// one below `ReplicatedActiveAbilities` -- and it is an `FCooldownInstArray`,
// a fast array of `FCooldownInst`. The server wrote nothing to it, so a
// cooldown bar stayed empty and `CanUseAbility` had no reason to refuse a
// second use of anything.
//
// ## The item
//
// Two sizes appear in the captures, 128 bits and 289, and the second is the
// whole of `FCooldownInst`:
//
//     [item id 32][AbilityGuid 64][bCooldownTriggered 1]
//     [InitialCooldown float32]
//     [CooldownSynchronizedStartTime double][CooldownSynchronizedEndTime double]
//     [Charges int32]
//
// which is 289 exactly. It decodes to sense throughout -- `Fighter_Berserk`
// triggered, 30 seconds, start 14102264.825, end 14102294.825, charges 0 --
// and `end - start` is the duration in every one of the 265 items measured.
//
// This codec sent the 128-bit form first, on a measurement taken only from a
// capture of blocking, where every entry happened to be an untriggered one.
// The client refused a second use with "no charges left" -- correct, since
// the charges it never received read as zero -- and showed no timer at all,
// because the timer is `end` against the client's own copy of the server
// clock and neither end of that was being sent.
//
// The two times are `AGameStateBase::GetServerWorldTimeSeconds()`, which is
// the client's world time plus whatever `ReplicatedWorldTimeSeconds` last
// told it. A server that never replicates that leaves the client's delta at
// zero, and then these two numbers mean nothing to it.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include <cstdint>
#include <stdexcept>

namespace aoc::protocol::emit {

struct AbilityCooldown {
    uint64_t ability_id = 0;
    float seconds = 0.0f;
    bool triggered = true;      // running, rather than merely known about
    double started = 0.0;       // on the server world clock the client shares
    double ends = 0.0;
    int32_t charges = 0;        // what is left, which is zero for most
};

class CooldownCodec {
public:
    static constexpr uint32_t kCooldownsField = 3;
    static constexpr uint32_t kFieldMax = 31;   // as the confirmation writes it

    /// One changed entry of `Cooldowns`, as a content block on the ability
    /// component. `item_id` is the entry's stable replication id, so a second
    /// use of the same ability replaces its entry rather than adding one.
    static BunchWriter cooldown(uint64_t component_guid, uint32_t array_key, uint32_t item_id,
                                const AbilityCooldown& entry);

    /// The same block for a component that is named by its whole NetGUID -- a trade wagon's AbilityComponent carries its actor's
    /// server id and randomizer, where the player's has neither -- and in the form retail's caravan block has it: the bit in
    /// front of the delta SET, where the player's own is clear ("the legacy fast array path", above). L__Convert_to_Raft pkt127
    /// and L__Convert_to_Wagon pkt63 are 439 bits each, 418 of them the array (docs/caravans-rpcs.md 3.7; the item is the
    /// 289 bits above, test_caravan_conversion_codec rebuilds both blocks).
    static BunchWriter cooldown_at(const FIntrepidNetworkGUID& component_guid, uint32_t array_key, uint32_t item_id,
                                   const AbilityCooldown& entry);

    /// The cooldown is over, or was never really there: the entry removed.
    static BunchWriter cooldown_ended(uint64_t component_guid, uint32_t array_key, uint32_t item_id);

    /// The removal in `cooldown_at`'s form -- the component's whole NetGUID, the bit in front of the delta set -- with its
    /// base said rather than taken as the key before it: retail's removal of a mount's Dash entry skips a key, key 21 on
    /// base 19 and key 24 on base 22, where every entry is its base plus one (pcaps/mounts.zip, the Drake of the Canopy,
    /// pkts 2306 and 4668: 182 bits, one item deleted, none changed; net/npc/mount_sprint.h). `base_key` is below
    /// `array_key`.
    static BunchWriter cooldown_ended_at(const FIntrepidNetworkGUID& component_guid, uint32_t array_key, uint32_t base_key,
                                         uint32_t item_id);

private:
    // The same fast array delta shape the confirmation uses, including the
    // base key it chains onto (protocol/emit/active_ability_codec.h).
    static BunchWriter component(const FIntrepidNetworkGUID& component_guid, bool delta_bit, uint32_t array_key,
                                 uint32_t base_key, const BunchWriter& item, uint32_t deleted);
    static BunchWriter item_of(uint32_t item_id, const AbilityCooldown& entry);
};
}
