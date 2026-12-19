#pragma once
// UInteractableComponent property updates and UCharacterSecondaryInfo's
// ChannelingData for a hunting carcass's harvest (docs/gathering-wire.md
// "Hunting carcass"). Pure codec: no GameServer dependency, no I/O --
// every field is a parameter or a constant read off one of the six fixtures
// below.
//
// The two IC functions ride `append_dynamic_component_block`
// (component_block.h ~115) with `LootPileCodec::kInteractableComponentClassGuid`
// -- the same "bStablyNamed=0, class guid follows" shape LootPileCodec's own
// `interactable_component()` uses, confirmed by every IC fixture's own
// header bits (`bStablyNamed` 0, `bIsDestroy` 0, a class guid128, then
// `bActorIsOuter` 1). `channeling()` instead rides `append_component_block`
// (component_block.h ~91) -- `bStablyNamed=1`, no class guid -- the shape
// every `UCharacterSecondaryInfo.ChannelingData` fixture's own header bits
// show, with the real `server_id`/`randomizer` of the harvester pawn's own
// sub-object (actor+28) so the header comes out bit-exact against a captured
// connection instead of this server's own zero convention
// (`FoliageGatheringCodec::component`'s own doc comment makes the same
// point).
//
// `write_channel_start_fields`/`write_lock_fields` are the h3/h9 and lock
// bodies with their own header stripped off (no checksum bit, no
// terminator) -- GatherableActorCodec (protocol/emit/gatherable_actor_codec.h)
// reuses both under its own `append_component_block` (bStablyNamed=1, a
// gatherable node's own IC is a stably-named default subobject, not a
// dynamic one) and its own h14/h15 tail, docs/gathering-wire.md "The IC
// block, decoded". `channeling()` is reused there unchanged, no gathering-
// specific ChannelingData code exists.
//
// Fixtures (src/protocol/tools/):
//   captured_hunting_bear_ic_channel_start_pkt45(.meta.txt)
//   captured_hunting_bear_ic_lock_pkt938(.meta.txt)
//   captured_hunting_raven_ic_lock_pkt1011(.meta.txt)
//   captured_hunting_bear_channeling_start_pkt45(.meta.txt)
//   captured_hunting_bear_channeling_finish_pkt938(.meta.txt)
//   captured_hunting_raven_channeling_start_pkt134(.meta.txt)
// (captured_hunting_bear_ic_interactor_clear_pkt49 and
// captured_hunting_bear_ic_status_tick_pkt53 are reference only -- neither
// has its own function here.)
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/loot_pile_codec.h"
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>

namespace aoc::protocol::emit {

class InteractableChannelCodec {
public:
    // UInteractableComponent rep-layout handles this codec touches
    // (captured_hunting_bear_ic_channel_start_pkt45.meta.txt's own handle
    // table: h3 InputEffectStatuses, h9 PlayerGuidsActiveChanneling,
    // h10 CanInputActivate, h15 CurrentInputStates).
    static constexpr uint32_t kInputEffectStatusesHandle = 3;
    static constexpr uint32_t kPlayerGuidsActiveChannelingHandle = 9;
    static constexpr uint32_t kCanInputActivateHandle = 10;
    static constexpr uint32_t kCurrentInputStatesHandle = 15;
    // Both IC fixtures below declare a 4-element InputEffectStatuses array
    // (u16 ArrayNum 4, one element's leaves actually sent) --
    // captured_hunting_bear_ic_channel_start_pkt45.meta.txt:+9,
    // captured_hunting_bear_ic_lock_pkt938.meta.txt:+9.
    static constexpr uint16_t kInputEffectStatusesArrayNum = 4;

    // The InputEffectStatus word this server's own hunting harvest sends
    // (moved from game_server_gathering.inl -- a pure relocation, both call
    // sites now qualify with InteractableChannelCodec::). The top nibble is
    // a per-update counter, +1 each IC update a carcass ever sends
    // (captured_hunting_bear_ic_status_tick_pkt53.meta.txt:4-5: 0x0 at the
    // channel-start pkt45, 0x1 at pkt49, 0x2 at this tick, ...,
    // captured_hunting_bear_ic_lock_pkt938.meta.txt:44's 0xf8000004 is just
    // wherever that same counter had reached by the time retail's own
    // capture locked -- not a fixed lock value). The low field is the
    // status itself: 1 while channeling
    // (captured_hunting_bear_ic_interactor_clear_pkt49.meta.txt:39,
    // 0x18000001) and 4 at the lock (bear 0xf8000004, raven 0xd0000004 --
    // both metas). This server sends only two IC updates for a harvest, the
    // start and the lock, so the counter is 0 then 1: kHuntingIcStatus is
    // the start's own evidenced word, kHuntingIcLockStatus is counter+1
    // with the low field switched to 4. A gatherable node's own captured
    // wake-up open happens to send this same start word (pkt 46,
    // captured_gatherable_willow_wakeup_open_pkt46.meta.txt), but its
    // captured lock word differs (0xa0000004, a much higher counter --
    // docs/gathering-wire.md "The IC block, decoded") -- GatherableActorCodec
    // takes status as a parameter rather than sharing kHuntingIcLockStatus.
    static constexpr uint32_t kHuntingIcStatus = 0x08000001u;
    static constexpr uint32_t kHuntingIcClearStatus = 0x18000000u;
    static constexpr uint32_t kHuntingIcLockStatus = 0x18000004u;

    // EChannelingType::NONE (client type layout) -- resets
    // UCharacterSecondaryInfo.ChannelingData's reflected UPROPERTY shadow
    // buffer after FINISH_SUCCESS / FINISH_FAIL so a repeat harvest on the
    // same target actor is never dropped as identical by UE5 RepLayout (#652).
    static constexpr uint8_t kChannelingTypeNone = 0;

    // ChannelingData's Status, EChannelingStatus (GameSystemsPlugin_structs
    // .hpp:5160): NONE while the channel runs, FINISH_SUCCESS at a harvest's
    // end (every captured finish), FINISH_FAIL for one that ended without
    // its reward -- not seen on the wire, the enum's own value for it.
    static constexpr uint8_t kChannelingRunning = 0, kChannelingFinishSuccess = 1, kChannelingFinishFail = 2;

    // The IC's InputEffectStatuses[0] update that opens a harvest channel:
    // h1 InputEffectStatus (the status word), h2 bWasInteractedWith=1, h3
    // InteractingPlayer (the harvester pawn), then h9
    // PlayerGuidsActiveChanneling with one element (the channeler's own
    // FGuid). Bit-exact against reference wire vector
    // (695 bits) -- `ic_guid` carries that fixture's own
    // 436136/29/420754279.
    static BunchWriter ic_channel_start(const FIntrepidNetworkGUID& ic_guid,
                                        const FIntrepidNetworkGUID& interacting_pawn,
                                        const std::array<uint32_t, 4>& channeler_guid, uint32_t status);

    // h3 InputEffectStatuses[0] (status, bWasInteractedWith=1,
    // InteractingPlayer) + h9 PlayerGuidsActiveChanneling (one channeler) --
    // no checksum bit and no terminating end-of-stream SIP(0), so a caller
    // that writes more handles around this one (GatherableActorCodec::
    // ic_block's own h14/h15 tail, docs/gathering-wire.md "The IC block,
    // decoded") still ends with exactly one terminator. ic_channel_start
    // above is this plus that checksum bit and terminator, unchanged.
    static void write_channel_start_fields(BunchWriter& body, const FIntrepidNetworkGUID& interacting_pawn,
                                           const std::array<uint32_t, 4>& channeler_guid, uint32_t status);

    // The IC's harvest-end lock: h1 InputEffectStatus + h3 InteractingPlayer
    // (h2 bWasInteractedWith unchanged, not resent), h9
    // PlayerGuidsActiveChanneling emptied (ArrayNum 0), h10 CanInputActivate
    // with [0]=false, h15 CurrentInputStates[0..3].Current.InteractionState=0
    // -- every one of those last three a constant read off the fixture, not
    // a parameter, since neither captured lock ever varies them. Bit-exact
    // against reference wire vector (647 bits) and
    // reference wire vector (647 bits, same shape,
    // different guid/status/InteractingPlayer --
    // captured_hunting_raven_ic_lock_pkt1011.meta.txt: "Same shape as the
    // bear lock bit for bit except the IC guid, the status ... and
    // InteractingPlayer").
    static BunchWriter ic_lock(const FIntrepidNetworkGUID& ic_guid, const FIntrepidNetworkGUID& interacting_pawn,
                               uint32_t status);

    // h3 (status + InteractingPlayer, h2 bWasInteractedWith NOT resent) + h9
    // (emptied, ArrayNum 0) + h10 (CanInputActivate[0]=false) + h15
    // (CurrentInputStates, `current_input_states_handles` zeroed -- a
    // hunting carcass's lock is {1,5,9,13}, all four elements' Current; a
    // gatherable node's own lock is {1} alone, element 0's only --
    // docs/gathering-wire.md "The IC block, decoded"). No checksum bit and
    // no terminator, same reason as write_channel_start_fields above.
    static void write_lock_fields(BunchWriter& body, const FIntrepidNetworkGUID& interacting_pawn, uint32_t status,
                                  std::span<const uint32_t> current_input_states_handles);

    // Captured interactor-clear delta (reference wire vector,
    // 494 bits): h3 InputEffectStatuses[0] with `status` and InteractingPlayer = 0/0/0.
    static BunchWriter ic_interactor_clear(const FIntrepidNetworkGUID& ic_guid, uint32_t status);

    // Cancelled / interrupted harvest IC clear (#1104, #709): pkt49's h3
    // InteractingPlayer = 0/0/0 + `status` (kHuntingIcClearStatus = 0x18000000,
    // low status 0 = idle) plus h9 PlayerGuidsActiveChanneling emptied
    // (ArrayNum 0), leaving CanInputActivate and CurrentInputStates public so
    // the node or carcass offers [F] again immediately without closing the channel.
    // With `interacting_pawn` it is the end of a looter's channel on a player's
    // ashes (#1641): h3 the done word and the looter's pawn, h9 emptied, nothing
    // else -- bit-exact against reference wire vector.
    static BunchWriter ic_channel_clear(const FIntrepidNetworkGUID& ic_guid,
                                        uint32_t status = kHuntingIcClearStatus,
                                        const FIntrepidNetworkGUID& interacting_pawn = {0, 0, 0});
    static void write_channel_clear_fields(BunchWriter& body, uint32_t status = kHuntingIcClearStatus,
                                           const FIntrepidNetworkGUID& interacting_pawn = {0, 0, 0});

    // A channel tick: h3 InputEffectStatuses[0].InputEffectStatus alone (the
    // ashes channel's ~70 ms updates, reference wire vector,
    // 81 bits; the crate's CargoActorCodec::ic_status writes the same body).
    static BunchWriter ic_status(const FIntrepidNetworkGUID& ic_guid, uint32_t status);

    // UCharacterSecondaryInfo.ChannelingData, handle 26 (captured_hunting_
    // bear_channeling_start_pkt45.meta.txt's own handle table), the
    // harvester pawn's stably-named sub-object at actor+28. One custom-
    // NetSerialize struct: ChannelingTargetActor (guid128), Type u8 (always
    // 6 = INTERACTABLE_COMPONENT, the only value any capture shows), Status
    // u8, a zero InteractableComponentZoneID u16 (every capture shows 0),
    // then four optional slots -- each a 32-bit set flag and, only when set,
    // a clock double, a duration float, a tool item-definition id (int64) or
    // a tool item-instance FGuid, in that order
    // (captured_hunting_bear_channeling_start_pkt45.meta.txt's own "FChannelingData"
    // note). `component_guid`/`server_id`/`randomizer` are the sub-object's
    // own guid (actor+28 of the harvester pawn) -- passed through, not
    // defaulted to zero, so the header reproduces a captured connection's
    // bits exactly (component_block.h's own doc comment on
    // `append_component_block`). Bit-exact against
    // reference wire vector (740 bits, all four
    // slots set), reference wire vector (452
    // bits, all four slots unset) and reference wire vector
    // (740 bits, cross-check).
    static BunchWriter channeling(uint64_t component_guid, uint32_t server_id, uint32_t randomizer,
                                  const FIntrepidNetworkGUID& target_actor, uint8_t status,
                                  std::optional<double> clock_seconds = std::nullopt,
                                  std::optional<float> duration_seconds = std::nullopt,
                                  std::optional<int64_t> tool_item_id = std::nullopt,
                                  std::optional<std::array<uint32_t, 4>> tool_instance_guid = std::nullopt);

    // Resets UCharacterSecondaryInfo.ChannelingData to {target=0/0/0,
    // Type=EChannelingType::NONE(0), Status=0, ZoneID=0} with all four optional
    // slots unset (#652). TCppStructOps<FChannelingData> has HasIdentical=false,
    // so UE5 compares only the 4 reflected UPROPERTYs; clearing Type to 0 after
    // FINISH_SUCCESS/FINISH_FAIL guarantees the next start triggers OnRep.
    static BunchWriter channeling_clear(uint64_t component_guid, uint32_t server_id, uint32_t randomizer);

private:
    // EChannelingType, client type layout; 6 =
    // INTERACTABLE_COMPONENT (structs.hpp:4011), the only value evidenced.
    // FChannelingData itself is at structs.hpp:20394.
    static constexpr uint8_t kInteractableComponentChannelType = 6;
    // UCharacterSecondaryInfo.ChannelingData
    // (client type layout), read from the count at
    // h21 rather than the client's own RepLayout
    // (captured_hunting_bear_channeling_start_pkt45.meta.txt's own handle
    // table note).
    static constexpr uint32_t kChannelingDataHandle = 26;

    static BunchWriter wrap(const BunchWriter& body, const FIntrepidNetworkGUID& ic_guid);

    template <typename T, typename WriteValue>
    static void write_slot(BunchWriter& out, const std::optional<T>& value, WriteValue write_value) {
        out.write_uint32(value.has_value() ? 1u : 0u);
        if (value) write_value(out, *value);
    }
    static void write_double(BunchWriter& out, double value) { out.write_uint64(std::bit_cast<uint64_t>(value)); }
    static void write_float(BunchWriter& out, float value) { out.write_uint32(std::bit_cast<uint32_t>(value)); }
    static void write_guid(BunchWriter& out, const std::array<uint32_t, 4>& guid) {
        for (const auto part : guid) out.write_uint32(part);
    }
};
}
