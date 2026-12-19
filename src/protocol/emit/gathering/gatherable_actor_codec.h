#pragma once
// AGatherableActor opens and property updates: a standalone resource node
// (tree, ore vein, ...) that replicates on its own actor channel instead of
// a FoliageData 945 (docs/gathering-wire.md "Actor-Pfad (GatherableActor)",
// "The IC block, decoded"). Pure codec: no GameServer dependency, no I/O --
// every field is a parameter or a constant read off one of the fixtures
// below.
//
// The actor block, SerializeNewActor and the export section follow the same
// shared building blocks LootPileCodec/FoliageStateIfaCodec already use
// (component_block.h's `new_actor`/`append_component_block`,
// ActorMovementCodec for h7). The IC block itself is `append_component_block`
// (bStablyNamed=1, no class guid) -- unlike a hunting carcass's IC, which is
// a dynamically-created subobject (`append_dynamic_component_block`); a
// gatherable node's IC is the CDO's own default subobject
// (client type layout), exported once by path
// (`exports()`) and referenced by guid alone after that. Its h3/h9 (an
// active channeling session) and lock bodies ride
// InteractableChannelCodec::write_channel_start_fields/write_lock_fields,
// split out of that codec's own hunting-carcass functions for exactly this
// reuse; h14/h15 (InteractionInputData/CurrentInputStates) are new here, no
// hunting carcass ever sends them. UCharacterSecondaryInfo.ChannelingData
// needs no code of its own at all: InteractableChannelCodec::channeling,
// target = the node, reproduces both the willow's own start and finish
// fixtures unchanged.
//
// A growing plant (a freehold's planted tree or crop, docs/freeholds.md
// "Planting") is the same open with two differences: the archetype is the
// native APlaceableGatherableActor (kPlaceableCdoObjectId) and the actor
// block carries FoliageState (h29) after bGathered -- `GatherableActorFields::
// foliage_state`, `foliage_update`. NO protocol observations of this class exists:
// its CDO id is this server's pick, and the shape is the one the freeholds
// probe of 2026-10-15 sent to a real client, which drew the plant, stepped it
// through states 1 to 3 on h29 updates and offered nothing to press
// (docs/freeholds.md:851-854, "The native plant draws and grows, and offers
// nothing to press"). Those bits can be checked for structure, never against
// retail bytes.
//
// Fixtures (src/protocol/tools/):
//   captured_gatherable_idle_open_pkt358(.meta.txt) -- exports() + the idle
//     IC shape (a rividium-def node, captured incidentally in the willow
//     session -- its role here is the shape, not the species)
//   captured_gatherable_willow_wakeup_open_pkt46(.meta.txt) -- open_payload
//     with_exports=false + the wake-up IC shape
//   captured_gatherable_willow_gathered_lock_pkt904(.meta.txt) --
//     gathered_update
//   captured_gatherable_willow_close_pkt911(.meta.txt) -- the Dormancy
//     close (test_channel_close.cpp)
//   captured_gatherable_rividium_open_pkt51(.meta.txt) -- actor_block's
//     optional h7, absent here
//   captured_gatherable_willow_channeling_start_pkt46,
//   captured_gatherable_willow_channeling_finish_pkt904 --
//     InteractableChannelCodec::channeling, unchanged
// (captured_gatherable_willow_wakeup_open_pkt46 doubles as the h7-present
// case; the two channeling fixtures have no function of their own here --
// see test_interactable_channel_codec.cpp.)
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/interactable_channel_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

// An already-active channeling session on the node's IC, resent in full
// when a dormant channel wakes -- InteractableChannelCodec::
// write_channel_start_fields's own three parameters
// (captured_gatherable_willow_wakeup_open_pkt46.meta.txt).
struct GatherableWakeChanneling {
    FIntrepidNetworkGUID interacting_pawn;
    std::array<uint32_t, 4> channeler_guid{};
    uint32_t status = 0;
};

// Everything one AGatherableActor open/reopen needs beyond the per-connection
// GUIDs. `h1`/`h7`/`h20`/`gatherable_guid` are this node's own identity;
// `interaction_def_id` and `wake_channeling` are the IC's.
struct GatherableActorFields {
    FIntrepidNetworkGUID actor;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    // FRotator::SerializeCompressedShort, pitch/yaw/roll -- every evidenced
    // open sends one (component_block.h's own `new_actor`).
    std::optional<std::array<double, 3>> rotation_pyr_deg;
    uint32_t auth_server_id = 0;               // h1 AuthServerIDReplicated
    // h7 ReplicatedMovement: present for willow/halcyonite, absent (not
    // zeroed) for oak/snowdrop/limestone/rividium -- a species property, not
    // a per-open choice (docs/gathering-wire.md "The IC block, decoded").
    std::optional<ActorMovement> movement;
    uint64_t def_guid = 0;                      // h20 GatherableActorDef.Guid
    std::array<uint32_t, 4> gatherable_guid{};  // h23-26 GatherableGuid A-D
    uint64_t interaction_def_id = 0;            // IC h14 inner h6, the "PID"
    std::optional<GatherableWakeChanneling> wake_channeling;  // IC h3/h9
    // Respawn-only, UNVERIFIED (docs/gathering-wire.md "Actor-Pfad
    // (GatherableActor), stage 1"): prepends the IC's own h3
    // InteractingPlayer clear + h10 CanInputActivate[0]=true ahead of the
    // idle h14/h15 tail, undoing what the finish lock's own
    // write_lock_fields left set and never itself resends. Set only by
    // `respawn_update` below, never by a caller directly; mutually
    // exclusive with `wake_channeling` in practice (nothing sets both).
    bool respawn_clear = false;
    // A growing plant (docs/freeholds.md "Planting"). Set: the open is the
    // native APlaceableGatherableActor's -- `placeable_archetype_export()` and
    // kPlaceableCdoObjectId in place of Default__GatherableActor's -- and its
    // actor block writes bGathered = 0 and then FoliageState (h29). It is an
    // EFoliageState, 0 Infancy .. 3 Empty (client type layout
    // client type layout); `actor_block` throws std::invalid_argument
    // for a larger one. Unset, as for every world node and for a full-grown
    // plant: the AGatherableActor open of every fixture, bit for bit.
    std::optional<uint8_t> foliage_state;
};

class GatherableActorCodec {
public:
    // Default__GatherableActor, the native CDO every capture's own open
    // uses as its archetype -- not a Blueprint (docs/gathering-wire.md
    // "Actor-Pfad (GatherableActor)"; client type layout).
    static constexpr uint64_t kCdoObjectId = 0xc3e8ee6168429c0dULL;  // 14116795134121253901

    // UInteractableComponent's own checksum, the SAME class
    // LootPileCodec::interactable_component_export() exports
    // (loot_pile_codec.h:121, checksum 0x8163c481) -- not called directly:
    // that helper builds a class-style export (guid = the class, outer =
    // the GameSystemsPlugin package), while a gatherable node's own IC
    // export is an instance-style default-subobject export (guid = actor+2,
    // outer = the actor itself, bare) -- captured_gatherable_idle_open_pkt358
    // .meta.txt's own decode, not the shape the stage-1 plan assumed.
    static constexpr uint32_t kInteractableComponentChecksum = 2170799233u;  // 0x8163c481

    // Default__GatherableActor's own export: the CDO's path under the
    // GameSystemsPlugin package, the package referenced by guid alone -- the
    // same shape LootPileCodec exports Default__LootPile in
    // (LootPileCodec::class_export_entry). Retail's replay carries it
    // (`tools/decode_actor_open.py --channel 129 --start 332` on
    // fixtures/reference trace: guid 14116795134121253901, checksum
    // 417180987, outer 158953490572197689 with no path). The willow
    // captures' pkt 358 omits it only because that connection had already
    // been sent it; ours never has, and without it the client logs
    // "SerializeNewActor failed to find/spawn actor" (live 2026-09-25).
    static constexpr uint32_t kCdoChecksum = 417180987u;
    static constexpr uint64_t kGameSystemsPluginObjectId = 158953490572197689ULL;
    static ExportEntry archetype_export();

    // Default__PlaceableGatherableActor, the archetype of a growing plant's
    // open in place of kCdoObjectId: APlaceableGatherableActor of
    // GameSystemsPlugin (client type layout
    // 2498), whose default object has the SceneComponent, InteractableComponent
    // and StaticAudioComponent subobjects (client type layout
    // 46463-46466). The id is this server's pick, NOT a capture's: the static,
    // stably named objects of a restart are given odd ids by the server
    // (docs/client-restart-live.md:131), and this one is named by no source
    // file of this repository, so it cannot be a GUID the client already holds
    // for another object. No protocol observations of the class exists.
    static constexpr uint64_t kPlaceableCdoObjectId = 0x6E5A1D3B7C9F2E41ULL;
    // Its export: the CDO's path under the GameSystemsPlugin package, the
    // package referenced by guid alone -- built as archetype_export builds
    // Default__GatherableActor's, but with NO checksum (ExportEntry::asset
    // with checksum 0 sets no checksum flag, package_map_exporter.h:71-84):
    // the client compares only a non-zero cached one (protocol notes
    // client_routine.txt:453-465) and a wrong non-zero value raises failure 10
    // (:491-492), INFERRED to be a disconnect. It is the export the probe of
    // 2026-10-15 sent (`cdo=0x6e5a1d3b7c9f2e41 checksum=none`,
    // docs/freeholds.md:851-854), which a real client took.
    static ExportEntry placeable_archetype_export();

    static constexpr uint32_t kAuthServerIdHandle = 1;
    static constexpr uint32_t kDefGuidHandle = 20;
    static constexpr uint32_t kGatherableGuidHandle = 23;  // .. 26, A-D
    static constexpr uint32_t kGatheredHandle = 27;        // client type layout
    static constexpr uint32_t kInteractionInputDataHandle = 14;
    static constexpr uint32_t kCurrentInputStatesHandle = 15;
    // APlaceableGatherableActor::FoliageState: h29, the first handle after
    // AGatherableActor's own -- 1, 7, 8, 16, 20, 23-26 and bGathered 27 were
    // captured (docs/gathering-wire.md:1040-1048) and bSuppressed is 28. Counted
    // by the freeholds probe with design generator on the
    // client's class records (method: docs/replayout-handle-derivation.md); the
    // class record puts FoliageState at 0x9A0 and FootprintBounds, never sent
    // here, behind it (client type layout). A real client
    // took it: it drew the plant and stepped it through states 1 to 3
    // (docs/freeholds.md:851-854).
    static constexpr uint32_t kFoliageStateHandle = 29;
    // EFoliageState: Infancy 0, Juvenile 1, Adult 2, Empty 3
    // (client type layout), 3 bits wide -- an
    // enum's width is CeilLogTwo(MAX + 1), MAX being 4 here
    // (docs/caravans-rpcs.md:249-250), the same width the 945's FoliageState
    // has (docs/gathering-wire.md:42).
    static constexpr uint32_t kFoliageStateBits = 3;
    static constexpr uint8_t kFoliageStateMax = 3;
    // EMountedInteractionMode::Dismount (client type layout)
    // -- the only value any capture's own IC h14 shows, gathering or loot
    // pile alike (loot_pile_codec.h's own interactable_component()).
    static constexpr uint32_t kMountedInteractionMode = 2;
    // EInteractionPointPermissionStates::PublicInteraction
    // (client type layout).
    static constexpr uint32_t kInteractionStatePublicInteraction = 1;
    // h15's own inner handles for the idle/wake-up shape: element 0's
    // Current AND Cached (1, 3), elements 1-3's Current only (5, 9, 13) --
    // reference wire vector's own IC block.
    static constexpr std::array<uint32_t, 5> kPublicInteractionHandles{1u, 3u, 5u, 9u, 13u};

    // The export section a connection's first-ever sight of this actor
    // instance needs: the IC's own default-subobject export alone -- no
    // capture shows the archetype class re-exported here (already known to
    // the connection by the time a second node's channel opens). Bit-exact
    // against reference wire vector [0,545).
    static std::vector<ExportEntry> exports(const FIntrepidNetworkGUID& actor);

    // h1, optional h7, h8 (RemoteRole, always SimulatedProxy), h16 (Role,
    // always Authority), h20, h23-26 -- the shape every evidenced open
    // shares. h27 (bGathered) is NOT written here by default: every capture
    // that sends it sends it alone, in its own minimal block (gathered_update
    // below), never combined with these -- a deviation from the stage-1
    // plan's own "actor_block: ..., optional h27", which listed it before
    // the fixture was decoded (docs/gathering-wire.md "The IC block,
    // decoded"). Bit-exact against reference wire vector
    // [1085,1508), reference wire vector
    // [508,915) and reference wire vector [540,843)
    // (no h7) -- none of which ever pass `explicit_not_gathered`.
    //
    // `explicit_not_gathered`: opt-in, UNVERIFIED, never set by any of the
    // fixtures above -- an explicit h27=0 so a channel this connection has
    // ever seen h27=1 on cannot keep reading gathered off a fresh open that
    // otherwise never touches the property again (item 4, docs/gathering-
    // wire.md "Actor-Pfad (GatherableActor), stage 1").
    //
    // `f.foliage_state` set (a growing plant, the placeable class): h27 is
    // written 0 whatever `explicit_not_gathered` says and h29 FoliageState
    // follows it, in 3 bits -- the block the probe of 2026-10-15 sent and a
    // real client took (docs/freeholds.md:851-854). Throws
    // std::invalid_argument for a state above kFoliageStateMax.
    static BunchWriter actor_block(const GatherableActorFields& f, bool explicit_not_gathered = false);

    // UInteractableComponent, the CDO's own default subobject at actor+2,
    // stably-named (component_block.h's append_component_block -- no class
    // guid, unlike a hunting carcass's dynamic IC). `f.wake_channeling` and
    // `f.respawn_clear` both unset writes the idle shape (h14/h15 alone, 216
    // bits, bit-exact against reference wire vector
    // [1655,1871)); `wake_channeling` set, the wake-up shape (h3/h9 first,
    // an active channeling session already in progress, then the same
    // h14/h15 tail -- 625 bits, bit-exact against
    // reference wire vector [1062,1687) and
    // reference wire vector [990,1615)); `respawn_clear`
    // set (UNVERIFIED, respawn_update only), the un-lock shape (h3 clear +
    // h10 ahead of the same h14/h15 tail, `write_respawn_clear_fields`
    // below).
    static BunchWriter ic_block(const GatherableActorFields& f);

    // The whole open: optionally the IC's own export (with_exports=true for
    // a connection's first-ever sight of this actor instance --
    // reference wire vector), SerializeNewActor, the
    // actor block, then the IC block. A dormant channel's wake-up reopen is
    // with_exports=false (reference wire vector,
    // reference wire vector) -- no separate
    // "reopen_payload", unlike LootPileCodec: every gatherable open already
    // carries SerializeNewActor regardless of with_exports, so one function
    // with the bool covers both.
    // `with_archetype` puts archetype_export() ahead of the IC's export,
    // for a connection that has not been sent Default__GatherableActor yet
    // (the server always passes it; pkt 358's own bytes are without it).
    // A `f.foliage_state` open exports `placeable_archetype_export()` instead
    // and addresses kPlaceableCdoObjectId, not kCdoObjectId.
    // `explicit_not_gathered` forwards to `actor_block` above -- opt-in,
    // default false so every fixture-checked call site below is unaffected.
    static size_t open_payload(const GatherableActorFields& f, BunchWriter& out, size_t* exports_end_bit = nullptr,
                               bool with_exports = false, bool with_archetype = false,
                               bool explicit_not_gathered = false);

    // The still-open wake: a second field-78 while this connection's own
    // view of the node is not dormant must not close the channel and reopen
    // it (item 1, docs/gathering-wire.md "78 -> try_interact";
    // population_channels.h:42-63 -- a lost close frees the client's own
    // queued reopen) -- just the IC's h3/h9, the exact fields a dormant
    // view's own wake-up reopen carries (`ic_block`'s `wake_channeling`
    // branch), sent as a plain reliable update instead of a channel open.
    // Built like `gathered_update` below's own IC part: no actor delta, no
    // export section, no h14/h15 tail, nothing else touched. No fixture of
    // its own -- the h3/h9 span is `InteractableChannelCodec::
    // write_channel_start_fields`, already bit-exact against
    // reference wire vector [1062,~1472) via
    // `ic_block`'s own wake-up shape (test_gatherable_actor_codec.cpp).
    static size_t wake_update(const FIntrepidNetworkGUID& actor, const FIntrepidNetworkGUID& interacting_pawn,
                              const std::array<uint32_t, 4>& channeler_guid, uint32_t status, BunchWriter& out);

    // In-place IC clear when a harvest is interrupted or abandoned (#1104, #709):
    // clears InputEffectStatuses[0] ({status, InteractingPlayer=0/0/0}) and
    // empties PlayerGuidsActiveChanneling on the stably-named IC subobject at
    // actor+2 without closing or reopening the actor channel.
    static size_t abandon_update(const FIntrepidNetworkGUID& actor, uint32_t status, BunchWriter& out);

    // The finish-gathering delta: the node's own bGathered=1 (a standalone
    // 18-bit actor block -- no other handle resent) and the IC's own lock
    // (status + InteractingPlayer, the channeler list emptied,
    // CanInputActivate[0]=false, CurrentInputStates[0].Current=Busy ONLY --
    // InteractableChannelCodec::write_lock_fields with h15 handle {1} alone,
    // the one shape difference from a hunting carcass's own four-handle
    // lock). Bit-exact against
    // reference wire vector (509 bits: [0,28)
    // the actor delta, [28,509) the IC lock).
    static size_t gathered_update(const FIntrepidNetworkGUID& actor, const FIntrepidNetworkGUID& interacting_pawn,
                                  uint32_t status, BunchWriter& out);

    // The respawn reopen -- UNVERIFIED: no capture in the corpus runs a
    // GatherableActor session long enough to show its own respawn, so this
    // is this server's own best-effort construction, not a retail-evidenced
    // shape (docs/gathering-wire.md "Actor-Pfad (GatherableActor), stage
    // 1"). It combines already-evidenced pieces rather than inventing new
    // ones: the same standalone 18-bit actor delta `gathered_update` above
    // writes, with the bit flipped to 0 (bGathered false); then the IC's own
    // h3 InteractingPlayer clear + h10 CanInputActivate[0]=true, undoing
    // what the finish lock's own `write_lock_fields` left set and never
    // itself resends (item 5); then the same idle h14/h15 tail (`ic_block`
    // with `f.respawn_clear` set -- the same shape a fresh idle open's own
    // IC carries, "The IC block, decoded", just with the h3/h10 clear ahead
    // of it instead of nothing).
    static size_t respawn_update(const GatherableActorFields& f, BunchWriter& out);

    // The growing plant's FoliageState alone, for a view that has the node
    // open: a standalone actor block -- the checksum flag, h29, the state in 3
    // bits, the end of the stream -- 30 bits wrapped, the size the probe's
    // `plant state 1`, `2` and `3` logged, which a real client showed as the
    // plant growing (docs/freeholds.md:851-854). Wrapped as gathered_update
    // wraps its actor delta (`wrap_actor_block`). Throws
    // std::invalid_argument for a state above kFoliageStateMax. NO RETAIL
    // CAPTURE of the class exists: structure-checked, not byte-checked.
    static size_t foliage_update(uint8_t state, BunchWriter& out);

private:
    // UNVERIFIED (docs/gathering-wire.md "Actor-Pfad (GatherableActor),
    // stage 1", item 5): no gatherable-node capture ever shows a node's own
    // post-respawn IC, so this status word is borrowed rather than
    // evidenced for this use -- the hunting bear carcass's own mid-session
    // InteractingPlayer clear
    // (captured_hunting_bear_ic_interactor_clear_pkt49.meta.txt:39,
    // 0x18000001: one counter tick above InteractableChannelCodec::
    // kHuntingIcStatus's 0, low field still 1/"channeling" -- no capture
    // ever shows a true idle 0), taken verbatim as the closest evidenced
    // "not locked" shape.
    static constexpr uint32_t kRespawnIcClearStatus = 0x18000001u;

    // h3 InputEffectStatuses[0] cleared (InteractingPlayer null guid128
    // 0/0/0, the same value pkt49 sends; h2 bWasInteractedWith not resent,
    // the same omission `InteractableChannelCodec::write_lock_fields`
    // makes) + h10 CanInputActivate[0]=true (ArrayNum 4, inner handle 1
    // alone -- the same shape `write_lock_fields` writes for [0]=false,
    // just the bit flipped: no capture shows a genuine un-lock, only the
    // lock itself). No checksum bit and no terminator: `ic_block` writes
    // both around this, the same convention `InteractableChannelCodec::
    // write_channel_start_fields`/`write_lock_fields` follow.
    static void write_respawn_clear_fields(BunchWriter& body);

    // The IC's own guid: actor+2, same ServerId/Randomizer as the actor --
    // confirmed on every fixture (idle-open, wake-up-open and rividium
    // alike).
    static FIntrepidNetworkGUID ic_guid(const FIntrepidNetworkGUID& actor) {
        return FIntrepidNetworkGUID{actor.ObjectId + 2, actor.ServerId, actor.Randomizer};
    }

    static BunchWriter wrap_actor_block(const BunchWriter& body);
};

}  // namespace aoc::protocol::emit
