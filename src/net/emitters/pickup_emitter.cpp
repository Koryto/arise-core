// ============================================================================
//  net/emitters/pickup_emitter.cpp -- see pickup_emitter.h for the wire
//  layout and where each bit comes from.
// ============================================================================
#include "net/emitters/pickup_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/npc_interactable_codec.h"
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

namespace {

void check(const PickupActorPlacement& pickup) {
    if (!pickup.actor.ObjectId || (pickup.actor.ObjectId & 1))
        throw std::invalid_argument("a pickup needs a dynamic (even, non-zero) actor NetGUID");
    for (const double v : {pickup.x_cm, pickup.y_cm, pickup.z_cm, pickup.pitch_deg, pickup.yaw_deg, pickup.roll_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            throw std::invalid_argument("a pickup needs a finite transform inside the world");
    const auto dot = pickup.class_path.rfind('.');
    if (pickup.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || dot + 3 > pickup.class_path.size())
        throw std::invalid_argument("a pickup's class is /Game/<package>.<Class>_C");
    if (!(pickup.base_guid[0] | pickup.base_guid[1] | pickup.base_guid[2] | pickup.base_guid[3]))
        throw std::invalid_argument("a pickup needs its InteractableBaseGuid");
    if (!pickup.actor_def || !pickup.icd || !pickup.pid || pickup.zone < 0 || pickup.zone > 3)
        throw std::invalid_argument("a pickup needs its InteractableActorDef, its ICD and its input");
    if (pickup.ic_rep_layout_bits > pickup.ic_rep_layout.size() * 8)
        throw std::invalid_argument("a pickup's IC layout is shorter than its bits");
}

// [rep layout?][0 not the actor][GUID][1 stably named][SIP bits][bits].
void append_component_block(BunchWriter& out, const FIntrepidNetworkGUID& component, const BunchWriter& state) {
    out.write_bit(1);
    out.write_bit(0);
    write_intrepid_guid(out, component);
    out.write_bit(1);
    out.write_sip(state.bit_pos());
    out.write_bit_range(state.data(), 0, state.bit_pos());
}

}  // namespace

FIntrepidNetworkGUID PickupEmitter::mint(const protocol::PlayerNetGuidBlock& block) {
    return NpcEmitter::mint(block, 0, false).actor;
}
FIntrepidNetworkGUID PickupEmitter::interactable(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kInteractableOffset, actor.ServerId, actor.Randomizer};
}
FIntrepidNetworkGUID PickupEmitter::montage(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kMontageOffset, actor.ServerId, actor.Randomizer};
}

std::array<uint32_t, 4> PickupEmitter::base_guid_for(uint64_t spawn, uint64_t index) {
    // SplitMix64, as the Embersprings' SpawnerGuid and the stations'
    // StationGuid: stable across restarts. One instance record lies at
    // several places, so the placement's index goes in.
    std::array<uint32_t, 4> guid{};
    uint64_t state = spawn ^ ((index + 1) * 0x9E3779B97F4A7C15ULL);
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

BunchWriter PickupEmitter::actor_state(const PickupActorPlacement& pickup) {
    check(pickup);
    BunchWriter out;
    out.write_bit(0);                             // no checksum
    out.write_sip(1);
    out.write_uint32(0);                          // AuthServerIDReplicated
    out.write_sip(2);
    out.write_bit(1);                             // bReplicateMovement
    out.write_sip(7);                             // ReplicatedMovement: a plain actor's, all three axes
    const auto movement = NpcEmitter::rep_movement(pickup.x_cm, pickup.y_cm, pickup.z_cm, pickup.yaw_deg, 0, 0, 0,
                                                   NpcEmitter::LocationPrecision::RoundWholeNumber, pickup.pitch_deg,
                                                   pickup.roll_deg);
    out.write_bit_range(movement.data(), 0, movement.bit_pos());
    out.write_sip(16);                            // Role
    out.write_bits(2, 3);
    out.write_bits(0x840, 12);                    // every plain actor's twelve bits (docs/embersprings.md)
    for (uint32_t i = 0; i < 4; ++i) {           // InteractableBaseGuid.A-D
        out.write_sip(19 + i);
        out.write_uint32(pickup.base_guid[i]);
    }
    out.write_sip(23);                            // InteractableActorDefId.Guid; TypeId and Name the class's
    out.write_uint64(pickup.actor_def);
    out.write_sip(26);                            // InteractableComponent
    write_intrepid_guid(out, interactable(pickup.actor));
    out.write_sip(27);                            // SynchronizedMontageComponent
    write_intrepid_guid(out, montage(pickup.actor));
    out.write_sip(28);                            // StatsComponent: none
    write_intrepid_guid(out, FIntrepidNetworkGUID{0, 0, 0});
    out.write_sip(0);
    return out;
}

BunchWriter PickupEmitter::interactable_state(const PickupActorPlacement& pickup, const PickupMaps& maps) {
    check(pickup);
    BunchWriter out;
    if (pickup.ic_rep_layout_bits) {
        out.write_bit_range(pickup.ic_rep_layout.data(), 0, pickup.ic_rep_layout_bits);
    } else {
        protocol::emit::InteractableState state;
        state.component_def = pickup.icd;
        state.has_inputs = true;
        state.inputs[static_cast<size_t>(pickup.zone)] = pickup.pid;
        state.input_states = true;
        out = NpcInteractableCodec::write(state);
    }
    protocol::emit::StateMap visible, gameplay;
    visible.array_key = gameplay.array_key = maps.array_key;
    if (maps.viewer) {
        visible.items.push_back({maps.replication_id, pickup.zone, {{*maps.viewer, true}}});
        gameplay.items.push_back({maps.replication_id, pickup.zone, {{*maps.viewer, maps.usable}}});
    }
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractVisibleStateMap, visible);
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractGameplayStateMap, gameplay);
    return out;
}

BunchWriter PickupEmitter::build_payload(const PickupActorPlacement& pickup, const PickupMaps& maps, size_t& split) {
    check(pickup);
    const auto dot = pickup.class_path.rfind('.');
    const std::string package = pickup.class_path.substr(0, dot);
    const std::string cdo = "Default__" + pickup.class_path.substr(dot + 1);
    const uint64_t cdo_id = pickup.class_default_id ? pickup.class_default_id
                                                    : NpcEmitter::asset_object_id(cdo + "@" + package);
    const uint64_t package_id = pickup.class_package_id ? pickup.class_package_id : NpcEmitter::asset_object_id(package);
    std::vector<ExportEntry> exports;
    ExportEntry class_entry =
        NpcEmitter::asset_entry({cdo.c_str(), cdo_id, pickup.class_checksum, /*has_checksum=*/true, /*no_load=*/false});
    class_entry.outer = std::make_unique<ExportEntry>(
        NpcEmitter::asset_entry({package.c_str(), package_id, 0, /*has_checksum=*/true, /*no_load=*/false}));
    exports.push_back(std::move(class_entry));
    exports.push_back(NpcEmitter::level_export());
    exports.push_back(ExportEntry::subobject(interactable(pickup.actor), pickup.actor, "InteractableComponent",
                                       kInteractableChecksum));
    exports.push_back(ExportEntry::subobject(montage(pickup.actor), pickup.actor, "SynchronizedMontageComponent",
                                       kMontageChecksum));
    BunchWriter payload;
    PackageMapExporter::write_export_section(payload, exports);
    split = payload.bit_pos();

    write_intrepid_guid(payload, pickup.actor);
    write_intrepid_guid(payload, {cdo_id, 0, 0});          // archetype: the class default
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, pickup.x_cm, pickup.y_cm, pickup.z_cm, pickup.yaw_deg, 1.0,
                                      pickup.pitch_deg, pickup.roll_deg);
    const BunchWriter actor = actor_state(pickup);
    payload.write_bit(1);                                   // a rep layout stream
    payload.write_bit(1);                                   // the channel's actor itself
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());
    append_component_block(payload, interactable(pickup.actor), interactable_state(pickup, maps));
    return payload;
}

std::vector<BunchWriter> PickupEmitter::build_open(const PickupActorPlacement& pickup, uint32_t channel,
                                                   uint32_t ch_sequence, const PickupMaps& maps) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid pickup channel");
    size_t split = 0;
    const auto payload = build_payload(pickup, maps, split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

BunchWriter PickupEmitter::taken_update(const PickupActorPlacement& pickup, const FIntrepidNetworkGUID& pawn,
                                        const std::array<uint32_t, 4>& taker, uint32_t base_key) {
    protocol::emit::InteractableState state;
    state.effect_count = NpcInteractableCodec::kInputCount;
    state.effect_statuses[static_cast<uint32_t>(pickup.zone)] =
        protocol::emit::InputEffectStatus{kTakenStatus, true, pawn};
    state.gameplay = protocol::emit::StateMap{base_key + 1, static_cast<int32_t>(base_key), {},
                                              {{1, pickup.zone, {{taker, false}}}}};
    BunchWriter block;
    append_component_block(block, interactable(pickup.actor), NpcInteractableCodec::write(state));
    return block;
}

BunchWriter PickupEmitter::on_do_interact(const FIntrepidNetworkGUID& interactable,
                                          const FIntrepidNetworkGUID& actor) {
    BunchWriter out;
    out.write_bit(1);
    write_intrepid_guid(out, interactable);   // Source
    out.write_bit(1);
    write_intrepid_guid(out, actor);          // InInteractable
    out.write_bit(0);                         // no ZoneID
    return out;
}

}}  // namespace aoc::net
