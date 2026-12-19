// ============================================================================
//  features/world_props/wire/world_prop_emitter.h
//
//  ActorOpen builder for static plain-Actor Blueprint world props (camp tents,
//  crates, watchtowers; #1497, #81).
//
//  Wire layout (pinned bit-for-bit against fixtures/reference trace
//  CSQ_PROP_RedGoblinBanner pkt443 ch200 and captured_plot_light_f1031):
//    fragment 0  export section:
//                  CDO Default__<Class>_C (has_checksum=true, class_checksum)
//                    outer: /Game/<package> (has_checksum=true, 0)
//                  PersistentLevel chain (NpcEmitter::level_export)
//                (no InteractableComponent or other sub-object exports)
//    fragment 1  SerializeNewActor (actor GUID, CDO archetype GUID,
//                PersistentLevel GUID, full pitch/yaw/roll spawn transform),
//                followed by the actor rep-layout block ONLY (184 bits for
//                zero pitch/roll):
//                  [cks 0]
//                  [SIP 1 AuthServerIDReplicated = 0]
//                  [SIP 2 bReplicateMovement = 1]
//                  [SIP 7 ReplicatedMovement (ActorMovementCodec::write,
//                         RoundWholeNumber, acceleration_bit = true)]
//                  [SIP 8 RemoteRole = 1 (ROLE_SimulatedProxy)]
//                  [SIP 16 Role = 4 (ROLE_Authority)]
//                  [SIP 0]
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::net {

/// Wire inputs for opening one plain-Actor world prop.
struct WorldPropActor {
    /// Dynamic (even, non-zero) actor NetGUID minted once at startup.
    protocol::emit::FIntrepidNetworkGUID actor;
    std::string class_path;          // "/Game/<package>.<Class>_C"
    uint32_t class_checksum = 0;     // plain AActor RepLayout checksum (2892960337u / 0xac6f1251)
    double x_cm = 0.0;
    double y_cm = 0.0;
    double z_cm = 0.0;
    double pitch_deg = 0.0;
    double yaw_deg = 0.0;
    double roll_deg = 0.0;
};

/// Pure wire encoder for plain-Actor world prop ActorOpens.
class WorldPropEmitter {
public:
    /// Build the CDO + package export entry (has_checksum=true on both; package checksum 0).
    static protocol::emit::ExportEntry class_export(const std::string& cdo_name, uint64_t cdo_id,
                                                    uint32_t checksum, const std::string& package,
                                                    uint64_t package_id);

    /// Build the plain-AActor rep-layout property stream (184 bits for zero pitch/roll, matching pkt443).
    static protocol::emit::BunchWriter actor_state(const WorldPropActor& prop);

    /// Build the complete open payload (export section + SerializeNewActor + actor block only).
    /// `split` receives the bit offset where the export section ends.
    static protocol::emit::BunchWriter build_payload(const WorldPropActor& prop, size_t& split);

    /// Build the ready-to-send open fragments for `channel` starting at `ch_sequence`.
    static std::vector<protocol::emit::BunchWriter> build_open(const WorldPropActor& prop,
                                                               uint32_t channel,
                                                               uint32_t ch_sequence);
};

}  // namespace aoc::net
