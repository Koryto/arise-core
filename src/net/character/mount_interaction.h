#pragma once
// Getting on a mount with F, not through `!mountseat`'s own seating at
// summon (docs/mounts.md, "Getting on: CurrentInputStates and the F
// prompt"). Retail's own rider sends a 78 (`ServerInteractWithInteractableComponent`)
// naming the mount's own InteractableComponent -- actor +
// `MountLayout::kInteractable` (net/npc/npc_emitter.h) -- with ZoneID 2
// (`MountLinkCodec::kRiderZone`), 1.2-1.7 s after every one of its six
// captured opens, on the rider's own pawn channel (movement_mounts, channel
// 9). `test_mount_interaction.cpp` pins one: packet index 1116 of
// `src/protocol/tools/pcap_to_jsonl.py`'s own numbering of that capture,
// naming pkt 1025's own actor + 20 with ZoneID 2.
//
// This half decides whether a 78 asks to mount; net/game_server/
// net/emberspring_service.h carries it out -- the same split
// `net::shrine_for_interactable` (net/character/emberspring_attunement.h)
// keeps for a shrine's own 78. And, the same reason: not
// `ClientState::ActiveMount` (net/connection/client_state.h) itself, so this
// header stays as decoupled from the connection as that one is from
// `EmberspringPlacement`'s own owner.
#include "net/npc/npc_emitter.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/mount_link_codec.h"

#include <cstdint>
#include <optional>

namespace aoc::net {

/// The little a 78 needs of a connection's own mount: its actor's NetGUID
/// and whether it is already ridden.
struct MountRiderQuery {
    uint64_t object_id = 0;
    uint32_t server_id = 0;
    uint32_t randomizer = 0;
    bool seated = false;
};

/// Whether `component` is `mount`'s own InteractableComponent: `actor +
/// MountLayout::kInteractable`. False without a mount -- the way
/// `net::shrine_for_interactable` answers none for any GUID it does not
/// track.
bool names_mount_interactable(const std::optional<MountRiderQuery>& mount,
                              const protocol::emit::FIntrepidNetworkGUID& component);

/// Whether a 78 asks to mount `mount`: `names_mount_interactable` above,
/// with ZoneID `MountLinkCodec::kRiderZone`, and nobody rides it yet. False
/// for any other GUID or zone, no mount, or one already seated -- with
/// `!mountseat on` an automatic 78 would otherwise seat the rider twice.
bool mount_interact_requests_mounting(const std::optional<MountRiderQuery>& mount,
                                      const protocol::emit::FIntrepidNetworkGUID& component,
                                      std::optional<uint16_t> zone_id);

/// What a mount item's Summon_Mount cast does when `item_id` is the mount the player already has out: it puts it away instead of
/// summoning a new one. True for the same item with the mount not already running off. A mount that IS running off (a second press
/// while it dissolves) is not "out" any more: the press summons again, the old one going at once, as it always did. The item
/// types that send ServerDesummonMount on their second use never reach this; the ones whose use is the CastAbility (the mayor's
/// flying mount) send Summon_Mount every time (design/mount-classes.json, `activation_action`). Retail's own answer to a second
/// Summon_Mount for such an item is not in our sources (the flying capture's pkt 204 is undecoded).
inline bool mount_item_use_dismisses(const std::optional<uint64_t>& out_item_id, bool out_dissolving, uint64_t item_id) {
    return out_item_id && *out_item_id == item_id && !out_dissolving;
}

/// Whether the player's own mount may be got on (GameServer::ride_mount, whatever asked: an F, the 78 that follows a
/// summon, `!mountdrive`): nobody on it yet, and not put away. A dismissed mount runs off for 3.1 s with its ride input
/// still open, as retail's does, and the dissolve at the end of it lets the mount go; a rider seated in that window sat
/// on a mount the server no longer had, and no Dismount reached them until a relog (Discord bug R2-4). Retail's own answer
/// to a ride on a departing mount is in no capture, so refusing it is inferred; a crate mule's saddle bags already refuse
/// a departing mule (trading.inl, `use_saddle_bag`).
inline bool may_ride_own_mount(bool dissolving, bool ridden) {
    return !dissolving && !ridden;
}

}  // namespace aoc::net
