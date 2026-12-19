// ============================================================================
//  net/emitters/cargo_actor_emitter.h
//
//  The open of a crate on the ground, an AAoCCargoActor (docs/trading.md
//  4.8, "M5 as built"): the export section, SerializeNewActor and the six
//  blocks retail sends, in retail's order (protocol/emit/cargo_actor_codec.h
//  has every block; design generator the decode and fixtures):
//
//    exports   [Default__AoCCargoActor] [the level] LootComp, LootStorage,
//              InteractableComponent, Stats, CrateMovement
//    SerializeNewActor  the actor, archetype = the class default, the
//              level; the location in tenths of a centimetre and the
//              rotation, no scale or velocity
//    blocks    the actor, CrateMovement (bIsActive), Stats (no rep layout),
//              LootStorage (empty), LootComp, the IC
//
//  Retail's CoA drop (pkt177) exports the class with the components; its
//  Lance drop (pkt115) does not, the class being known by then. Neither
//  exports the level, which the client knew already; this server's opens
//  export it every time, as its stations and Embersprings do, since a crate
//  may be the first actor a connection is shown. Both are switches so the
//  test can rebuild retail's opens bit for bit.
//
//  The content is ~11,300 bits, past one piece: NpcEmitter::open_pieces
//  sends it in three, as retail did (pkt177-179).
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/cargo_actor_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <cstdint>
#include <vector>

namespace aoc { namespace net {

/// One crate standing in the world, as its open needs it.
struct CargoActorPlacement {
    protocol::emit::CargoActorProperties properties;  // properties.actor: dynamic, even
    /// Where it spawned (SerializeNewActor, tenths of a centimetre) and how
    /// it lies; a dropped crate lies level at the dropper's yaw.
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double pitch_deg = 0, yaw_deg = 0, roll_deg = 0;
};

/// What the export section carries besides the components.
struct CargoActorExports {
    bool class_default = true;  // Default__AoCCargoActor with its path (CoA pkt177)
    bool level = true;          // PersistentLevel <- Verra_World_Master <- its package
};

class CargoActorEmitter {
public:
    /// The crate's GUIDs out of a NetGuidAllocator block: the actor at the
    /// base, its components at +2 .. +8 (CargoActorCodec), ServerId 60 and
    /// the id's own randomizer, as a creature's.
    static protocol::emit::FIntrepidNetworkGUID mint(const protocol::PlayerNetGuidBlock& block);

    /// The open's payload, the export section first; `split` is where the
    /// exports end.
    static protocol::emit::BunchWriter build_payload(const CargoActorPlacement& crate,
                                                     const protocol::emit::CargoInteractableMaps& maps,
                                                     const CargoActorExports& exports, size_t& split);
    /// The open in its pieces, headers included, ready to send
    /// (NpcEmitter::open_pieces); `ch_sequence` continues the connection's
    /// count on the channel.
    static std::vector<protocol::emit::BunchWriter> build_open(const CargoActorPlacement& crate,
                                                               const protocol::emit::CargoInteractableMaps& maps,
                                                               uint32_t channel, uint32_t ch_sequence,
                                                               const CargoActorExports& exports = {});
};

}}  // namespace aoc::net
