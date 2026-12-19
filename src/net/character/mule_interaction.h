#pragma once
// A 78 on the player's own mount, and what it asks for when the mount is a
// crate mule (docs/trading.md 4.6). The pure half: which part it names, and
// the decision from the ZoneID, the part, what the player holds and what the
// bags hold -- `GameServer::interact_own_mount` (trading.inl) carries it out,
// the same split net/character/mount_interaction.h keeps for getting on.
//
// A crate mule has two saddle-bag InteractableComponents besides the ride
// input every mount has (MountLayout::kSaddleBagInteract1/2, +24 and +28).
// Their input 0 is "Place Crate" (PID_SaddleBag), and a 78 on it carries no
// ZoneID at all: the load (SADDLE1 pkt39) and the unload (fish pkt304) are
// both 147 bits with the ZoneID left unwritten. Their input 2 is
// Mount_Interaction, and getting on by a bag is ZoneID 2 on it (fish pkt919).
// test_mule_interaction pins all three.
//
// What retail answers, from its captures:
//   * a crate on the back, the bag empty: Load, into that bag (SADDLE1 pkt49,
//     tank_crates pkt1483 for the second bag);
//   * a crate on the back, the bag full: Full -- "Storage is Full" and
//     nothing else, even with the other bag empty (metalworking pkt1983/1986;
//     the player then pressed F on the other bag, pkt2077-2084). Not "try the
//     other bag", which the plan guessed;
//   * empty hands, the bag loaded: Unload, out of that bag (fish pkt304/309,
//     pkt641/647);
//   * empty hands, the bag empty: Empty, "Storage is Empty", even with the
//     other bag loaded (fish pkt524/529, then pkt641 unloads the other).
//
// Every other 78 on the player's own mount is what it was before the mule:
// a ride, in the ZoneID it names or, with none, the ride input's own zone.
#include "net/npc/mount_channels.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/mount_link_codec.h"

#include <array>
#include <cstdint>
#include <optional>

namespace aoc::net {

/// Which part of the player's own mount a 78 names.
enum class MountPart : uint8_t {
    NotOwn,        // not the player's mount at all
    Interactable,  // the ride input's own component, actor + kInteractable
    SaddleBag1,    // a crate mule's SaddleBagInteract1, + 24
    SaddleBag2,    // SaddleBagInteract2, + 28
    Other,         // any other id of the mount's run
};

/// The part of the mount `actor` that `target` names: any id in [actor,
/// actor + kMountGuidStride) with the actor's own ServerId and Randomizer is
/// the mount's. The saddle bags are parts only of a mount that has them.
inline MountPart part_of_own_mount(const protocol::emit::FIntrepidNetworkGUID& actor,
                                   const protocol::emit::FIntrepidNetworkGUID& target, bool saddle_bags) {
    if (!actor.ObjectId || target.ServerId != actor.ServerId || target.Randomizer != actor.Randomizer ||
        target.ObjectId < actor.ObjectId || target.ObjectId >= actor.ObjectId + kMountGuidStride)
        return MountPart::NotOwn;
    const uint64_t offset = target.ObjectId - actor.ObjectId;
    if (offset == MountLayout::kInteractable) return MountPart::Interactable;
    if (saddle_bags && offset == MountLayout::kSaddleBagInteract1) return MountPart::SaddleBag1;
    if (saddle_bags && offset == MountLayout::kSaddleBagInteract2) return MountPart::SaddleBag2;
    return MountPart::Other;
}

/// What the 78 asks for. `bag` is 0 or 1 for the four saddle-bag answers.
enum class MuleAction : uint8_t { None, Ride, Load, Unload, Empty, Full };
struct MuleDecision {
    MuleAction action = MuleAction::None;
    int bag = -1;
    uint16_t zone = protocol::emit::MountLinkCodec::kRiderZone;  // for Ride
    bool operator==(const MuleDecision&) const = default;
};

/// The bags' input 0, "Place Crate" (SaddleBagCodec::kPlaceCrateInput): the
/// ZoneID a load or an unload carries, which the client leaves unwritten.
inline constexpr uint16_t kPlaceCrateZone = 0;

/// The decision. `crate_in_hands`: the player carries a crate in the
/// CargoHold; `bags_loaded`: which of the mule's bags hold one; `riding`:
/// the player sits on this mount -- a bag is not loaded or emptied from the
/// saddle, and says None.
inline MuleDecision decide_mule_interaction(std::optional<uint16_t> zone_id, MountPart part, bool crate_in_hands,
                                            const std::array<bool, 2>& bags_loaded, bool riding) {
    using protocol::emit::MountLinkCodec;
    if (part == MountPart::NotOwn) return {};
    // ZoneID 2 on any part is getting on, a saddle bag's own Mount_Interaction
    // input included (fish pkt919).
    if (zone_id == MountLinkCodec::kRiderZone) return {MuleAction::Ride, -1, MountLinkCodec::kRiderZone};
    if (part != MountPart::SaddleBag1 && part != MountPart::SaddleBag2)
        return {MuleAction::Ride, -1, zone_id.value_or(MountLinkCodec::kRiderZone)};
    // A saddle bag: "Place Crate" is its input 0, sent with no ZoneID. A bag
    // has no input 1 or 3 (its InteractionInputData holds [0] and [2]).
    if (zone_id.value_or(kPlaceCrateZone) != kPlaceCrateZone || riding) return {};
    const int bag = part == MountPart::SaddleBag1 ? 0 : 1;
    const bool loaded = bags_loaded[static_cast<size_t>(bag)];
    if (crate_in_hands) return {loaded ? MuleAction::Full : MuleAction::Load, bag};
    return {loaded ? MuleAction::Unload : MuleAction::Empty, bag};
}

}  // namespace aoc::net
