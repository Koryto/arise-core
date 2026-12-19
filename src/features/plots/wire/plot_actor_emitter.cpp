// features/plots/wire/plot_actor_emitter.cpp -- see plot_actor_emitter.h and
// docs/plot-actors.md for the wire layout and where each bit comes from.
#include "features/plots/wire/plot_actor_emitter.h"
#include "features/plots/wire/construction_codec.h"
#include "net/emitters/crafting_station_emitter.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/gathering/gatherable_actor_codec.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/interactable_channel_codec.h"
#include "protocol/emit/node_plot_codec.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "protocol/emit/package_map_exporter.h"

#include <stdexcept>

namespace aoc::net {

using protocol::emit::append_component_block;
using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::FIntrepidNetworkGUID;
using protocol::emit::GatherableActorCodec;
using protocol::emit::GuidBoolMapCodec;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;
using aoc::world::NodePlotRef;

namespace {

BunchWriter node_plot_body(const NodePlotRef& ref) {
    return protocol::emit::NodePlotCodec::properties(ref.node, ref.plot, ref.building);
}

// The dynamic InteractableComponent's own two custom-delta fields (idx 9
// kInteractVisibleStateMap, 10 kInteractGameplayStateMap): a fresh instance
// with no viewer yet writes both with zero entries -- `GuidBoolMapCodec::
// write_guid_bool_map` always writes exactly one, so the empty case is its
// own small writer, not that one with an empty vector.
BunchWriter empty_fast_map(uint32_t field, uint32_t array_key) {
    BunchWriter payload;
    payload.write_bit(1);          // delta struct support (GuidBoolMapCodec's own note)
    payload.write_uint32(array_key);
    payload.write_uint32(0);       // Base
    payload.write_uint32(0);       // NumDeleted
    payload.write_uint32(0);       // NumChanged: nothing yet
    BunchWriter out;
    out.write_serialize_int(field, GuidBoolMapCodec::kFieldMax);
    out.write_sip(payload.bit_pos());
    out.write_bit_range(payload.data(), 0, payload.bit_pos());
    return out;
}

// FSoftObjectPath as the client's reader consumes it: package FName, a flag
// bit (0), 8 bits of unknown meaning (`tag`), the asset name as an FString,
// int32 0. Shared by NodeLayoutRegistration h10 (tag 11) and the scaffold IC's
// InteractionPoint.DisplayIcon / PointSpecificChannelAnimation
// (design generator `_soft_path`, measured; no dump cites it).
void write_soft_object_path(BunchWriter& out, const std::string& package, const std::string& asset, uint8_t tag) {
    out.write_fname_string(package);
    out.write_bit(0);
    out.write_uint8(tag);
    out.write_fstring_ansi(asset);
    out.write_int32(0);
}

// FText, base history (design generator `_ftext`):
// int32 flags, u8 history type 0, then namespace/key/source FStrings.
void write_ftext_base(BunchWriter& out, const std::string& ns, const std::string& key, const std::string& source) {
    out.write_int32(0);
    out.write_uint8(0);
    out.write_fstring_ansi(ns);
    out.write_fstring_ansi(key);
    out.write_fstring_ansi(source);
}

// h14 InteractionInputData[0]: PID.Guid (leaf 6) and MountedInteractionMode
// (leaf 12, value 3 on both station fixtures; the board and NPC fixtures send
// leaf 6 alone, and are opened by their own emitters) -- the same
// strided-array shape `GatherableActorCodec::ic_block` already writes for its
// own class, docs/plot-actors.md "RE finding B".
void write_interaction_input_data(BunchWriter& out, uint64_t pid_guid) {
    out.write_sip(14);
    out.write_uint16(4);   // ArrayNum
    out.write_sip(6);
    out.write_uint64(pid_guid);
    out.write_sip(12);
    out.write_bits(3, 3);  // MountedInteractionMode
    out.write_sip(0);
}

// h3 InputEffectStatuses[0]: Status (a per-instance state word), whether
// this actor has ever been interacted with (1 on all four fixtures), and the
// interacting player (a zero FIntrepidNetworkGUID on every fixture -- nobody
// mid-interaction at capture time).
void write_input_effect_statuses(BunchWriter& out, uint32_t status_word) {
    out.write_sip(3);
    out.write_uint16(4);
    out.write_sip(1);
    out.write_uint32(status_word);
    out.write_sip(2);
    out.write_bit(1);  // bWasInteractedWith
    out.write_sip(3);
    out.write_uint64(0);
    out.write_uint32(0);
    out.write_uint32(0);
    out.write_sip(0);
}

// A plain actor's own AuthServerID/ReplicatedMovement/RemoteRole/Role
// (handles 1, 2, 7, 8, 16): the same bits EmberspringEmitter::actor_state
// writes up to its own SpawnerGuid (src/net/emitters/emberspring_emitter.cpp,
// its bits 0-178), except that bReplicateMovement is clear here (on both
// station fixtures; the shrine's is set). Not factored out of
// EmberspringEmitter: that one's header is inline in a fixture-proven
// function this change does not otherwise touch.
void write_plain_actor_header(BunchWriter& out, double x_cm, double y_cm, double z_cm, double yaw_deg) {
    out.write_bit(0);  // no checksum
    out.write_sip(1);
    out.write_uint32(0);  // AuthServerIDReplicated
    out.write_sip(2);
    out.write_bit(0);  // bReplicateMovement: clear on both station fixtures
    out.write_sip(7);
    const auto movement = NpcEmitter::rep_movement(x_cm, y_cm, z_cm, yaw_deg, 0, 0, 0,
                                                    NpcEmitter::LocationPrecision::RoundWholeNumber);
    out.write_bit_range(movement.data(), 0, movement.bit_pos());
    out.write_bit(0);  // bRepAcceleration
    out.write_sip(8);
    out.write_bits(1, 3);  // ROLE_SimulatedProxy
    out.write_sip(16);
    out.write_bits(4, 3);  // ROLE_Authority
}

void check_class(const PlotActorClass& klass) {
    if (klass.cdo_name.empty() || klass.package_path.empty())
        throw std::invalid_argument("a plot actor needs its class package and CDO name");
}

// The CDO<-package chain, the one export entry every plot actor kind
// carries -- unlike EmberspringEmitter's own open, none of this batch's four
// fixtures also exports the level chain (docs/plot-actors.md "Fixture
// spans": every one's own export count is exactly 1 + its own stably-named
// subobject count, with no PersistentLevel entry among them; the client
// already knows this actor's own level from elsewhere in the session).
ExportEntry class_default_export(const PlotActorClass& klass) {
    ExportEntry cdo = NpcEmitter::asset_entry({klass.cdo_name.c_str(), klass.cdo_id, klass.cdo_checksum,
                                               klass.with_checksums, /*no_load=*/false});
    cdo.outer = std::make_unique<ExportEntry>(NpcEmitter::asset_entry(
        {klass.package_path.c_str(), klass.package_id, klass.package_checksum, klass.with_checksums,
         /*no_load=*/false}));
    return cdo;
}

// The 71-bit light ACTOR block, and the scaffold's first 63 bits: cks, h1
// AuthServerID (0), h8 RemoteRole (SimulatedProxy), h16 Role (Authority) --
// no h2, no h7 (docs/plot-actors.md "Light layout"; captured_plot_light_f1031.
// meta.txt ACTOR [0,63)). Constant across all 4 lights and 12 scaffolds.
void write_building_actor_header(BunchWriter& out) {
    out.write_bit(0);  // no checksum
    out.write_sip(1);
    out.write_uint32(0);
    out.write_sip(8);
    out.write_bits(1, 3);
    out.write_sip(16);
    out.write_bits(4, 3);
}

// The scaffold's InteractableComponent, decoded 4911/4911 bits of f1796
// [4847,9758) (f1798 [4751,9662) identical; all 12 captured opens agree,
// docs/plot-actors.md "Building-state actors: captured opens"). Handles are the
// UInteractableComponent rep-layout numbers of design generator
// fixtures.py IC_T: h14 InteractionInputData (strided array, stride 30, leaf =
// FInteractionPoint field), h15 CurrentInputStates. Leaf names: IP_LEAVES there.
constexpr size_t kScaffoldIcBits = 4911;
constexpr uint32_t kIpStride = 30;  // FInteractionPoint leaves per array element (walk_ic `_strided(30, ...)`)
constexpr uint32_t kIpDisplayIcon = 1, kIpPidGuid = 6, kIpChannelAnim = 9, kIpFailMessage = 25;
// Element 0: the construction-crate contribution point. Fixture bits 1..4823 of the IC.
constexpr const char* kCrateIconPackage = "/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_UseConstructionCrate";
constexpr const char* kCrateIconAsset = "TUI_Icon_Interaction_UseConstructionCrate";
constexpr uint8_t kCrateIconTag = 2;  // the soft path's 8 unexplained bits; meaning unknown
constexpr uint64_t kCratePidGuid = 0x5429e85d451c0002ULL;
constexpr const char* kCrateAnimPackage =
    "/Game/Characters/Animations/00_BASE/AMB/Work/CM_M_AMB_Work_Hammer_Male_C_Montage_Wood";
constexpr const char* kCrateAnimAsset = "CM_M_AMB_Work_Hammer_Male_C_Montage_Wood";
constexpr uint8_t kCrateAnimTag = 10;  // meaning unknown
constexpr const char* kCrateFailNamespace = "[D3043389473ACD001FB88CAAC4F694CC]";
constexpr const char* kCrateFailKey = "11938BC14A8701CFE9FD5687C45FCEF6";
constexpr const char* kCrateFailText =
    "You do not have a construction crate required to contribute to this construction project";
// Element 1: the view-details point.
constexpr const char* kInspectIconPackage = "/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_ViewDetailsInspect";
constexpr const char* kInspectIconAsset = "TUI_Icon_Interaction_ViewDetailsInspect";
constexpr uint8_t kInspectIconTag = 32;  // meaning unknown
constexpr uint64_t kInspectPidGuid = 0x5429e44937eb0003ULL;

}  // namespace

BunchWriter PlotActorEmitter::scaffold_interactable(const std::optional<std::array<uint32_t, 4>>& viewer_guid,
                                                   bool carries_crate,
                                                   const std::optional<FIntrepidNetworkGUID>& channeler_pawn) {
    BunchWriter out;
    out.write_bit(0);  // no checksum
    // deliver_mining f581 [1,410): h3 InputEffectStatuses[0] (status 0x08000001, bWasInteractedWith 1,
    // InteractingPlayer = the pawn) and h9 PlayerGuidsActiveChanneling [CharacterGuid], before h14.
    if (channeler_pawn && viewer_guid)
        protocol::emit::InteractableChannelCodec::write_channel_start_fields(out, *channeler_pawn, *viewer_guid,
                                                             protocol::emit::ConstructionCodec::kIcStatusReopen);
    out.write_sip(14);
    out.write_uint16(4);  // ArrayNum; elements 2 and 3 carry no changed leaf
    out.write_sip(kIpDisplayIcon);
    write_soft_object_path(out, kCrateIconPackage, kCrateIconAsset, kCrateIconTag);
    out.write_sip(kIpPidGuid);
    out.write_uint64(kCratePidGuid);
    out.write_sip(kIpChannelAnim);
    write_soft_object_path(out, kCrateAnimPackage, kCrateAnimAsset, kCrateAnimTag);
    out.write_sip(kIpFailMessage);
    write_ftext_base(out, kCrateFailNamespace, kCrateFailKey, kCrateFailText);
    out.write_sip(kIpStride + kIpDisplayIcon);
    write_soft_object_path(out, kInspectIconPackage, kInspectIconAsset, kInspectIconTag);
    out.write_sip(kIpStride + kIpPidGuid);
    out.write_uint64(kInspectPidGuid);
    out.write_sip(0);
    // h15, shared with the station IC: Public x4, which is the input a 78 needs
    CraftingStationEmitter::write_input_states(out, CraftingStationEmitter::four_public_states());
    out.write_sip(0);
    if (viewer_guid) {
        // Both maps, keys 0 and 1, as retail's fresh open of deliver_mining's second scaffold (f437). Key 1
        // (ViewDetailsInspect) must be there: the client's IC tick (protocol-ref) sets the prompt sphere's
        // channel-16 response from the LAST input with a record, and a missing key reads false
        // (protocol-ref), so the sphere ignores the camera sweep and the scaffold is never a candidate
        // (live read 2026-10-01: Ignore on every scaffold sphere, Block on a station's). Key 0
        // (UseConstructionCrate) is the viewer's crate.
        protocol::emit::StateMap map;
        map.array_key = GuidBoolMapCodec::kLiveArrayKey;
        map.items = {{1, 0, {{*viewer_guid, carries_crate}}}, {2, 1, {{*viewer_guid, true}}}};
        protocol::emit::NpcInteractableCodec::write_state_map(out, GuidBoolMapCodec::kInteractVisibleStateMap, map);
        protocol::emit::NpcInteractableCodec::write_state_map(out, GuidBoolMapCodec::kInteractGameplayStateMap, map);
    }
    return out;
}

PlotActorClass PlotActorEmitter::scaffold_class(bool one_wide) {
    // Export entries: captured_plot_scaffold_{1wide_f1796,f1798}.meta.txt
    // ("export 8295400247790201293..." / "13770788375401034425..."); checksum
    // 0x9c3c1010 on both CDOs, package checksum 0.
    if (one_wide)
        return PlotActorClass{"/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding_1Wide",
                              16753553114026645705ULL, "Default__ServiceBuilding_Scaffolding_1Wide_C",
                              8295400247790201293ULL, 0x0u, 0x9c3c1010u, /*with_checksums=*/true};
    return PlotActorClass{"/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding",
                          11158396352285294053ULL, "Default__ServiceBuilding_Scaffolding_C", 13770788375401034425ULL,
                          0x0u, 0x9c3c1010u, /*with_checksums=*/true};
}

BunchWriter PlotActorEmitter::node_layout_registration(const PlotLayoutRegistration& l, bool one_wide) {
    // docs/plot-actors.md "Decoded": 409 header bits, then h10 AssetPath =
    // SIP(10), package FName (bit 0, FString, int32 0), asset FName (bit 0,
    // 8 bits = 11 -- constant in all 12 opens, meaning unknown, between the
    // flag bit and the FString, meta.txt "h10.undecoded8" [1083,1091)),
    // FString, int32 0), SIP(0).
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(3);
    out.write_uint64(static_cast<uint64_t>(l.node));
    out.write_sip(4);
    out.write_uint64(static_cast<uint64_t>(l.owner));
    out.write_sip(5);
    out.write_int32(l.secondary);
    out.write_sip(6);
    out.write_int32(l.array_index);
    out.write_sip(7);
    out.write_uint64(static_cast<uint64_t>(l.asset_set));
    out.write_sip(8);
    out.write_int32(l.set_index);
    out.write_sip(9);
    out.write_uint64(static_cast<uint64_t>(l.definition));
    out.write_sip(10);
    write_soft_object_path(out, scaffold_class(one_wide).package_path,
                           one_wide ? "ServiceBuilding_Scaffolding_1Wide_C" : "ServiceBuilding_Scaffolding_C", 11);
    out.write_sip(0);
    return out;
}

size_t PlotActorEmitter::scaffold_payload(const PlotScaffoldOpen& open, bool with_exports, BunchWriter& out,
                                           size_t* split) {
    const size_t start = out.bit_pos();
    const PlotActorClass klass = scaffold_class(open.one_wide);
    const auto sub = [&](uint32_t n) {
        return FIntrepidNetworkGUID{open.actor.ObjectId + n, open.actor.ServerId, open.actor.Randomizer};
    };
    if (with_exports) {
        // Order and offsets: meta.txt exports (IC +2, SynchronizedMontage +4,
        // NLR +14, AoCNodePlot +12).
        std::vector<ExportEntry> exports;
        exports.push_back(class_default_export(klass));
        exports.push_back(ExportEntry::subobject(sub(2), open.actor, "InteractableComponent",
                                        GatherableActorCodec::kInteractableComponentChecksum));
        exports.push_back(ExportEntry::subobject(sub(4), open.actor, "SynchronizedMontageComponent",
                                        kSynchronizedMontageChecksum));
        exports.push_back(ExportEntry::subobject(sub(14), open.actor, "NodeLayoutRegistration",
                                        kNodeLayoutRegistrationChecksum));
        exports.push_back(ExportEntry::subobject(sub(12), open.actor, "AoCNodePlot", kNodePlotChecksum));
        PackageMapExporter::write_export_section(out, exports);
        if (split) *split = out.bit_pos();
    } else if (split) {
        *split = 0;
    }

    write_intrepid_guid(out, open.actor);
    write_intrepid_guid(out, FIntrepidNetworkGUID::from_u64(klass.cdo_id));
    write_intrepid_guid(out, FIntrepidNetworkGUID::from_u64(protocol::emit::kPersistentLevelGuid));
    NpcEmitter::write_spawn_transform(out, open.x_cm, open.y_cm, open.z_cm, open.yaw_deg);

    BunchWriter actor;
    write_building_actor_header(actor);
    for (uint32_t i = 0; i < 4; ++i) {  // h19-h22: unique per instance in retail, as a station's StationGuid
        actor.write_sip(19 + i);
        actor.write_uint32(open.guid[i]);
    }
    // h26 InteractableComponent, h27 SynchronizedMontageComponent, h28 StatsComponent: object refs
    // (client type layout net property order), each a
    // 4-DWORD intrepid guid. Fixture f1796 [4292,4700): SIP 26 + (965232,11,820782807), SIP 27 +
    // (965234,...) = actor +2 / +4, SIP 28 + all-zero guid, SIP 0. Retail deliver_mining f360/f581 agree.
    actor.write_sip(26);
    write_intrepid_guid(actor, sub(2));
    actor.write_sip(27);
    write_intrepid_guid(actor, sub(4));
    actor.write_sip(28);
    write_intrepid_guid(actor, FIntrepidNetworkGUID{});
    actor.write_sip(0);
    out.write_bit(1);
    out.write_bit(1);  // the channel's actor itself
    out.write_sip(actor.bit_pos());
    out.write_bit_range(actor.data(), 0, actor.bit_pos());

    const BunchWriter ic = scaffold_interactable(open.viewer_guid, open.carries_crate, open.channeler_pawn);
    append_component_block(out, ic, sub(2).ObjectId, /*rep_layout=*/true, open.actor.ServerId,
                            open.actor.Randomizer);
    append_component_block(out, BunchWriter{}, sub(4).ObjectId, /*rep_layout=*/false, open.actor.ServerId,
                            open.actor.Randomizer);
    append_component_block(out, node_layout_registration(open.layout, open.one_wide), sub(14).ObjectId,
                            /*rep_layout=*/true, open.actor.ServerId, open.actor.Randomizer);
    append_component_block(out, node_plot_body(open.node_plot), sub(12).ObjectId, /*rep_layout=*/true,
                            open.actor.ServerId, open.actor.Randomizer);
    return out.bit_pos() - start;
}

size_t PlotActorEmitter::light_payload(const PlotLightOpen& open, bool with_exports, BunchWriter& out,
                                        size_t* split) {
    check_class(open.klass);
    const size_t start = out.bit_pos();
    if (with_exports) {
        std::vector<ExportEntry> exports;
        exports.push_back(class_default_export(open.klass));
        PackageMapExporter::write_export_section(out, exports);
        if (split) *split = out.bit_pos();
    } else if (split) {
        *split = 0;
    }
    write_intrepid_guid(out, open.actor);
    write_intrepid_guid(out, FIntrepidNetworkGUID::from_u64(open.klass.cdo_id));
    write_intrepid_guid(out, FIntrepidNetworkGUID::from_u64(protocol::emit::kPersistentLevelGuid));
    NpcEmitter::write_spawn_transform(out, open.x_cm, open.y_cm, open.z_cm, open.yaw_deg);
    BunchWriter actor;
    write_building_actor_header(actor);
    actor.write_sip(0);
    out.write_bit(1);
    out.write_bit(1);
    out.write_sip(actor.bit_pos());
    out.write_bit_range(actor.data(), 0, actor.bit_pos());
    return out.bit_pos() - start;
}

std::vector<BunchWriter> PlotActorEmitter::build_open(const PlotScaffoldOpen& open, uint32_t channel,
                                                       uint32_t ch_sequence, bool with_exports) {
    BunchWriter payload;
    size_t split = 0;
    scaffold_payload(open, with_exports, payload, &split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

std::vector<BunchWriter> PlotActorEmitter::build_open(const PlotLightOpen& open, uint32_t channel,
                                                       uint32_t ch_sequence, bool with_exports) {
    BunchWriter payload;
    size_t split = 0;
    light_payload(open, with_exports, payload, &split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

BunchWriter PlotActorEmitter::station_interactable(world::StationInputStates h15, uint32_t status, uint32_t array_key,
                                                    const std::optional<std::array<uint32_t, 4>>& viewer_guid) {
    BunchWriter body;
    body.write_bit(0);  // no checksum
    write_input_effect_statuses(body, status);
    write_interaction_input_data(body, kStationPidGuid);
    CraftingStationEmitter::write_input_states(body, CraftingStationEmitter::states_for(h15));
    body.write_sip(0);  // end of the property stream
    if (viewer_guid) {
        // Key 0, as retail's own station deltas (docs/plot-actors.md
        // "Interacting with a station").
        GuidBoolMapCodec::append_guid_bool_maps(body, /*key=*/0, {*viewer_guid}, array_key);
        return body;
    }
    const auto visible = empty_fast_map(GuidBoolMapCodec::kInteractVisibleStateMap, array_key);
    const auto gameplay = empty_fast_map(GuidBoolMapCodec::kInteractGameplayStateMap, array_key);
    body.write_bit_range(visible.data(), 0, visible.bit_pos());
    body.write_bit_range(gameplay.data(), 0, gameplay.bit_pos());
    return body;
}

size_t PlotActorEmitter::station_payload(const PlotStationOpen& station, bool with_exports, BunchWriter& out,
                                          size_t* split) {
    check_class(station.klass);
    const size_t start = out.bit_pos();
    const FIntrepidNetworkGUID ic_guid_export{station.actor.ObjectId + 2, station.actor.ServerId,
                                               station.actor.Randomizer};
    const FIntrepidNetworkGUID plot_guid_export{station.actor.ObjectId + 4, station.actor.ServerId,
                                                 station.actor.Randomizer};
    const FIntrepidNetworkGUID map_reg_export{station.actor.ObjectId + 6, station.actor.ServerId,
                                               station.actor.Randomizer};
    if (with_exports) {
        std::vector<ExportEntry> exports;
        exports.push_back(class_default_export(station.klass));
        exports.push_back(ExportEntry::subobject(ic_guid_export, station.actor, "InteractableComponent",
                                        GatherableActorCodec::kInteractableComponentChecksum));
        exports.push_back(ExportEntry::subobject(plot_guid_export, station.actor, "NodePlotComponent", kNodePlotChecksum));
        exports.push_back(ExportEntry::subobject(map_reg_export, station.actor, "MapRegistrationComponentBP",
                                        kMapRegistrationChecksum));
        PackageMapExporter::write_export_section(out, exports);
        if (split) *split = out.bit_pos();
    } else if (split) {
        *split = 0;
    }

    write_intrepid_guid(out, station.actor);
    write_intrepid_guid(out, FIntrepidNetworkGUID::from_u64(station.klass.cdo_id));
    write_intrepid_guid(out, FIntrepidNetworkGUID::from_u64(protocol::emit::kPersistentLevelGuid));
    NpcEmitter::write_spawn_transform(out, station.x_cm, station.y_cm, station.z_cm, station.yaw_deg);

    BunchWriter actor;
    write_plain_actor_header(actor, station.x_cm, station.y_cm, station.z_cm, station.yaw_deg);
    for (uint32_t i = 0; i < 4; ++i) {
        actor.write_sip(19 + i);
        actor.write_uint32(station.station_guid[i]);
    }
    if (!station.dynamic_recipe_sets.empty()) {
        actor.write_sip(23);
        actor.write_uint16(static_cast<uint16_t>(station.dynamic_recipe_sets.size()));
        for (size_t i = 0; i < station.dynamic_recipe_sets.size(); ++i) {
            actor.write_sip(static_cast<uint32_t>(i + 1));
            actor.write_uint64(static_cast<uint64_t>(station.dynamic_recipe_sets[i]));
        }
        actor.write_sip(0);
    }
    if (!station.modifications.empty()) {
        actor.write_sip(24);
        actor.write_uint16(static_cast<uint16_t>(station.modifications.size()));
        for (size_t i = 0; i < station.modifications.size(); ++i) {
            actor.write_sip(static_cast<uint32_t>(i + 1));
            actor.write_uint64(static_cast<uint64_t>(station.modifications[i]));
        }
        actor.write_sip(0);
    }
    if (station.processing) {
        actor.write_sip(26);
        actor.write_bit(1);  // bPersistenceLoaded
    }
    actor.write_sip(0);
    out.write_bit(1);
    out.write_bit(1);  // the channel's actor itself
    out.write_sip(actor.bit_pos());
    out.write_bit_range(actor.data(), 0, actor.bit_pos());

    const FIntrepidNetworkGUID ic_guid{station.actor.ObjectId + 2, station.actor.ServerId, station.actor.Randomizer};
    const auto class_token = station.klass.package_path.find("Station") != std::string::npos
                                 ? std::string_view{station.klass.package_path}
                                 : std::string_view{station.klass.cdo_name};
    const world::StationInputStates h15 = station.public_input_states
                                              ? h15_for_station(class_token, station.processing)
                                              : world::StationInputStates::None;
    const auto ic_body = station_interactable(h15, station.ic_status, station.ic_array_key, station.viewer_guid);
    append_component_block(out, ic_body, ic_guid.ObjectId, /*rep_layout=*/true, ic_guid.ServerId, ic_guid.Randomizer);

    const FIntrepidNetworkGUID plot_guid_wire{station.actor.ObjectId + 4, station.actor.ServerId,
                                               station.actor.Randomizer};
    const auto plot_body = node_plot_body(station.node_plot);
    append_component_block(out, plot_body, plot_guid_wire.ObjectId, /*rep_layout=*/true, plot_guid_wire.ServerId,
                            plot_guid_wire.Randomizer);

    // MapRegistrationComponentBP: an always-empty stably-named block (0 bits
    // -- the whole 139-bit header, no payload, docs/plot-actors.md "Fixture
    // spans").
    const FIntrepidNetworkGUID map_reg{station.actor.ObjectId + 6, station.actor.ServerId, station.actor.Randomizer};
    append_component_block(out, BunchWriter{}, map_reg.ObjectId, /*rep_layout=*/false, map_reg.ServerId,
                            map_reg.Randomizer);
    return out.bit_pos() - start;
}

std::vector<BunchWriter> PlotActorEmitter::build_open(const PlotStationOpen& station, uint32_t channel,
                                                       uint32_t ch_sequence, bool with_exports) {
    BunchWriter payload;
    size_t split = 0;
    station_payload(station, with_exports, payload, &split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}  // namespace aoc::net
