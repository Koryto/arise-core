// ============================================================================
//  net/emitters/crafting_station_emitter.cpp -- see crafting_station_emitter.h
//  and design generator section 1 for the wire layout and
//  where each bit comes from.
// ============================================================================
#include "net/emitters/crafting_station_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "protocol/emit/package_map_exporter.h"

#include <cmath>
#include <memory>
#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::FIntrepidNetworkGUID;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;

namespace {

// FInteractionPointStates' CachedState leaf; CurrentState is
// NpcInteractableCodec::kStateCurrent (1), the stride 4.
constexpr uint64_t kStateCached = 3;

uint64_t state_handle(const CraftingStationInputState& state) {
    return state.input * protocol::emit::NpcInteractableCodec::kStateStride +
           (state.cached ? kStateCached : protocol::emit::NpcInteractableCodec::kStateCurrent);
}

// h15 in handle order, each state once, four bits each.
void check_input_states(const std::vector<CraftingStationInputState>& states) {
    uint64_t last = 0;
    for (const auto& state : states) {
        if (state.input >= protocol::emit::NpcInteractableCodec::kInputCount || state.value > 15 ||
            state_handle(state) <= last)
            throw std::invalid_argument("a station's input states are inputs 0-3, in handle order, four bits each");
        last = state_handle(state);
    }
}

void check(const CraftingStationPlacement& station) {
    if (!station.actor.ObjectId || (station.actor.ObjectId & 1))
        throw std::invalid_argument("a crafting station needs a dynamic (even, non-zero) actor NetGUID");
    for (const double v : {station.x_cm, station.y_cm, station.z_cm, station.yaw_deg, station.pitch_deg,
                           station.roll_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            throw std::invalid_argument("a crafting station needs a finite transform inside the world");
    const auto dot = station.class_path.rfind('.');
    if (station.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || dot + 3 > station.class_path.size())
        throw std::invalid_argument("a crafting station's class is /Game/<package>.<Class>_C");
    if (!(station.station_guid[0] | station.station_guid[1] | station.station_guid[2] | station.station_guid[3]))
        throw std::invalid_argument("a crafting station needs its StationGuid");
    if (!station.node || !station.plot || !station.building)
        throw std::invalid_argument("a crafting station needs its node, plot and building");
    if (!station.input || station.mounted_interaction_mode > 7)
        throw std::invalid_argument("a crafting station needs its input and a three-bit mode");
    check_input_states(station.input_states);
}

// A block for a stably named sub-object: [rep layout?][0 not the actor]
// [GUID][1 stably named][SIP bits][bits].
void append_component_block(BunchWriter& out, const FIntrepidNetworkGUID& component, const BunchWriter* state) {
    out.write_bit(state != nullptr);
    out.write_bit(0);
    write_intrepid_guid(out, component);
    out.write_bit(1);
    out.write_sip(state ? state->bit_pos() : 0);
    if (state) out.write_bit_range(state->data(), 0, state->bit_pos());
}

}  // namespace

FIntrepidNetworkGUID CraftingStationEmitter::mint(const protocol::PlayerNetGuidBlock& block) {
    return NpcEmitter::mint(block, 0, false).actor;
}

FIntrepidNetworkGUID CraftingStationEmitter::interactable(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kInteractableOffset, actor.ServerId, actor.Randomizer};
}
FIntrepidNetworkGUID CraftingStationEmitter::node_plot(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kNodePlotOffset, actor.ServerId, actor.Randomizer};
}
FIntrepidNetworkGUID CraftingStationEmitter::map_registration(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kMapRegistrationOffset, actor.ServerId, actor.Randomizer};
}

std::array<uint32_t, 4> CraftingStationEmitter::station_guid_for(uint64_t spawn, uint64_t node) {
    // SplitMix64 over the spawn and the node (the two outposts' starter
    // stations share a spawn record), as EmberspringEmitter's SpawnerGuid.
    std::array<uint32_t, 4> guid{};
    uint64_t state = spawn ^ (node * 0x9E3779B97F4A7C15ULL);
    for (size_t i = 0; i < 4; i += 2) {
        uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z ^= z >> 31;
        guid[i] = static_cast<uint32_t>(z);
        guid[i + 1] = static_cast<uint32_t>(z >> 32);
    }
    if (!(guid[0] | guid[1] | guid[2] | guid[3])) guid[0] = 1;
    return guid;
}

std::vector<CraftingStationInputState> CraftingStationEmitter::template_override_states() {
    // [SIP3][4 bits 0]: verbatim at bit 333 of retail's Lumbermilling_T3 IC
    // (tankdying pkt3145), whose Blueprint overrides the template as the
    // seven T1 classes' do (verify-stations/fixtures/
    // vs_derived_h15_T1_template_override_44b).
    return {{0, true, 0}};
}

std::vector<CraftingStationInputState> CraftingStationEmitter::four_public_states() {
    // Retail's every non-Lumbermilling T2 open (vs_derived_h15_T1_no_override_80b,
    // verbatim in tankdying pkt3215's Tanning_T2 IC).
    return {{0, false, 1}, {1, false, 1}, {2, false, 1}, {3, false, 1}};
}

std::vector<CraftingStationInputState> CraftingStationEmitter::crafting_public_states() {
    // All 18 retail opens of a crafting class whose Blueprint does not
    // override the IC template carry these five, handles 1, 3, 5, 9, 13 (tools/re/
    // crafting/stations/fixtures/craft_h15_no_override_92b, verbatim at bit 116
    // of tankdying pkt2943's Scribing_T2 IC); the 55 of the classes that do
    // override it carry no h15.
    return {{0, false, 1}, {0, true, 1}, {1, false, 1}, {2, false, 1}, {3, false, 1}};
}

std::vector<CraftingStationInputState> CraftingStationEmitter::states_for(world::StationInputStates shape) {
    switch (shape) {
    case world::StationInputStates::TemplateOverride: return template_override_states();
    case world::StationInputStates::FourPublic: return four_public_states();
    case world::StationInputStates::CraftingPublic: return crafting_public_states();
    case world::StationInputStates::None: break;
    }
    return {};
}

void CraftingStationEmitter::write_input_states(BunchWriter& out,
                                                const std::vector<CraftingStationInputState>& states) {
    using protocol::emit::NpcInteractableCodec;
    if (states.empty()) return;
    check_input_states(states);
    out.write_sip(NpcInteractableCodec::kCurrentInputStates);
    out.write_uint16(NpcInteractableCodec::kInputCount);
    for (const auto& state : states) {
        out.write_sip(state_handle(state));
        out.write_bits(state.value, 4);
    }
    out.write_sip(0);  // end of CurrentInputStates' elements
}

std::string CraftingStationEmitter::class_package(const CraftingStationPlacement& station) {
    return station.class_path.substr(0, station.class_path.rfind('.'));
}
std::string CraftingStationEmitter::class_default(const CraftingStationPlacement& station) {
    return "Default__" + station.class_path.substr(station.class_path.rfind('.') + 1);
}

BunchWriter CraftingStationEmitter::actor_state(const CraftingStationPlacement& station) {
    check(station);
    // AActor's handles as a plain actor sends them -- EmberspringEmitter::
    // actor_state's first 179 bits, bit for bit -- then ACraftingStationBase's
    // StationGuid, h19-h22 (design generator handles, CL439850).
    // DynamicAvailableRecipeSets (23) and StationModifications (24) stay at
    // their defaults, as in every open captured.
    BunchWriter out;
    out.write_bit(0);                             // no checksum
    out.write_sip(1);
    out.write_uint32(0);                          // AuthServerIDReplicated
    out.write_sip(2);
    out.write_bit(1);                             // bReplicateMovement
    out.write_sip(7);
    const auto movement = NpcEmitter::rep_movement(station.x_cm, station.y_cm, station.z_cm, station.yaw_deg, 0, 0, 0,
                                                   NpcEmitter::LocationPrecision::RoundWholeNumber, station.pitch_deg,
                                                   station.roll_deg);
    out.write_bit_range(movement.data(), 0, movement.bit_pos());
    out.write_sip(16);                            // Role
    out.write_bits(2, 3);
    out.write_bits(0x840, 12);                    // every plain actor's twelve bits (docs/embersprings.md)
    for (uint32_t i = 0; i < 4; ++i) {           // StationGuid.A-D
        out.write_sip(19 + i);
        out.write_uint32(station.station_guid[i]);
    }
    // AProcessingStationActor's bPersistenceLoaded, 1 in all 56 retail
    // processing opens; PlayerActiveJobs (25) is never sent at an idle
    // station (design generator).
    if (station.processing) {
        out.write_sip(kPersistenceLoaded);
        out.write_bit(1);
    }
    out.write_sip(0);
    return out;
}

BunchWriter CraftingStationEmitter::interactable_state(const CraftingStationPlacement& station,
                                                       const CraftingStationMaps& maps) {
    using protocol::emit::NpcInteractableCodec;
    check(station);
    BunchWriter out;
    out.write_bit(0);                                      // no checksum
    // No h3 and no h5 (the ICD is the Blueprint's own); h14, the four-entry
    // array with its one input: the PID and the mounted mode (leaves 6, 12).
    out.write_sip(NpcInteractableCodec::kInteractionInputData);
    out.write_uint16(NpcInteractableCodec::kInputCount);
    out.write_sip(kStationZone * NpcInteractableCodec::kInputStride + NpcInteractableCodec::kInputGuid);
    out.write_uint64(station.input);
    out.write_sip(kStationZone * NpcInteractableCodec::kInputStride + 12);
    out.write_bits(station.mounted_interaction_mode, 3);
    out.write_sip(0);                                      // end of the array
    write_input_states(out, station.input_states);         // h15, when the class needs one
    out.write_sip(0);                                      // end of the rep layout
    protocol::emit::StateMap map;
    map.array_key = maps.array_key;
    if (maps.viewer) map.items.push_back({maps.replication_id, kStationZone, {{*maps.viewer, true}}});
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractVisibleStateMap, map);
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractGameplayStateMap, map);
    return out;
}

BunchWriter CraftingStationEmitter::node_plot_state(const CraftingStationPlacement& station) {
    check(station);
    // UAoCNodePlotComponent: NodeRecordGuid 3, PlotRecordGuid 4,
    // BuildingRecordGuid 5 (ConstructionProgress 6 stays at its default).
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(3);
    out.write_uint64(station.node);
    out.write_sip(4);
    out.write_uint64(station.plot);
    out.write_sip(5);
    out.write_uint64(station.building);
    out.write_sip(0);
    return out;
}

BunchWriter CraftingStationEmitter::build_payload(const CraftingStationPlacement& station,
                                                  const CraftingStationMaps& maps, size_t& split) {
    check(station);
    const auto package = class_package(station);
    const auto cdo = class_default(station);
    const uint64_t cdo_id = station.class_default_id ? station.class_default_id
                                                     : NpcEmitter::asset_object_id(cdo + "@" + package);
    const uint64_t package_id = station.class_package_id ? station.class_package_id
                                                         : NpcEmitter::asset_object_id(package);
    // The class default object with its package, both with
    // bHasNetworkChecksum as retail sends them (joeva pkt597: flags 5), the
    // package's zero; the level; the three components.
    std::vector<ExportEntry> exports;
    ExportEntry class_entry = NpcEmitter::asset_entry(
        {cdo.c_str(), cdo_id, station.class_checksum, /*has_checksum=*/true, /*no_load=*/false});
    class_entry.outer = std::make_unique<ExportEntry>(
        NpcEmitter::asset_entry({package.c_str(), package_id, 0, /*has_checksum=*/true, /*no_load=*/false}));
    exports.push_back(std::move(class_entry));
    exports.push_back(NpcEmitter::level_export());
    exports.push_back(ExportEntry::subobject(interactable(station.actor), station.actor, "InteractableComponent",
                                       kInteractableChecksum));
    exports.push_back(ExportEntry::subobject(node_plot(station.actor), station.actor, "NodePlotComponent",
                                       kNodePlotChecksum));
    exports.push_back(ExportEntry::subobject(map_registration(station.actor), station.actor, "MapRegistrationComponentBP",
                                       kMapRegistrationChecksum));
    BunchWriter payload;
    PackageMapExporter::write_export_section(payload, exports);
    split = payload.bit_pos();

    write_intrepid_guid(payload, station.actor);
    write_intrepid_guid(payload, {cdo_id, 0, 0});          // archetype: the class default
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, station.x_cm, station.y_cm, station.z_cm, station.yaw_deg, 1.0,
                                      station.pitch_deg, station.roll_deg);

    const BunchWriter actor = actor_state(station);
    payload.write_bit(1);                                   // a rep layout stream
    payload.write_bit(1);                                   // the channel's actor itself
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());

    const BunchWriter ic = interactable_state(station, maps);
    append_component_block(payload, interactable(station.actor), &ic);
    const BunchWriter plot = node_plot_state(station);
    append_component_block(payload, node_plot(station.actor), &plot);
    append_component_block(payload, map_registration(station.actor), nullptr);
    return payload;
}

std::vector<BunchWriter> CraftingStationEmitter::build_open(const CraftingStationPlacement& station,
                                                            uint32_t channel, uint32_t ch_sequence,
                                                            const CraftingStationMaps& maps) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid crafting station channel");
    size_t split = 0;
    const auto payload = build_payload(station, maps, split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}}  // namespace aoc::net
