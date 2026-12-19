#pragma once
// A reliable RPC on the player's own pawn, and the one a death sends on it
// (docs/abilities.md, "A player's death").
//
// The content block is the controller RPC's twin
// (`GameServer::controller_rpc_block`) with the pawn's class net cache in
// place of the controller's:
//
//   [0 no rep layout][1 the channel's actor][SIP block bits]
//   [WriteIntWrapped field, bound 198][SIP parameter bits][parameters]
//
// 198 is the live `PlayerPawn_C` maximum the server's only other pawn RPC,
// `ClientAckGoodMove` (field 28), is sent against and has been since it was
// verified. For the fields a death uses the bound makes no difference: 112
// is written in seven bits against 198 or 199 alike, which is exactly the
// seven the retail block carries.
//
// `APlayerCharacter::ClientSetLastDeathLocation(FVector)` is pawn field 112
// (`net_function_table.inc`, a block anchored live at 150, 167 and 184). All
// three retail deaths send it, reliably, in the frame of the death: the guard
// capture's packet 328 (ch 14, seq 593), the PvP capture's 308 and the tank
// capture's 2067. Each block is 216 bits -- the seven-bit field, a 16-bit
// SIP of 193, then the parameter: its written bit and the vector as three
// raw doubles, which is the killing blow's `ImpactLocation`.
// `test_player_death_codec` rebuilds all three from their own doubles.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"
#include <cmath>
#include <cstdint>

namespace aoc::protocol::emit {

class PawnRpcCodec {
public:
    /// The live `PlayerPawn_C` maximum (above). `ClientAckGoodMove` is
    /// written against it too, and `GameServer::dispatch_client_rpcs` reads
    /// the client's pawn RPCs against it plus one, as it reads the
    /// controller's.
    static constexpr uint32_t kFieldMax = 198;

    /// The field header and parameters: what a retail dump calls the
    /// block's payload. `field_max` is the class net cache's bound the index
    /// is written against: the pawn's, unless the channel is another
    /// character class's -- a ridden mount's is ABaseCharacter's 84
    /// (`MoveResponseCodec::block`).
    static BunchWriter fields(uint32_t field_index, const BunchWriter& parameters,
                              uint32_t field_max = kFieldMax) {
        BunchWriter out;
        out.write_serialize_int(field_index, field_max);
        out.write_sip(parameters.bit_pos());
        out.write_bit_range(parameters.data(), 0, parameters.bit_pos());
        return out;
    }

    /// The whole content block, ready for a reliable bunch on the pawn channel
    /// (or an unreliable one on another character's, with its own `field_max`).
    static BunchWriter block(uint32_t field_index, const BunchWriter& parameters,
                             uint32_t field_max = kFieldMax) {
        const auto payload = fields(field_index, parameters, field_max);
        BunchWriter out;
        out.write_bit(0);    // no rep layout: an RPC
        out.write_bit(1);    // on the channel's actor
        out.write_sip(payload.bit_pos());
        out.write_bit_range(payload.data(), 0, payload.bit_pos());
        return out;
    }
};

class LastDeathLocationCodec {
public:
    /// `ClientSetLastDeathLocation`'s one parameter: an `FVector`, written
    /// as its three doubles with nothing quantized.
    static BunchWriter parameters(double x, double y, double z) {
        BunchWriter out;
        RpcParameterWriter(out).structure([&](BunchWriter& leaves) {
            for (const double axis : {x, y, z}) leaves.write_double(axis);
        });
        return out;
    }
};

// `APlayerCharacter::SetPlayerAndCameraRotation(const FRotator& Rotator,
// bool bMaintainCameraOffset)`: NetClient, NetReliable, pawn field 189
// (`net_function_table.inc`, the block based at 84 that
// docs/moving-a-player.md anchors live). Its parameters
// (client type layout,
// `PlayerCharacter_SetPlayerAndCameraRotation`) go by the RPC rule
// (docs/rpc-parameter-wire.md): the rotator's written bit, then its native
// `FRotator::NetSerialize`, which is `SerializeCompressedShort` -- per axis
// (pitch, yaw, roll) a flag, then the 16-bit angle when it is not zero
// (docs/ue5-actor-replication-wire-format.md 1.6); then the bool's one bit.
// No protocol observations sends it (docs/moving-a-player.md), so `!face` sends it
// only behind `!face turn on` until a live check.
class PlayerRotationCodec {
public:
    static BunchWriter parameters(double pitch_deg, double yaw_deg, bool maintain_camera_offset) {
        BunchWriter out;
        RpcParameterWriter writer(out);
        if (pitch_deg == 0.0 && yaw_deg == 0.0) {
            writer.skipped();   // the default rotator is left out
        } else {
            writer.structure([&](BunchWriter& leaves) {
                for (const double degrees : {pitch_deg, yaw_deg, 0.0}) {
                    const auto compressed = static_cast<uint16_t>(
                        std::llround(std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0) * 65536.0 / 360.0) & 0xFFFF);
                    leaves.write_bit(compressed != 0);
                    if (compressed) leaves.write_uint16(compressed);
                }
            });
        }
        writer.boolean(maintain_camera_offset);
        return out;
    }
};
}
