#pragma once
// A use the server started by itself -- a `!cast` press (net/cast_command.h)
// -- animated the way retail animates one.
//
// The client plays a montage only from a `ReplicatedActiveAbilities` item
// (protocol notes,
// "A use the server starts itself"): no RPC starts an ability animation. For a use it
// predicted, it already plays its own and the server's item only confirms
// it. A use the server pressed was never predicted, so the item has to carry
// the whole animation, and ours carried none: `Montage` null (the client
// returns at protocol-ref and reads nothing else) and
// `bBranchPredictedOnAutonomous` 1 (the owner's client skips the montage
// block, protocol-ref). On screen `!cast` was instant.
//
// Retail's server-driven items settle the shape:
//   * `Economy_FishingCast` ("aoc action fishing catch reference trace"), seven
//     updates the client never asked for, carry the montage and the flag 0;
//   * `Summon_Mount` ("aoc_tank_mounts_20260203_165420.pcap", t=23.803 and
//     25.348) ends by re-sending the same item with `AnimationCounter` + 1
//     and `Montage` null -- not a deletion, and never `ClientEndAbility`,
//     which names a client prediction this use does not have.
//
// This component owns those two items and the uses still waiting for their
// end. The server sends them (`GameServer::confirm_ability`, `end_ability`).
#include "protocol/emit/active_ability_codec.h"

#include <cstdint>
#include <map>
#include <optional>

namespace aoc::net {

class ServerCasts {
public:
    /// The start item: the use's confirmation with its step's montage, the
    /// flag 0, position 0 and no jump.
    static protocol::emit::ActiveAbility started(protocol::emit::ActiveAbility confirmation,
                                                 const protocol::emit::ObjectReference& montage);

    /// The end item: the last one sent for the use, `Montage` null, on the
    /// next counter; everything else unchanged.
    static protocol::emit::ActiveAbility ended(protocol::emit::ActiveAbility last, int32_t counter);

    /// A server-made use's start went out as item `item_id`.
    void remember(uint64_t ability_id, uint32_t item_id, const protocol::emit::ActiveAbility& sent);

    struct Ending {
        uint32_t item_id = 0;
        protocol::emit::ActiveAbility last;
    };
    /// Takes the ability's server-made use out, if one is running.
    std::optional<Ending> take(uint64_t ability_id);

    /// Whether `ability_id` currently has a server-made use tracked for null-montage end.
    bool has(uint64_t ability_id) const { return running_.count(ability_id) != 0; }

    void clear() { running_.clear(); }

private:
    std::map<uint64_t, Ending> running_;
};

}  // namespace aoc::net
