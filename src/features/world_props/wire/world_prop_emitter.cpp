// ============================================================================
//  features/world_props/wire/world_prop_emitter.cpp
// ============================================================================
#include "features/world_props/wire/world_prop_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/actor_movement_codec.h"

#include <cmath>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace aoc::net {

using protocol::emit::ActorMovement;
using protocol::emit::ActorMovementCodec;
using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::MovementQuantization;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;

namespace {

constexpr double kWorldBoundCm = 10000000.0;
constexpr uint32_t kRoleSimulatedProxy = 1u;
constexpr uint32_t kRoleAuthority = 4u;

void validate_prop(const WorldPropActor& prop) {
    if (!prop.actor.ObjectId || (prop.actor.ObjectId & 1u))
        throw std::invalid_argument("world prop requires a dynamic (even, non-zero) actor NetGUID");
    if (!prop.class_checksum)
        throw std::invalid_argument("world prop requires a non-zero plain-Actor class checksum");
    for (const double v : {prop.x_cm, prop.y_cm, prop.z_cm, prop.pitch_deg, prop.yaw_deg, prop.roll_deg}) {
        if (!std::isfinite(v) || std::abs(v) > kWorldBoundCm)
            throw std::invalid_argument("world prop requires a finite transform inside world bounds");
    }
    const std::string_view path = prop.class_path;
    const size_t dot = path.rfind('.');
    if (path.rfind("/Game/", 0) != 0 || dot == std::string_view::npos || dot <= 6)
        throw std::invalid_argument("world prop class_path must be /Game/<package>.<Class>_C");
    const std::string_view package = path.substr(0, dot);
    const std::string_view cls = path.substr(dot + 1);
    if (package.back() == '/' || cls.size() < 3 || cls.substr(cls.size() - 2) != "_C" ||
        cls.find('/') != std::string_view::npos)
        throw std::invalid_argument("world prop class_path must name a Blueprint *_C class");
}

}  // namespace

ExportEntry WorldPropEmitter::class_export(const std::string& cdo_name, uint64_t cdo_id,
                                           uint32_t checksum, const std::string& package,
                                           uint64_t package_id) {
    if (cdo_name.empty() || package.empty() || !cdo_id || !package_id || !checksum)
        throw std::invalid_argument("world prop class_export requires non-empty names, ids, and checksum");
    ExportEntry entry = NpcEmitter::asset_entry(
        {cdo_name.c_str(), cdo_id, checksum, /*has_checksum=*/true, /*no_load=*/false});
    entry.outer = std::make_unique<ExportEntry>(
        NpcEmitter::asset_entry({package.c_str(), package_id, 0, /*has_checksum=*/true, /*no_load=*/false}));
    return entry;
}

BunchWriter WorldPropEmitter::actor_state(const WorldPropActor& prop) {
    validate_prop(prop);
    BunchWriter out;
    out.write_bit(0);                             // no rep-layout checksum
    out.write_sip(1);
    out.write_uint32(0);                          // AuthServerIDReplicated
    out.write_sip(2);
    out.write_bit(1);                             // bReplicateMovement
    out.write_sip(ActorMovementCodec::kReplicatedMovement);
    ActorMovement moved;
    moved.x = prop.x_cm;
    moved.y = prop.y_cm;
    moved.z = prop.z_cm;
    moved.pitch = prop.pitch_deg;
    moved.yaw = prop.yaw_deg;
    moved.roll = prop.roll_deg;
    MovementQuantization quant;                   // WholeNumber, ByteComponents, acceleration_bit=true
    ActorMovementCodec::write(out, moved, quant);
    out.write_sip(8);
    out.write_bits(kRoleSimulatedProxy, 3);       // RemoteRole = ROLE_SimulatedProxy
    out.write_sip(16);
    out.write_bits(kRoleAuthority, 3);            // Role = ROLE_Authority
    out.write_sip(0);                             // end of rep layout
    return out;
}

BunchWriter WorldPropEmitter::build_payload(const WorldPropActor& prop, size_t& split) {
    validate_prop(prop);
    const size_t dot = prop.class_path.rfind('.');
    const std::string package = prop.class_path.substr(0, dot);
    const std::string cdo = "Default__" + prop.class_path.substr(dot + 1);
    const uint64_t cdo_id = NpcEmitter::asset_object_id(cdo + "@" + package);
    const uint64_t package_id = NpcEmitter::asset_object_id(package);

    std::vector<ExportEntry> exports;
    exports.reserve(2);
    exports.push_back(class_export(cdo, cdo_id, prop.class_checksum, package, package_id));
    exports.push_back(NpcEmitter::level_export());

    BunchWriter payload;
    PackageMapExporter::write_export_section(payload, exports);
    split = payload.bit_pos();

    // SerializeNewActor: actor GUID, CDO archetype GUID, PersistentLevel GUID, full 3-axis transform.
    write_intrepid_guid(payload, prop.actor);
    write_intrepid_guid(payload, {cdo_id, 0, 0});
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, prop.x_cm, prop.y_cm, prop.z_cm, prop.yaw_deg, 1.0,
                                      prop.pitch_deg, prop.roll_deg);

    // Actor rep-layout content block ONLY (zero InteractableComponent or other sub-object blocks).
    const BunchWriter actor = actor_state(prop);
    payload.write_bit(1);                         // rep-layout property stream
    payload.write_bit(1);                         // channel actor itself
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());
    return payload;
}

std::vector<BunchWriter> WorldPropEmitter::build_open(const WorldPropActor& prop, uint32_t channel,
                                                      uint32_t ch_sequence) {
    if (!channel || channel > 32767)
        throw std::invalid_argument("world prop open requires channel in 1..32767");
    size_t split = 0;
    const BunchWriter payload = build_payload(prop, split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}  // namespace aoc::net
