// ============================================================================
//  net/emitters/cargo_actor_emitter.cpp -- see cargo_actor_emitter.h and
//  protocol/emit/cargo_actor_codec.h for the wire layout, and
//  design generator for where each bit comes from.
// ============================================================================
#include "net/emitters/cargo_actor_emitter.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/package_map_exporter.h"

#include <cmath>
#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::BunchWriter;
using protocol::emit::CargoActorCodec;
using protocol::emit::ExportEntry;
using protocol::emit::FIntrepidNetworkGUID;
using protocol::emit::PackageMapExporter;

namespace {

void check(const CargoActorPlacement& crate) {
    const auto& actor = crate.properties.actor;
    if (!actor.ObjectId || (actor.ObjectId & 1))
        throw std::invalid_argument("a cargo actor needs a dynamic (even, non-zero) actor NetGUID");
    for (const double v : {crate.x_cm, crate.y_cm, crate.z_cm, crate.pitch_deg, crate.yaw_deg, crate.roll_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            throw std::invalid_argument("a cargo actor needs a finite transform inside the world");
    if (!crate.properties.crate.instance.variant.item_id)
        throw std::invalid_argument("a cargo actor carries a crate");
}

}  // namespace

FIntrepidNetworkGUID CargoActorEmitter::mint(const protocol::PlayerNetGuidBlock& block) {
    return NpcEmitter::mint(block, 0, false).actor;
}

BunchWriter CargoActorEmitter::build_payload(const CargoActorPlacement& crate,
                                             const protocol::emit::CargoInteractableMaps& maps,
                                             const CargoActorExports& wanted, size_t& split) {
    check(crate);
    const auto& actor = crate.properties.actor;
    std::vector<ExportEntry> exports;
    if (wanted.class_default) exports.push_back(CargoActorCodec::class_export());
    if (wanted.level) exports.push_back(NpcEmitter::level_export());
    for (auto& entry : CargoActorCodec::component_exports(actor)) exports.push_back(std::move(entry));
    BunchWriter payload;
    PackageMapExporter::write_export_section(payload, exports);
    split = payload.bit_pos();

    // SerializeNewActor: the actor, the class default as its archetype, the
    // level; tenths of a centimetre and the compressed rotation.
    protocol::emit::new_actor(payload, actor, CargoActorCodec::kClassDefault, crate.x_cm, crate.y_cm, crate.z_cm,
                              std::array<double, 3>{crate.pitch_deg, crate.yaw_deg, crate.roll_deg});

    const BunchWriter state = CargoActorCodec::actor_state(crate.properties);
    payload.write_bit(1);  // a rep layout stream
    payload.write_bit(1);  // the channel's actor itself
    payload.write_sip(state.bit_pos());
    payload.write_bit_range(state.data(), 0, state.bit_pos());

    const BunchWriter movement = CargoActorCodec::crate_movement_active();
    CargoActorCodec::append_block(payload, CargoActorCodec::crate_movement(actor), &movement);
    const BunchWriter stats = CargoActorCodec::stats_state();
    CargoActorCodec::append_block(payload, CargoActorCodec::stats(actor), &stats, /*rep_layout=*/false);
    CargoActorCodec::append_block(payload, CargoActorCodec::loot_storage(actor), nullptr, /*rep_layout=*/false);
    const BunchWriter loot = CargoActorCodec::loot_comp_state(actor);
    CargoActorCodec::append_block(payload, CargoActorCodec::loot_comp(actor), &loot);
    const BunchWriter ic = CargoActorCodec::interactable_state(maps);
    CargoActorCodec::append_block(payload, CargoActorCodec::interactable(actor), &ic);
    return payload;
}

std::vector<BunchWriter> CargoActorEmitter::build_open(const CargoActorPlacement& crate,
                                                       const protocol::emit::CargoInteractableMaps& maps,
                                                       uint32_t channel, uint32_t ch_sequence,
                                                       const CargoActorExports& exports) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid cargo actor channel");
    size_t split = 0;
    const auto payload = build_payload(crate, maps, exports, split);
    return NpcEmitter::open_pieces(payload, split, channel, ch_sequence);
}

}}  // namespace aoc::net
