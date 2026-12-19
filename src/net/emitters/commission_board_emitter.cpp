// ============================================================================
//  net/emitters/commission_board_emitter.cpp -- see commission_board_emitter.h
//  and docs/crafting.md C5a for the wire layout and where each bit comes from.
// ============================================================================
#include "net/emitters/commission_board_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/interactable_component_class.h"
#include "protocol/emit/package_map_exporter.h"

#include <cmath>
#include <memory>
#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::FIntrepidNetworkGUID;
using protocol::emit::NpcInteractableCodec;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;

std::string commission_mounted_mode_refusal(const std::optional<uint8_t>& mode) {
    if (mode && *mode > 7) return "a mounted interaction mode is three bits";
    return std::string{};
}

std::string commission_plot_building_refusal(uint64_t plot, uint64_t building) {
    if (!plot != !building) return "a node plot's plot and building go together";
    return std::string{};
}

BunchWriter commission_ic_state(const CommissionIcState& state) {
    // A placement's own mode is asked first (TurnInBoxEmitter::refusal); these two checks are for a bare state.
    if (!state.input) throw std::invalid_argument("a commission IC needs its input");
    if (auto why = commission_mounted_mode_refusal(state.mounted_interaction_mode); !why.empty())
        throw std::invalid_argument(why);
    BunchWriter out;
    out.write_bit(0);  // no checksum
    if (state.effect_status) {
        // h3 [0]: Status, bWasInteractedWith 1, InteractingPlayer the null
        // reference -- every retail board and box open.
        out.write_sip(NpcInteractableCodec::kEffectStatuses);
        out.write_uint16(NpcInteractableCodec::kInputCount);
        out.write_sip(1);
        out.write_uint32(*state.effect_status);
        out.write_sip(2);
        out.write_bit(1);
        out.write_sip(3);
        write_intrepid_guid(out, FIntrepidNetworkGUID{0, 0, 0});
        out.write_sip(0);
    }
    if (state.component_def) {
        out.write_sip(NpcInteractableCodec::kComponentDefId);
        out.write_uint64(state.component_def);
    }
    out.write_sip(NpcInteractableCodec::kInteractionInputData);
    out.write_uint16(NpcInteractableCodec::kInputCount);
    out.write_sip(NpcInteractableCodec::kInputGuid);
    out.write_uint64(state.input);
    if (state.mounted_interaction_mode) {
        out.write_sip(12);
        out.write_bits(*state.mounted_interaction_mode, 3);
    }
    out.write_sip(0);  // end of InteractionInputData's elements
    out.write_sip(NpcInteractableCodec::kCurrentInputStates);
    out.write_uint16(NpcInteractableCodec::kInputCount);
    for (uint64_t input = 0; input < NpcInteractableCodec::kInputCount; ++input) {
        out.write_sip(input * NpcInteractableCodec::kStateStride + NpcInteractableCodec::kStateCurrent);
        out.write_bits(NpcInteractableCodec::kPublicInteraction, 4);
    }
    out.write_sip(0);  // end of CurrentInputStates' elements
    out.write_sip(0);  // end of the rep layout
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractVisibleStateMap,
                                          state.visible);
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractGameplayStateMap,
                                          state.gameplay);
    return out;
}

void commission_ic_maps(CommissionIcState& state, const CraftingStationMaps& maps) {
    for (auto* map : {&state.visible, &state.gameplay}) {
        *map = {};
        map->array_key = maps.array_key;
        if (maps.viewer) map->items.push_back({maps.replication_id, 0, {{*maps.viewer, true}}});
    }
}

BunchWriter commission_node_plot_state(uint64_t node, uint64_t plot, uint64_t building) {
    // A placement's ids are asked first (the emitters' refusal); these two checks are for a caller with bare ids.
    if (!node) throw std::invalid_argument("a node plot needs its node");
    if (auto why = commission_plot_building_refusal(plot, building); !why.empty()) throw std::invalid_argument(why);
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(3);
    out.write_uint64(node);
    if (plot) {
        out.write_sip(4);
        out.write_uint64(plot);
        out.write_sip(5);
        out.write_uint64(building);
    }
    out.write_sip(0);
    return out;
}

namespace {

void check(const CommissionBoardPlacement& board) {
    if (auto why = CommissionBoardEmitter::refusal(board); !why.empty()) throw std::invalid_argument(why);
}

}  // namespace

FIntrepidNetworkGUID CommissionBoardEmitter::mint(const protocol::PlayerNetGuidBlock& block) {
    return NpcEmitter::mint(block, 0, false).actor;
}
FIntrepidNetworkGUID CommissionBoardEmitter::interactable(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kInteractableOffset, actor.ServerId, actor.Randomizer};
}
FIntrepidNetworkGUID CommissionBoardEmitter::node_plot(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kNodePlotOffset, actor.ServerId, actor.Randomizer};
}

std::array<uint32_t, 4> CommissionBoardEmitter::board_guid_for(uint64_t spawn, uint64_t node) {
    // The stations' rule, over a different seed so a board and a station of
    // one spawn record could never share a GUID.
    return CraftingStationEmitter::station_guid_for(spawn ^ 0xB0A2D0000000B0A2ULL, node);
}

std::string CommissionBoardEmitter::refusal(const CommissionBoardPlacement& board) {
    if (!board.actor.ObjectId || (board.actor.ObjectId & 1))
        return "a commission board needs a dynamic (even, non-zero) actor NetGUID";
    for (const double v : {board.x_cm, board.y_cm, board.z_cm, board.yaw_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            return "a commission board needs a finite transform inside the world";
    const auto dot = board.class_path.rfind('.');
    if (board.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || dot + 3 > board.class_path.size())
        return "a commission board's class is /Game/<package>.<Class>_C";
    if (!(board.board_guid[0] | board.board_guid[1] | board.board_guid[2] | board.board_guid[3]))
        return "a commission board needs its BoardGuid";
    if (!board.node || !board.interaction_def || !board.input)
        return "a commission board needs its node, ICD and input";
    // The node plot's pairing, as commission_node_plot_state asks it of the stream; a board has no mounted mode.
    return commission_plot_building_refusal(board.plot, board.building);
}

BunchWriter CommissionBoardEmitter::actor_state(const CommissionBoardPlacement& board) {
    check(board);
    BunchWriter out;
    out.write_bit(0);                             // no checksum
    out.write_sip(1);
    out.write_uint32(0);                          // AuthServerIDReplicated
    out.write_sip(2);
    out.write_bit(board.replicate_movement);      // bReplicateMovement
    out.write_sip(7);
    const auto movement = NpcEmitter::rep_movement(board.x_cm, board.y_cm, board.z_cm, board.yaw_deg, 0, 0, 0,
                                                   NpcEmitter::LocationPrecision::RoundWholeNumber);
    out.write_bit_range(movement.data(), 0, movement.bit_pos());
    out.write_sip(16);                            // Role
    out.write_bits(2, 3);
    out.write_bits(0x840, 12);                    // every plain actor's twelve bits
    for (uint32_t i = 0; i < 4; ++i) {           // BoardGuid.A-D
        out.write_sip(19 + i);
        out.write_uint32(board.board_guid[i]);
    }
    if (board.board_record) {                     // CommissionBoardId.Guid (TypeId, Name the CDO's)
        out.write_sip(23);
        out.write_uint64(board.board_record);
    }
    out.write_sip(0);
    return out;
}

BunchWriter CommissionBoardEmitter::interactable_state(const CommissionBoardPlacement& board,
                                                       const CraftingStationMaps& maps) {
    check(board);
    CommissionIcState state;
    state.effect_status = board.effect_status;
    state.component_def = board.interaction_def;
    state.input = board.input;
    commission_ic_maps(state, maps);
    return commission_ic_state(state);
}

BunchWriter CommissionBoardEmitter::node_plot_state(const CommissionBoardPlacement& board) {
    check(board);
    return commission_node_plot_state(board.node, board.plot, board.building);
}

BunchWriter CommissionBoardEmitter::build_payload(const CommissionBoardPlacement& board,
                                                  const CraftingStationMaps& maps, size_t& split,
                                                  bool with_exports) {
    check(board);
    const auto package = board.class_path.substr(0, board.class_path.rfind('.'));
    const auto cdo = "Default__" + board.class_path.substr(board.class_path.rfind('.') + 1);
    const uint64_t cdo_id = board.class_default_id ? board.class_default_id
                                                   : NpcEmitter::asset_object_id(cdo + "@" + package);
    BunchWriter payload;
    if (with_exports) {
        const uint64_t package_id = board.class_package_id ? board.class_package_id
                                                           : NpcEmitter::asset_object_id(package);
        std::vector<ExportEntry> exports;
        ExportEntry class_entry = NpcEmitter::asset_entry(
            {cdo.c_str(), cdo_id, board.class_checksum, /*has_checksum=*/true, /*no_load=*/false});
        class_entry.outer = std::make_unique<ExportEntry>(
            NpcEmitter::asset_entry({package.c_str(), package_id, 0, /*has_checksum=*/true, /*no_load=*/false}));
        exports.push_back(std::move(class_entry));
        exports.push_back(NpcEmitter::level_export());
        // The IC is made from its class, as a trader's (npc_emitter.cpp).
        exports.push_back(protocol::emit::InteractableComponentClass::export_entry());
        exports.push_back(ExportEntry::subobject(node_plot(board.actor), board.actor, "AoCNodePlot", kNodePlotChecksum));
        PackageMapExporter::write_export_section(payload, exports);
        split = payload.bit_pos();
    } else {
        split = 0;  // a dormancy reopen: no section, as a station's (PlotActorEmitter::station_payload)
    }

    write_intrepid_guid(payload, board.actor);
    write_intrepid_guid(payload, {cdo_id, 0, 0});          // archetype: the class default
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, board.x_cm, board.y_cm, board.z_cm, board.yaw_deg);

    const BunchWriter actor = actor_state(board);
    payload.write_bit(1);                                   // a rep layout stream
    payload.write_bit(1);                                   // the channel's actor itself
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());

    const BunchWriter ic = interactable_state(board, maps);
    protocol::emit::append_dynamic_component_block(
        payload, ic, interactable(board.actor),
        FIntrepidNetworkGUID{protocol::emit::InteractableComponentClass::kClassGuid, 0, 0});
    const BunchWriter plot = node_plot_state(board);
    payload.write_bit(1);                                   // rep layout
    payload.write_bit(0);                                   // a sub-object
    write_intrepid_guid(payload, node_plot(board.actor));
    payload.write_bit(1);                                   // stably named
    payload.write_sip(plot.bit_pos());
    payload.write_bit_range(plot.data(), 0, plot.bit_pos());
    return payload;
}

std::vector<BunchWriter> CommissionBoardEmitter::build_open(const CommissionBoardPlacement& board, uint32_t channel,
                                                            uint32_t ch_sequence, const CraftingStationMaps& maps,
                                                            bool with_exports) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid commission board channel");
    size_t split = 0;
    const auto payload = build_payload(board, maps, split, with_exports);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}}  // namespace aoc::net
