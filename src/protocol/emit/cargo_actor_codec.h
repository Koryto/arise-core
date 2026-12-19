#pragma once
// ============================================================================
//  protocol/emit/cargo_actor_codec.h
//
//  A crate on the ground: retail's AAoCCargoActor (native class
//  Default__AoCCargoActor), what a player's General_DropCrate leaves at their
//  feet and what "pick up" takes back onto the back (docs/trading.md 4.8,
//  "M5 as built"). Every block below is decoded to the last bit in
//  design generator (cargo_blocks.py, crate_movement.py) and held
//  bit for bit against its fixtures by test_cargo_actor_codec:
//
//    drop_commodity_crate_b pkt177  CoA's drop: the whole open, class exported
//    drop_crate pkt115              Lance's drop: the whole open, class known
//    killed_other_players_caravan pkt391  a caravan's crate: no Instigator
//    drop_crate pkt126, drop_commodity_crate_b pkt184  CrateMovement's state
//    pickup_crate pkt165-228, pickup_commodity_crate_b pkt101-169  the pick-up
//
//  The open (net/emitters/cargo_actor_emitter.h frames it):
//    exports    Default__AoCCargoActor (0x1bc58bd4f3464f85, checksum
//               3959256998) under /Script/GameSystemsPlugin by GUID alone,
//               then the five stably named components under the actor:
//               LootComp +6, LootStorage +4, InteractableComponent +8,
//               Stats +2 (retail's own layout, 805944 -> 805946..805952) and
//               CrateMovement, whose id is retail's hash
//               0x10f1ed41ca1b6322 ^ (actor << 1) (all four captures).
//    actor      [0][SIP1 u32 0][SIP8 3b 1][SIP16 3b 4][SIP18 Instigator]
//               [SIP19 u64 CargoRecord][SIP21 FItemInstance][SIP22..25 the
//               components][SIP26..29 CharacterGuid][SIP0] -- bCracked (20)
//               is never sent at its default; a caravan's crate has no h18.
//    CrateMovement  [0][SIP2][1 bIsActive][SIP0], 18 bits; its FCrateState
//               (h3 Location as FVector_NetQuantize, h4 Rotation, h5
//               bSettled) follows in a bunch of its own once the crate has
//               landed (pkt126, pkt184).
//    Stats      no rep layout: StatRepInt32EveryoneProxy (field 6) key 3
//               against 0, one item {2: MoveSpeedMult 0}, 278 bits.
//    LootStorage  no rep layout, nothing.
//    LootComp   [0][SIP11 ServerLootContainer = LootStorage][SIP0], 145 bits.
//    IC         [0][SIP5 ICD_CargoActor][SIP14 the two inputs, icon,
//               PID, channel montage, FailMessage, input 1's
//               bIsFlaggingAction][SIP15 Public x4][SIP0], then
//               InteractVisibleStateMap and InteractGameplayStateMap keyed by
//               input (0 pick up, 1 break open) -- no h3, as every open.
//
//  The pick-up, on the crate's IC and the picker's pawn (UCharacterSecondary-
//  Info, "InteractInfo", ChannelingData h26), in retail's order:
//    ChannelingData {the crate actor, type 6, status 0, zone 0}   pkt165
//    IC h3 [0] {Status 0x10000001, bWasInteractedWith} h9 [picker] pkt167
//    IC h3 [0] Status every ~67 ms: 0x20000001 ... 0xf0000001     pkt172-223
//    236 Add slot 53 "Acquired", ChannelingData status 1          pkt225-226
//    IC h3 [0] {Status 0x..000004, InteractingPlayer the pawn}, h9 empty,
//       h10 [0] false, the visible map's pick-up item false        pkt228
//    the channel closed, reason 0 Destroyed                      pkt232
//  The status word counts the component's updates in its top five bits, two
//  a time and at most 31 (0x08000000 each): Lance's fifteen ticks end on
//  30 and lock at 31 (0xf8000004), CoA's fourteen end on 28 and lock at 30
//  (0xf0000004). The low nibble is the state: 1 channeling, 4 done.
//
//  The break-open (input 1, docs/trading.md "Breaking a crate open with a
//  crowbar"; Lance's "Player OPEN Crate crowbar" L-pkt152-1026, CoA's
//  "aoc inventory CROWBAR item Commodity CRATE" C-pkt41-1152) is the same
//  channel on the IC's element 1 and the pawn's ChannelingData with ZoneID 1:
//    ChannelingData {the crate actor, type 6, status 0, zone 1}  L159 C51
//    IC h3 [1] {Status 0x10000001, bWasInteractedWith} h9 [breaker] L161 C53
//    IC h3 [1] Status every ~67 ms for 10 s, the count WRAPPING past
//       0xf0000001 to 0x00000001 (149 ticks)          L167-829 C57-847
//    224 the crate's LootStorage empty, 240 the Add, 224 with it L832-835
//    the pawn: Alignments (Combatant), ChannelingData status 1     L837 C855
//    the actor h20 bCracked, LootComp h9 TopRarity 0, IC `ic_cracked`
//                                                                 L839 C858
//    797 / 241 / 236, then LootComp TopRarity 7 and `ic_emptied`  L952-958
//    the channel closed, reason 0 Destroyed                       L1026 C1152
// ============================================================================
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/item_storage_codec.h"
#include "protocol/emit/mob_loot_codec.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/wire/stat_int32_delta.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

/// FCrateState: where the crate came to rest (whole centimetres, the
/// FVector_NetQuantize), how it lies, and that it has settled.
struct CrateState {
    double x = 0, y = 0, z = 0;
    double pitch = 0, yaw = 0, roll = 0;
    bool settled = true;
};

/// What the actor's own rep layout carries.
struct CargoActorProperties {
    FIntrepidNetworkGUID actor;
    /// The pawn that dropped it; none for a crate nobody's pawn can name
    /// (a caravan's, or a viewer who does not have the dropper's pawn).
    std::optional<FIntrepidNetworkGUID> instigator;
    uint64_t cargo_record = 0x5429e5b286930000ULL;  // Crate_Small_Commodity
    PlainItemWireState crate;                      // CrateItem: the whole FItemInstance
    /// CharacterGuid: for a player's drop, retail sends the crate's own
    /// CrateGuid here (drop_crate pkt115, drop_commodity_crate_b pkt177).
    std::array<uint32_t, 4> character_guid{};
};

/// The IC's two FastMaps as the open sends them.
struct CargoInteractableMaps {
    StateMap visible, gameplay;
};

class CargoActorCodec {
public:
    // The class default object, a native class under /Script/GameSystemsPlugin.
    static constexpr uint64_t kClassDefault = 0x1bc58bd4f3464f85ULL;
    static constexpr uint32_t kClassChecksum = 3959256998u;
    // /Script/GameSystemsPlugin: InteractableComponentClass's copy of
    // net/bootstrap/netguid_allocator.h's kGameSystemsPlugin (0x234b75b855d3f39).
    static constexpr uint64_t kGameSystemsPlugin = 158953490572197689ULL;
    // The stably named components, their offsets from the actor and their
    // export checksums (every capture).
    static constexpr uint64_t kStatsOffset = 2, kLootStorageOffset = 4, kLootCompOffset = 6, kInteractableOffset = 8;
    static constexpr uint32_t kStatsChecksum = 4031330514u, kLootStorageChecksum = 618977575u,
                              kLootCompChecksum = 37080713u, kInteractableChecksum = 2170799233u,
                              kCrateMovementChecksum = 2935187066u;
    static constexpr uint64_t kCrateMovementHash = 0x10f1ed41ca1b6322ULL;
    // The actor's handles (design generator handles
    // CargoRecord bCracked CrateItem: 19, 20, 21).
    static constexpr uint64_t kAuthServerId = 1, kRemoteRole = 8, kRole = 16, kInstigator = 18, kCargoRecord = 19,
                              kCracked = 20, kCrateItem = 21, kLootComp = 22, kLootStorage = 23, kInteractable = 24,
                              kStats = 25, kCharacterGuid = 26;
    // CrateMovement: bIsActive 2, then FCrateState's three leaves.
    static constexpr uint64_t kIsActive = 2, kStateLocation = 3, kStateRotation = 4, kStateSettled = 5;
    // LootComp: ServerLootContainer, the wire's 11.
    static constexpr uint64_t kServerLootContainer = 11;
    // Stats: UAoCStatsComponent's custom deltas, bound 23; MoveSpeedMult 0.
    static constexpr uint32_t kStatsFieldCount = 23, kEveryoneProxyStats = 6;
    static constexpr uint64_t kMoveSpeedMult = 0x6357c09a5679ULL;
    // The IC: ICD_CargoActor and its two inputs.
    static constexpr uint64_t kComponentDef = 0x5429e8711fb90476ULL;
    static constexpr uint64_t kPickUpInput = 0x5429e84855c7007eULL;    // AR_PlayerCommodity_PickUp_Crate's PID
    static constexpr uint64_t kBreakOpenInput = 0x5429e72256b30000ULL;
    static constexpr int64_t kPickUpZone = 0, kBreakOpenZone = 1;
    // FInteractionPoint's leaves this ICD sends (stride 30).
    static constexpr uint64_t kIconPackage = 1, kIconAsset = 2, kInputGuid = 6, kAnimationPackage = 9,
                              kAnimationAsset = 10, kFailMessage = 25, kFlaggingAction = 26;
    static constexpr uint64_t kCanInputActivate = 10;
    // FInteractionPoint.MountedInteractionMode (leaf 12, 3 bits): the cracked crate's loot input sends 2 (L-pkt839).
    static constexpr uint64_t kMountedInteractionMode = 12;
    static constexpr uint8_t kCrackedLootMountedMode = 2;
    // A cracked crate's IC (L-pkt839, C-pkt858): ComponentDefId ICD_DefaultLoot, the corpse's
    // (MobLootCodec::kDefaultLootInteractable), and input 0 CrateLootPileInteraction ("Loot", predicate CrateIsCracked(),
    // CacheDB t223).
    static constexpr uint64_t kCrateLootInput = 0x5429e88a3f1003fcULL;
    // FInteractionPoint's CurrentInputStates leaves (stride 4): CurrentState 1, CachedState 3, 4 bits each
    // (MobLootCodec::emptied's handles; L-pkt839 [0] CachedState 1, L-pkt958).
    static constexpr uint64_t kStateCached = 3;
    static constexpr uint8_t kInputBusy = 0, kInputPublic = 1;
    // The break-open's channel: CaravanLootPileInteraction 0x5429e72256b30000's ChannelDuration 10.0 (CacheDB t223;
    // captured 10.1 s, L 2324 -> 12451 ms, C 602 -> 10707 ms).
    static constexpr double kBreakOpenSeconds = 10.0;
    // The status word a finished break-open's IC sends on [1], whatever the ticks counted: 0x08000004 in both
    // captures (L-pkt839 after a tick at 0x60000001, C-pkt858 after one at 0x10000001).
    static constexpr uint32_t kBreakOpenDoneStatus = 0x08000004u;
    // UCharacterSecondaryInfo.ChannelingData on the picker's pawn.
    static constexpr uint64_t kChannelingData = 26;
    static constexpr uint8_t kChannelInteractable = 6;  // EChannelingType::INTERACTABLE_COMPONENT
    static constexpr uint8_t kChannelStarted = 0, kChannelFinished = 1;
    // The status word's states.
    static constexpr uint32_t kChanneling = 1, kDone = 4;

    // ---- identities ----

    static FIntrepidNetworkGUID component(const FIntrepidNetworkGUID& actor, uint64_t offset) {
        return {actor.ObjectId + offset, actor.ServerId, actor.Randomizer};
    }
    static FIntrepidNetworkGUID stats(const FIntrepidNetworkGUID& a) { return component(a, kStatsOffset); }
    static FIntrepidNetworkGUID loot_storage(const FIntrepidNetworkGUID& a) { return component(a, kLootStorageOffset); }
    static FIntrepidNetworkGUID loot_comp(const FIntrepidNetworkGUID& a) { return component(a, kLootCompOffset); }
    static FIntrepidNetworkGUID interactable(const FIntrepidNetworkGUID& a) { return component(a, kInteractableOffset); }
    /// CrateMovement's id: retail's hash of the name against the actor's
    /// NetGUID value (805944 -> 1221017840812030802, 600736 ->
    /// 1221017840812373602, 805904, 758936: all four captures). Even, as
    /// every dynamic id is.
    static FIntrepidNetworkGUID crate_movement(const FIntrepidNetworkGUID& actor) {
        return {kCrateMovementHash ^ (actor.ObjectId << 1), actor.ServerId, actor.Randomizer};
    }

    // ---- the export section ----

    /// [0x1bc58bd4f3464f85][flags 5][outer: GameSystemsPlugin, flags 4, no
    /// path]["Default__AoCCargoActor"][u32 3959256998] (CoA pkt177 [33,553)).
    static ExportEntry class_export() {
        ExportEntry package;
        package.guid.ObjectId = kGameSystemsPlugin;
        package.has_checksum = true;  // flags 4; nothing follows a GUID with no path
        ExportEntry entry = ExportEntry::asset(kClassDefault, "Default__AoCCargoActor", kClassChecksum);
        entry.outer = std::make_unique<ExportEntry>(std::move(package));
        return entry;
    }
    /// The five components in retail's order: LootComp, LootStorage, the
    /// IC, Stats, CrateMovement.
    static std::vector<ExportEntry> component_exports(const FIntrepidNetworkGUID& actor) {
        std::vector<ExportEntry> out;
        out.push_back(ExportEntry::subobject(loot_comp(actor), actor, "LootComp", kLootCompChecksum));
        out.push_back(ExportEntry::subobject(loot_storage(actor), actor, "LootStorage", kLootStorageChecksum));
        out.push_back(ExportEntry::subobject(interactable(actor), actor, "InteractableComponent", kInteractableChecksum));
        out.push_back(ExportEntry::subobject(stats(actor), actor, "Stats", kStatsChecksum));
        out.push_back(ExportEntry::subobject(crate_movement(actor), actor, "CrateMovement", kCrateMovementChecksum));
        return out;
    }

    // ---- the open's blocks ----

    /// The actor's rep layout (2087 bits for a player's drop, 1951 without
    /// an Instigator).
    static BunchWriter actor_state(const CargoActorProperties& p) {
        BunchWriter out;
        out.write_bit(0);  // no checksum
        out.write_sip(kAuthServerId);
        out.write_uint32(0);
        out.write_sip(kRemoteRole);
        out.write_bits(1, 3);  // ROLE_SimulatedProxy
        out.write_sip(kRole);
        out.write_bits(4, 3);  // three raw bits, 4, as every actor open here (npc_emitter.cpp)
        if (p.instigator) {
            out.write_sip(kInstigator);
            write_intrepid_guid(out, *p.instigator);
        }
        out.write_sip(kCargoRecord);
        out.write_uint64(p.cargo_record);
        out.write_sip(kCrateItem);
        const auto item = ItemInstanceCodec::encode_plain(p.crate);
        out.write_bit_range(item.data(), 0, item.bit_pos());
        out.write_sip(kLootComp);
        write_intrepid_guid(out, loot_comp(p.actor));
        out.write_sip(kLootStorage);
        write_intrepid_guid(out, loot_storage(p.actor));
        out.write_sip(kInteractable);
        write_intrepid_guid(out, interactable(p.actor));
        out.write_sip(kStats);
        write_intrepid_guid(out, stats(p.actor));
        for (uint64_t word = 0; word < 4; ++word) {
            out.write_sip(kCharacterGuid + word);
            out.write_uint32(p.character_guid[word]);
        }
        out.write_sip(0);
        return out;
    }

    /// CrateMovement in the open: bIsActive alone, 18 bits.
    static BunchWriter crate_movement_active() {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kIsActive);
        out.write_bit(1);
        out.write_sip(0);
        return out;
    }

    /// CrateMovement's FCrateState once the crate has landed (pkt126: 155
    /// bits, pkt184: 126).
    static BunchWriter crate_state(const CrateState& state) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kStateLocation);
        write_net_quantize(out, state.x, state.y, state.z);
        out.write_sip(kStateRotation);
        for (const double degrees : {state.pitch, state.yaw, state.roll}) {
            const auto compressed = compressed_short(degrees);
            out.write_bit(compressed != 0);
            if (compressed) out.write_uint16(compressed);
        }
        out.write_sip(kStateSettled);
        out.write_bit(state.settled ? 1 : 0);
        out.write_sip(0);
        return out;
    }

    /// Stats: no rep layout, the one custom delta, 278 bits.
    static BunchWriter stats_state() {
        const auto delta = aoc::wire::stat_array_delta(3, 0, {{2, kMoveSpeedMult, 0.0f}});
        BunchWriter out;
        out.write_serialize_int(kEveryoneProxyStats, kStatsFieldCount);
        out.write_sip(1 + delta.size() * 8);
        out.write_bit(1);  // set here, where the pawn's own stat deltas clear it (every capture)
        out.write_bit_range(delta.data(), 0, delta.size() * 8);
        return out;
    }

    /// LootComp: ServerLootContainer, the crate's own LootStorage.
    static BunchWriter loot_comp_state(const FIntrepidNetworkGUID& actor) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kServerLootContainer);
        write_intrepid_guid(out, loot_storage(actor));
        out.write_sip(0);
        return out;
    }

    /// The IC's open: ICD_CargoActor's two inputs as retail sends them,
    /// CurrentInputStates, then the two maps.
    static BunchWriter interactable_state(const CargoInteractableMaps& maps) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(NpcInteractableCodec::kComponentDefId);
        out.write_uint64(kComponentDef);
        out.write_sip(NpcInteractableCodec::kInteractionInputData);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        write_input(out, kPickUpZone, "/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_PickUpCrate",
                    "TUI_Icon_Interaction_PickUpCrate", kPickUpInput,
                    "/Game/Characters/Animations/00_BASE/All_PickUpCrate_M_Montage", "All_PickUpCrate_M_Montage",
                    "0B21665D451291BDB69CC29949095049", "Cannot pickup crate.  Only one crate may be carried.", false);
        write_input(out, kBreakOpenZone, "/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_BreakOpenCrate",
                    "TUI_Icon_Interaction_BreakOpenCrate", kBreakOpenInput,
                    "/Game/Characters/Animations/00_BASE/All_M_Crate_Rummage_Montage", "All_M_Crate_Rummage_Montage",
                    "785E756742EA72F3D5626EB2D0E2FFEF", "A crowbar is required to break open a crate.", true);
        out.write_sip(0);  // end of InteractionInputData
        out.write_sip(NpcInteractableCodec::kCurrentInputStates);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        for (uint64_t input = 0; input < NpcInteractableCodec::kInputCount; ++input) {
            out.write_sip(input * NpcInteractableCodec::kStateStride + NpcInteractableCodec::kStateCurrent);
            out.write_bits(NpcInteractableCodec::kPublicInteraction, 4);
        }
        out.write_sip(0);  // end of CurrentInputStates
        out.write_sip(0);  // end of the rep layout
        NpcInteractableCodec::write_state_map(out, GuidBoolMapCodec::kInteractVisibleStateMap, maps.visible);
        NpcInteractableCodec::write_state_map(out, GuidBoolMapCodec::kInteractGameplayStateMap, maps.gameplay);
        return out;
    }

    /// The maps a live open sends one viewer: pick up visible and usable;
    /// break open usable, and visible when `break_open_visible` -- CoA's open
    /// (pkt177) shows it, Lance's (drop_crate pkt115) hides it from a viewer
    /// with no crowbar. ReplicationIDs 1 and 2 by input, as every capture.
    static CargoInteractableMaps viewer_maps(const std::array<uint32_t, 4>& viewer, bool break_open_visible = false,
                                             uint32_t visible_key = kLiveMapKey, uint32_t gameplay_key = kLiveMapKey) {
        CargoInteractableMaps maps;
        maps.visible.array_key = visible_key;
        maps.visible.items = {{1, kPickUpZone, {{viewer, true}}}, {2, kBreakOpenZone, {{viewer, break_open_visible}}}};
        maps.gameplay.array_key = gameplay_key;
        maps.gameplay.items = {{1, kPickUpZone, {{viewer, true}}}, {2, kBreakOpenZone, {{viewer, true}}}};
        return maps;
    }
    /// The maps' ArrayReplicationKey in a live open (CoA pkt177's 4/4).
    static constexpr uint32_t kLiveMapKey = 4;

    // ---- the pick-up ----

    /// The status word of the component's `update`-th update (1 the first).
    static uint32_t status_word(uint32_t update, uint32_t state) {
        const uint32_t count = std::min<uint32_t>(31, 2 * update);
        return (count << 27) | state;
    }
    /// The break-open's: the same count of two an update, but wrapping at 32 rather than held at 31 -- its 10 s
    /// outlast the five bits (L-pkt225 0xf0000001, L-pkt229 0x00000001; every tick of both captures steps by 2 mod 32).
    static uint32_t wrapping_status_word(uint32_t update, uint32_t state) {
        return (((2 * update) & 31u) << 27) | state;
    }

    /// The channel starts on input `input`: h3 [input] Status and
    /// bWasInteractedWith, h9 the channeller's CharacterGuid (pick-up pkt167;
    /// break-open L-pkt161, element 1; 282 bits both).
    static BunchWriter ic_channel_start(uint32_t status, const std::array<uint32_t, 4>& picker,
                                       int64_t input = kPickUpZone) {
        const uint64_t at = static_cast<uint64_t>(input) * NpcInteractableCodec::kEffectStride;
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(NpcInteractableCodec::kEffectStatuses);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        out.write_sip(at + 1);
        out.write_uint32(status);
        out.write_sip(at + 2);
        out.write_bit(1);
        out.write_sip(0);
        out.write_sip(NpcInteractableCodec::kChanneling);
        out.write_uint16(1);
        for (uint64_t word = 0; word < 4; ++word) {
            out.write_sip(word + 1);
            out.write_uint32(picker[word]);
        }
        out.write_sip(0);
        out.write_sip(0);
        return out;
    }

    /// A channel tick: h3 [input] Status alone (pkt172; break-open L-pkt167; 81 bits).
    static BunchWriter ic_status(uint32_t status, int64_t input = kPickUpZone) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(NpcInteractableCodec::kEffectStatuses);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        out.write_sip(static_cast<uint64_t>(input) * NpcInteractableCodec::kEffectStride + 1);
        out.write_uint32(status);
        out.write_sip(0);
        out.write_sip(0);
        return out;
    }

    /// The pick-up done: h3 [0] Status and InteractingPlayer, h9 emptied,
    /// h10 CanInputActivate [0] false, and the visible map's pick-up item
    /// against the key the client holds (pkt228, pkt169).
    static BunchWriter ic_pickup_lock(uint32_t status, const FIntrepidNetworkGUID& pawn, uint32_t visible_key,
                                      const StateMapItem& pickup_item) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(NpcInteractableCodec::kEffectStatuses);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        out.write_sip(1);
        out.write_uint32(status);
        out.write_sip(3);
        write_intrepid_guid(out, pawn);
        out.write_sip(0);
        out.write_sip(NpcInteractableCodec::kChanneling);
        out.write_uint16(0);
        out.write_sip(0);
        out.write_sip(kCanInputActivate);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        out.write_sip(1);
        out.write_bit(0);
        out.write_sip(0);
        out.write_sip(0);  // end of the rep layout
        const StateMap delta{visible_key + 1, static_cast<int32_t>(visible_key), {}, {pickup_item}};
        NpcInteractableCodec::write_state_map(out, GuidBoolMapCodec::kInteractVisibleStateMap, delta);
        return out;
    }

    /// The picker's pawn: ChannelingData {the crate actor, INTERACTABLE_
    /// COMPONENT, status, zone, no optional slot} (pkt165, pkt226: 305
    /// bits; the break-open's zone 1 is bit 153, L-pkt159 and L-pkt837).
    static BunchWriter channeling(const FIntrepidNetworkGUID& target, uint8_t status, int64_t zone = kPickUpZone) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kChannelingData);
        write_intrepid_guid(out, target);
        out.write_uint8(kChannelInteractable);
        out.write_uint8(status);
        out.write_uint16(static_cast<uint16_t>(zone));  // InteractableComponentZoneID
        for (int slot = 0; slot < 4; ++slot) out.write_uint32(0);  // clock, duration, tool id, tool instance: unset
        out.write_sip(0);
        return out;
    }

    // ---- the break-open's end (L-pkt839, C-pkt858; the loot taken, L-pkt958, C-pkt1072) ----

    /// The channel's actor's own block: [1 rep layout][1 the actor][SIP bits][bits] (CargoActorEmitter's open writes the
    /// same header).
    static void append_actor_block(BunchWriter& out, const BunchWriter& state) {
        out.write_bit(1);
        out.write_bit(1);
        out.write_sip(state.bit_pos());
        out.write_bit_range(state.data(), 0, state.bit_pos());
    }

    /// The crate's LootStorage in the loot window, ClientReceiveLootStoragePayload (224) with the crate as LootActor:
    /// MaxItems 100 and a 10 x 10 Dimension, every empty node's Slot 0, no permission, bClientRetrieveOnly 0, and
    /// FLootAllocationMethods {Default 0; Common 0, Uncommon..Artifact 2} -- L-pkt832 empty (18661 bits) and L-pkt835
    /// with the Stolen Commodity in node 0 (19756 bits), C-pkt850/853 the same.
    static constexpr uint16_t kLootStorageSlots = 100;
    static constexpr double kLootStorageGrid = 10.0;
    static BunchWriter loot_window(const FIntrepidNetworkGUID& actor, const std::map<uint32_t, PlainItemWireState>& items) {
        PlainStorageWireState storage{kLootStorageSlots, items};
        storage.dimension = {kLootStorageGrid, kLootStorageGrid};
        storage.empty_slot_index_zero = true;
        FLootAllocationMethods methods;
        methods.rarity_method = {0, 2, 2, 2, 2, 2, 2};
        return ItemStorageCodec::storage_payload(actor, storage, ItemStorageCodec::VectorFormat::Float64, methods);
    }

    /// The actor's bCracked (h20) set: [0][SIP20][1][SIP0], 18 bits.
    static BunchWriter actor_cracked() {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kCracked);
        out.write_bit(1);
        out.write_sip(0);
        return out;
    }

    /// LootComp's CosmeticData.TopRarity alone (the corpse's ULootComponent handle, MobLootCodec::kTopRarity):
    /// [0][SIP9][4 bits][SIP0], 21 bits -- 0 once cracked with a Common item (L-pkt839), MobLootCodec::kNothingLeft (7)
    /// once emptied (L-pkt958).
    static BunchWriter loot_top_rarity(uint8_t rarity) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(MobLootCodec::kTopRarity);
        out.write_bits(rarity, 4);
        out.write_sip(0);
        return out;
    }

    /// The IC once cracked, 857 bits: h3 [1] {kBreakOpenDoneStatus, InteractingPlayer the breaker's pawn}; h5
    /// ICD_DefaultLoot; h9 emptied; h14 input 0 CrateLootPileInteraction with its icon, animation and FailMessage
    /// cleared and MountedInteractionMode 2, input 1 cleared whole (PID 0, bIsFlaggingAction 0); h15 [0] CachedState
    /// Public. A cleared FName is the hardcoded NAME_None ([1][packed 0]); a cleared FText is [i32 flags 0][i8 history
    /// -1, None][u32 bHasCultureInvariantString 0], 72 bits.
    static BunchWriter ic_cracked(const FIntrepidNetworkGUID& breaker_pawn) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(NpcInteractableCodec::kEffectStatuses);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        const uint64_t effect = static_cast<uint64_t>(kBreakOpenZone) * NpcInteractableCodec::kEffectStride;
        out.write_sip(effect + 1);
        out.write_uint32(kBreakOpenDoneStatus);
        out.write_sip(effect + 3);
        write_intrepid_guid(out, breaker_pawn);
        out.write_sip(0);
        out.write_sip(NpcInteractableCodec::kComponentDefId);
        out.write_uint64(MobLootCodec::kDefaultLootInteractable);
        out.write_sip(NpcInteractableCodec::kChanneling);
        out.write_uint16(0);
        out.write_sip(0);
        out.write_sip(NpcInteractableCodec::kInteractionInputData);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        for (const int64_t zone : {kPickUpZone, kBreakOpenZone}) {
            const uint64_t at = static_cast<uint64_t>(zone) * NpcInteractableCodec::kInputStride;
            out.write_sip(at + kIconPackage);
            write_name_none(out);
            out.write_sip(at + kIconAsset);
            write_name_none(out);
            out.write_sip(at + kInputGuid);
            out.write_uint64(zone == kPickUpZone ? kCrateLootInput : 0);
            out.write_sip(at + kAnimationPackage);
            write_name_none(out);
            out.write_sip(at + kAnimationAsset);
            write_name_none(out);
            if (zone == kPickUpZone) {
                out.write_sip(at + kMountedInteractionMode);
                out.write_bits(kCrackedLootMountedMode, 3);
            }
            out.write_sip(at + kFailMessage);
            write_ftext_none(out);
            if (zone == kBreakOpenZone) {
                out.write_sip(at + kFlaggingAction);
                out.write_bit(0);
            }
        }
        out.write_sip(0);
        out.write_sip(NpcInteractableCodec::kCurrentInputStates);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        out.write_sip(kStateCached);
        out.write_bits(kInputPublic, 4);
        out.write_sip(0);
        out.write_sip(0);
        return out;
    }

    /// The IC once its loot is taken, 125 bits: every input's CurrentState Busy, 1..3 CachedState Public (input 0's
    /// was set by `ic_cracked`).
    static BunchWriter ic_emptied() {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(NpcInteractableCodec::kCurrentInputStates);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        for (uint64_t input = 0; input < NpcInteractableCodec::kInputCount; ++input) {
            out.write_sip(input * NpcInteractableCodec::kStateStride + NpcInteractableCodec::kStateCurrent);
            out.write_bits(kInputBusy, 4);
            if (input) {
                out.write_sip(input * NpcInteractableCodec::kStateStride + kStateCached);
                out.write_bits(kInputPublic, 4);
            }
        }
        out.write_sip(0);
        out.write_sip(0);
        return out;
    }

    // ---- blocks ----

    /// A stably named sub-object's block: [rep layout?][0][GUID][1][SIP
    /// bits][bits]; `state` null writes an empty one (LootStorage).
    static void append_block(BunchWriter& out, const FIntrepidNetworkGUID& component, const BunchWriter* state,
                             bool rep_layout = true) {
        out.write_bit(rep_layout ? 1 : 0);
        out.write_bit(0);
        write_intrepid_guid(out, component);
        out.write_bit(1);
        out.write_sip(state ? state->bit_pos() : 0);
        if (state) out.write_bit_range(state->data(), 0, state->bit_pos());
    }

    static uint16_t compressed_short(double degrees) {
        const double wrapped = std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0);
        return static_cast<uint16_t>(std::llround(wrapped * 65536.0 / 360.0) & 0xFFFF);
    }

private:
    /// FVector_NetQuantize: whole centimetres, rounded the engine's way
    /// (floor(v + 0.5)), a seven-bit header of the width with 0x40 set, the
    /// three components in two's complement.
    static void write_net_quantize(BunchWriter& out, double x, double y, double z) {
        const auto round = [](double v) { return static_cast<int64_t>(std::floor(v + 0.5)); };
        const int64_t values[3] = {round(x), round(y), round(z)};
        int64_t largest = 0;
        for (const auto value : values) largest = std::max(largest, value < 0 ? -value : value);
        const int width = std::min(ActorMovementCodec::component_width(largest), 62);
        out.write_bits(static_cast<uint64_t>(width) | 0x40u, 7);
        const uint64_t mask = (uint64_t(1) << width) - 1;
        for (const auto value : values) out.write_bits(static_cast<uint64_t>(value) & mask, width);
    }

    /// FText as the net writes it: u32 Flags 0, history Base (0), namespace,
    /// key, source.
    static void write_ftext(BunchWriter& out, const std::string& key, const std::string& source) {
        out.write_uint32(0);
        out.write_uint8(0);
        out.write_fstring_ansi("[D20C99C24B2FABB4DC05E3BF1EE067C5]");
        out.write_fstring_ansi(key);
        out.write_fstring_ansi(source);
    }

    /// A hardcoded FName, NAME_None: [1][SerializeIntPacked 0].
    static void write_name_none(BunchWriter& out) {
        out.write_bit(1);
        out.write_sip(0);
    }
    /// An empty FText: flags 0, history None (-1), no culture-invariant string.
    static void write_ftext_none(BunchWriter& out) {
        out.write_uint32(0);
        out.write_uint8(0xFF);
        out.write_uint32(0);
    }

    static void write_input(BunchWriter& out, int64_t zone, const char* icon_package, const char* icon_asset,
                            uint64_t input, const char* montage_package, const char* montage_asset,
                            const char* fail_key, const char* fail_text, bool flagging) {
        const uint64_t at = static_cast<uint64_t>(zone) * NpcInteractableCodec::kInputStride;
        out.write_sip(at + kIconPackage);
        out.write_fname_string(icon_package);
        out.write_sip(at + kIconAsset);
        out.write_fname_string(icon_asset);
        out.write_sip(at + kInputGuid);
        out.write_uint64(input);
        out.write_sip(at + kAnimationPackage);
        out.write_fname_string(montage_package);
        out.write_sip(at + kAnimationAsset);
        out.write_fname_string(montage_asset);
        out.write_sip(at + kFailMessage);
        write_ftext(out, fail_key, fail_text);
        if (flagging) {
            out.write_sip(at + kFlaggingAction);
            out.write_bit(1);
        }
    }
};

}  // namespace aoc::protocol::emit
