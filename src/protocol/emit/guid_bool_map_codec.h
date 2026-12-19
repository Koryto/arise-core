#pragma once
// The custom-delta fast map that keeps the client's F prompt from falling
// back to its local visibility check: `TMap<int64, FGuidToBoolWrapper>`, one
// changed item, its own value a nested GUID-to-bool map. Two fields carry it
// on `UInteractableComponent` -- 9 `InteractVisibleStateMap` and 10
// `InteractGameplayStateMap` (client type layout) --
// and both the mount and the shrine send this same shape, so one writer.
//
// Bit for bit against retail's own bytes (movement_mounts pkt 1025 bits
// 1120-1994, `tools/decode_mount_opens.py --bytes`, pinned in
// `test_mount_open.cpp`; the shrine tails, `test_emberspring_emitter.cpp`'s
// `kWildport15Tail`, off pcaps/pcap_zip_all.zip capture 15 frames 3131+3132):
//
//   [SerializeInt(field, kFieldMax)][SIP payload_bits]
//   [1][u32 ArrayKey][u32 Base=0][u32 NumDeleted=0][u32 NumChanged=1]
//   [u32 ReplicationID=1][i64 key][u32 count]
//   count x [4 x u32 GUID][u32 bool=1]
//
// `field` is written with `SerializeInt(value, kFieldMax)`, not `SIP`:
// retail's own 9 reads as the four bits 1,0,0,1 and 10 as 0,1,0,1 (LSB
// first), which is `write_serialize_int`'s shape, not `write_sip`'s, for any
// max from 11 to 25 -- the max itself is `kFieldMax`'s own comment, below.
// The leading 1 bit before ArrayKey is constant in every instance decoded;
// sibling custom-delta codecs write the same position 1 for "delta struct
// support" and 0 for the legacy FastArray path they use instead
// (`callout_codec.h:24-26`; `skill_replication_codec.h`,
// `held_items_replication_codec.h` and others write 0). Setting it to 0
// here would tell the client to read this map as a legacy FastArray, which
// it is not.
//
// Every guid->true entry the mount and the shrine send carries exactly one
// item, so `NumChanged` is fixed at 1 here. `array_key` and `replication_id`
// are parameters only so a test can rebuild retail's own bytes: capture 15
// f3132's own tail is ArrayKey 296, ReplicationID 3 -- its own fast array's
// third add that session, not a wire-format constant (pcaps/pcap_zip_all.zip
// capture 15, decoded in `kWildport15Tail` above) -- where every one of
// retail's six mount opens is ArrayKey 2, ReplicationID 1. Live opens, mount
// and shrine alike, use `kLiveArrayKey` and the default ReplicationID of 1:
// the first and only item this server's own single-entry map ever sends.
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"

#include <array>
#include <cstdint>
#include <vector>

namespace aoc::protocol::emit {

class GuidBoolMapCodec {
public:
    // `UInteractableComponent`'s own two fast-map fields -- the same class
    // both a mount's rider zone and an Emberspring's shrine zone are leaves
    // of, so one field pair for both (client type layout:
    // 37951-37968; protocol/emit/mount_link_codec.h, net/emitters/
    // emberspring_emitter.cpp).
    static constexpr uint32_t kInteractVisibleStateMap = 9, kInteractGameplayStateMap = 10;

    // The class net cache maximum `field` is written against
    // (`SerializeInt(field, kFieldMax)`, the shape every sibling codec's own
    // `kFieldMax` names, e.g. `skill_replication_codec.h`): the SDK's own
    // count, base class first. `UActorComponent` has 2 Net properties
    // (bReplicates, bIsActive; client type layout); `UInteractableComponent`
    // adds no properties and 0 Net ones through `UIntrepidRepKeyComponent`,
    // then has 13 of its own (client type layout,
    // which also puts the two fast maps at index 9 and 10 there) and 4 Net
    // RPCs (client type layout,
    // GameSystemsPlugin_functions.cpp:100371-100499, of the 5 functions
    // declared there DisableInteraction alone is not `Net`). 2 + 13 + 4 = 19.
    static constexpr uint32_t kFieldMax = 19;

    // `ArrayReplicationKey` on a fresh send of either map: retail's own
    // captures carry other values (651, 296 -- what a shrine's own session
    // had counted up to), which the tests rebuild directly; this server's
    // own live opens, mount and shrine alike, start the count here.
    static constexpr uint32_t kLiveArrayKey = 2;

    static BunchWriter write_guid_bool_map(uint32_t field, uint32_t array_key, int64_t key,
                                           const std::vector<std::array<uint32_t, 4>>& guids,
                                           uint32_t replication_id = 1);

    // Both fields together, the shape every live sender wants: a mount's
    // rider zone and a shrine's own zone alike append
    // `InteractVisibleStateMap` then `InteractGameplayStateMap`, same key,
    // same GUIDs, same ArrayKey and the default ReplicationID of 1
    // (`MountLinkCodec::rider_interaction`, `EmberspringEmitter::
    // interactable_state`).
    static void append_guid_bool_maps(BunchWriter& out, int64_t key,
                                      const std::vector<std::array<uint32_t, 4>>& guids,
                                      uint32_t array_key = kLiveArrayKey);
};

}  // namespace aoc::protocol::emit
