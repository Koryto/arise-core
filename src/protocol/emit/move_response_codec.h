#pragma once
// Moving a player: the correction its movement component takes from the
// server (docs/moving-a-player.md).
//
// Retail moves a player it wants somewhere else the way the engine corrects
// any predicted move: it answers one of the client's own `ServerMovePacked`
// moves with a *correction* instead of the good-move acknowledgement. The
// correction names that move by its timestamp and carries where the character
// is, how fast it is going and what movement mode it is in. Every retail
// relocation in the 399 captures is one, and nothing else ever moved a player
// (the captures' names are in docs/moving-a-player.md):
//
//   Revive Home 251, Unstuck 3372,   the respawn at the chosen Emberspring,
//   tank 2883                        reliable, pawn field 76, MOVE_None
//   raft 1348, rowboat 333           a living player taken off a base that
//                                    went away, unreliable, field 35,
//                                    MOVE_Falling
//   Revive Home 1569, Unstuck 3689,  the respawned player let fall, field 76,
//   tank 4546                        MOVE_Falling
//
// The two fields are the same function twice. 35 is ACharacter's
// `ClientMoveResponsePacked` -- the cache counts `ClientAckGoodMove` 28 (live,
// this server's own ack), the sorted roster puts `ClientMoveResponsePacked`
// seven further on, and retail's 58-bit good-move answers read as exactly that
// function. 76 is AoC's reliable twin on ABaseCharacter,
// `ReliableClientMoveResponsePacked`: ABaseCharacter's 31 net functions end
// where APlayerCharacter's begin (84, anchored live), which puts it at 76 and
// `ServerClientIsReadyToPhaseIn` at 77 -- and the tank's client sends 77, and
// every 76 retail sends carries this payload.
//
// The payload is `FCharacterMoveResponsePackedBits`: the parameter's written
// bit, the bit count as SerializeIntPacked, and then the bits of
// `FCharacterMoveResponseDataContainer::Serialize`, which the client runs at
// protocol-ref. Read out of that function, in its own order:
//
//   bAckGoodMove 0 . TimeStamp (float) . bHasBase . bHasRotation
//   . bRootMotionMontageCorrection . bRootMotionSourceCorrection
//   . NewLoc (three raw doubles) . NewVel (three raw doubles)
//   . [an optional FVector defaulting to (0, 0, -1)]      the gravity direction
//   . NewRot, only with bHasRotation (FRotator::NetSerialize, protocol-ref)
//   . [NewBase] . [NewBaseBoneName] . [MovementMode, default MOVE_Walking]
//   . bBaseRelativePosition . one more flag of the same struct
//
// where [x] is SerializeOptionalValue: one bit saying the value differs from
// its default, and the value only then. What this writes is that function's
// output for a correction with no base, no root motion and the default
// gravity, in one of the two movement modes retail sends -- so the 14 bits
// after the velocity are `0 0 0 1 <mode> 0 0` and nothing else, which is the
// "unnamed tail" docs/open-defects.md used to carry. Nine retail corrections
// -- the first six above, the tank's 4546, Revive Home's follow-up 259 and
// the guard's 330 -- rebuild from their own timestamp, doubles and mode bit
// for bit (`test_move_response_codec`).
//
// The rotation is the one part no capture shows: retail never sends one.
// Where it goes is the serializer's, and how it is written is the same
// FRotator serializer the client's own moves use for their ControlRotation
// (protocol/wire/packed_character_move.h reads those live).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/pawn_rpc_codec.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace aoc::protocol::emit {

class MoveResponseCodec {
public:
    /// `ACharacter::ClientMoveResponsePacked`, unreliable.
    static constexpr uint32_t kClientMoveResponsePacked = 35;
    /// `ABaseCharacter::ReliableClientMoveResponsePacked`, the same payload
    /// reliably: what retail teleports with.
    static constexpr uint32_t kReliableClientMoveResponsePacked = 76;

    /// `EMovementMode` (`client type layout`). A correction carries the
    /// mode the client is to be in. Only non-Walking modes keep this 435-bit
    /// layout (Walking omits the mode byte altogether): MOVE_None for teleport
    /// holds, MOVE_Falling for normal release/knockback, and MOVE_Flying for
    /// releasing a GM teleport with `bGmNoClip` active (client_routine.txt).
    static constexpr uint8_t kMoveNone = 0;
    static constexpr uint8_t kMoveFalling = 3;
    static constexpr uint8_t kMoveFlying = 5;

    struct Correction {
        /// The answered move's own `TimeStamp`, as its float's bits. The
        /// client applies a correction only to a move it still holds unacked
        /// (`ClientAdjustPosition` looks it up by exactly this value).
        uint32_t timestamp_bits = 0;
        std::array<double, 3> location{};
        std::array<double, 3> velocity{};
        uint8_t movement_mode = kMoveNone;
        /// The character's own yaw, in degrees; none leaves `bHasRotation`
        /// clear, as every retail correction does.
        std::optional<double> yaw_deg;
    };

    /// `CompressAxisToShort`: the angle in 65536ths of a turn.
    static uint16_t compress_axis(double degrees) {
        return static_cast<uint16_t>(static_cast<int64_t>(std::llround(degrees * 65536.0 / 360.0)) & 0xFFFF);
    }

    /// What `FCharacterMoveResponseDataContainer::Serialize` writes.
    static BunchWriter response(const Correction& correction);

    /// What `FCharacterMoveResponseDataContainer::Serialize` writes for a good
    /// move: `bAckGoodMove`, then the answered move's `TimeStamp` (its float's
    /// bits), and nothing of a correction's -- the answer retail gives every
    /// move of a ridden mount, on the mount's own channel
    /// (`MountMoveAckCodec`; docs/moving-a-player.md, "The bits").
    static BunchWriter good_move(uint32_t timestamp_bits) {
        BunchWriter out;
        out.write_bit(1);                     // bAckGoodMove
        out.write_uint32(timestamp_bits);     // TimeStamp
        return out;
    }

    /// The RPC's one parameter, `FCharacterMoveResponsePackedBits`, of the
    /// given response bits (`response`, `good_move`): written, then its own
    /// NetSerialize -- the bit count, then the bits.
    static BunchWriter parameters(const BunchWriter& bits) {
        BunchWriter out;
        out.write_bit(1);
        out.write_sip(bits.bit_pos());
        out.write_bit_range(bits.data(), 0, bits.bit_pos());
        return out;
    }
    static BunchWriter parameters(const Correction& correction);

    /// The content block carrying `field` -- 35 or 76 -- with the given
    /// response bits, for a channel whose class net cache ends at
    /// `field_bound`: the pawn's 198 (below), or ABaseCharacter's 84 on a
    /// ridden mount's own channel (`MountMoveAckCodec`), which is where the
    /// field's index takes six bits instead of eight.
    static BunchWriter block(uint32_t field, const BunchWriter& response_bits, uint32_t field_bound) {
        return PawnRpcCodec::block(field, parameters(response_bits), field_bound);
    }

    /// The content block for the player's own pawn channel: field 76 for the
    /// reliable form, 35 for the unreliable one.
    static BunchWriter block(bool reliable, const Correction& correction) {
        return block(reliable ? kReliableClientMoveResponsePacked : kClientMoveResponsePacked,
                     response(correction), PawnRpcCodec::kFieldMax);
    }
};
}
