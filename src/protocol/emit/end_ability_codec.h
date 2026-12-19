#pragma once
// Telling the client that an ability it already started is not happening.
//
// Nothing calls this at present, and that is the finding rather than an
// oversight. It was written to stop a refused attack from animating, and the
// server's own wire journal showed what it really did: one confirmation
// followed by twenty-seven of these in 840 ms, because the client offers a
// use every 30 ms and the animation gate lets one through every 400. Each
// one cancelled an animation the client had already begun. A use that merely
// arrived early is not a use that is refused, and only the second is worth
// an answer -- so the early ones are now dropped in silence and this is kept
// for a use that genuinely cannot happen.
//
// The client predicts. It plays the animation the moment the key goes down
// and sends `ServerTriggerAbility` to have it confirmed, so a server that
// simply drops a trigger has not stopped anything a player can see: with the
// block key held, the refused attacks still animated, and the character
// flickered between blocking and swinging several times a second because the
// client kept predicting, getting no answer, and predicting again.
//
// `UAoCAbilityComponent::ClientEndAbility(int32 ClientInstanceId)` is the
// answer. The id is the client's own, taken from the trigger it sent --
// `ServerTriggerAbility(int64 AbilityGuid, int32 ClientInstanceId, ...)` --
// so the client ends the prediction it actually made rather than whatever it
// is running now.
//
// The framing is an RPC on a subobject, which is not the custom-delta shape
// the confirmations use:
//
//     [bHasRepLayout=0][bIsActor=0][128-bit FIntrepidNetworkGUID]
//     [bStablyNamed=1][SIP payload bits][field index][parameters]
//
// The field index is bounded by the component's own cache, the same 31 the
// confirmation writes, and `ClientEndAbility` is index 18 of it -- read out
// of the running client with `design generator AoCAbilityComponent
// --calibrate ServerTriggerAbility=30`, and then confirmed by the client
// itself: sending one block per index and reading the names back out of its
// log named `ClientEndAbility` for exactly this one.
//
// ## The parameter presence bit
//
// An RPC's parameters are not written back to back. `FRepLayout::
// SendPropertiesForRPC` writes one bit per parameter saying whether it is
// there at all -- a parameter still at its default is sent as a single zero
// bit and no value -- and the receiver reads that bit before each one.
//
// Leaving it out is why the first version of this reached the right function
// and got nowhere: the client logged `ReceivePropertiesForRPC -
// Reader.IsError() == true: Function: ClientEndAbility` for every single
// refusal, because it took the low bit of the id as the flag and then read
// thirty-two more bits out of a payload that had thirty-one left.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include <cstdint>
#include <stdexcept>

namespace aoc::protocol::emit {

class EndAbilityCodec {
public:
    // Measured against the client, not counted. `class_net_cache.py` puts
    // the component's functions at 8 and this one at 18, and writing 18 made
    // the client resolve `ClientOnEffectResisted` instead -- two along.
    //
    // Sending one block per index over 12..24 and reading the names back out
    // of the client's log settles it. Exactly six were named --
    // `AbilityDebugDrawCoordinateSystem_Multicast`,
    // `AbilityDebugDrawSphere_Multicast`, `ClientEndAbility`,
    // `ClientOnEffectImmune`, `ClientOnEffectResisted` and
    // `DrawProjectilePathSegment_Multicast` -- and exactly seven were
    // "Rejected RPC function due to access rights". Only one base fits both
    // counts and both sets: the functions start at 6, which makes the six
    // named ones 12, 14, 16, 17, 18 and 19 and leaves the seven refused ones
    // the `_ProxyMulticast` and `Server*` entries between them.
    static constexpr uint32_t kClientEndAbilityField = 16;
    static constexpr uint32_t kClientOnEffectImmuneField = 17;
    static constexpr uint32_t kClientOnEffectResistedField = 18;
    static constexpr uint32_t kFieldMax = 31;

    /// `ClientEndAbility(client_instance_id)` on the character's ability
    /// component, ready to go out on the pawn channel.
    static BunchWriter client_end_ability(uint64_t component_guid, int32_t client_instance_id) {
        return build({component_guid, 0, 0}, kClientEndAbilityField, client_instance_id);
    }

    /// The same call on a component named by its whole NetGUID -- a summoned
    /// mount's AbilityComponent carries its actor's server id and randomizer,
    /// where the character's has neither -- ready to go out on that actor's
    /// channel. Retail's own refusal is in this form: `ClientEndAbility(179)`
    /// on component 0x1cd1be, server id 36, randomizer 1007864092, 185 bits
    /// (aoc_tank_ability_rotation_20260203_165955.pcap; test_end_ability_codec
    /// rebuilds it bit for bit).
    static BunchWriter client_end_ability_at(const FIntrepidNetworkGUID& component, int32_t client_instance_id) {
        return build(component, kClientEndAbilityField, client_instance_id);
    }

    /// `UAoCAbilityComponent::ClientOnEffectImmune(const FEffectRecord_EffectGUID& EffectGUID, const AActor* Target)`
    /// (field 17) and `ClientOnEffectResisted` (field 18), `GameSystemsPlugin_parameters.hpp:50862-50880`.
    static BunchWriter client_on_effect_immune(uint64_t component_guid, uint64_t effect_guid,
                                               const FIntrepidNetworkGUID& target) {
        return build_effect_feedback({component_guid, 0, 0}, kClientOnEffectImmuneField, effect_guid, target);
    }
    static BunchWriter client_on_effect_immune_at(const FIntrepidNetworkGUID& component, uint64_t effect_guid,
                                                  const FIntrepidNetworkGUID& target) {
        return build_effect_feedback(component, kClientOnEffectImmuneField, effect_guid, target);
    }
    static BunchWriter client_on_effect_resisted(uint64_t component_guid, uint64_t effect_guid,
                                                 const FIntrepidNetworkGUID& target) {
        return build_effect_feedback({component_guid, 0, 0}, kClientOnEffectResistedField, effect_guid, target);
    }
    static BunchWriter client_on_effect_resisted_at(const FIntrepidNetworkGUID& component, uint64_t effect_guid,
                                                    const FIntrepidNetworkGUID& target) {
        return build_effect_feedback(component, kClientOnEffectResistedField, effect_guid, target);
    }

private:
    static BunchWriter build(const FIntrepidNetworkGUID& component, uint32_t field, int32_t client_instance_id);
    static BunchWriter build_effect_feedback(const FIntrepidNetworkGUID& component, uint32_t field,
                                             uint64_t effect_guid, const FIntrepidNetworkGUID& target);
};
}
