// ============================================================================
//  protocol/emit/intrepid_netguid.h
//
//  AoC-specific 128-bit NetGUID structure and serialisation helpers.
//
//  Stock UE5's `FNetworkGUID` is a 32-bit integer serialised via SerializeIntPacked.
//  AoC REPLACED it with `FIntrepidNetworkGUID` — a 16-byte struct representing
//  a distributed NetGUID across their cross-server architecture.
//
//  Source: RE of `UIntrepidNetServerPackageMap::InternalLoadObject` + helper
//          `client_routine` in game client.  The log format
//          string in InternalLoadObject leaks the field names directly:
//              "ObjectId: %llu | ServerId: %u | Randomizer: %u"
//          And `client_routine` (the archive reader) is literally 4 consecutive
//          4-byte reads with no bit-packing — confirming fixed 128-bit layout.
//
//  Wire format (little-endian, byte-aligned within archive):
//     offset 0 : uint32  ObjectId_Low
//     offset 4 : uint32  ObjectId_High     → together form uint64 ObjectId
//     offset 8 : uint32  ServerId
//     offset 12: uint32  Randomizer
//     (total: 16 bytes = 128 bits)
//
//  In a BIT-packed bunch payload, these 128 bits are written contiguously.
//  If the write position is not byte-aligned, the 128 bits are still emitted
//  as-is (each uint32 as 32 bits LSB-first within the bitstream).
//
//  LAYER:   Protocol / emit
//  SESSION: H.3d (RE-driven byte-identity work)
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstdint>

namespace aoc { namespace protocol { namespace emit {

/// AoC's distributed NetGUID.  Replaces stock UE5's `FNetworkGUID` uint32.
///
/// Field meanings (from RE):
///  - `ObjectId`    — the primary handle (analog to stock FNetworkGUID)
///  - `ServerId`    — which backend server owns/authors this object (0 for
///                    bootstrap/default objects, non-zero for inter-server refs)
///  - `Randomizer`  — collision-avoidance salt (always 0 for captured bootstrap)
struct FIntrepidNetworkGUID {
    uint64_t ObjectId   = 0;
    uint32_t ServerId   = 0;
    uint32_t Randomizer = 0;

    bool is_valid() const { return ObjectId != 0; }
    bool is_default() const { return ObjectId == 0 && ServerId == 0 && Randomizer == 0; }

    /// Convenience constructor from a plain uint64 (for compat with the
    /// existing stock-UE5 32-bit NetGUID code paths).  ServerId + Randomizer
    /// default to 0 which matches how the captured bootstrap serialises
    /// "local-server bootstrap" GUIDs.
    static FIntrepidNetworkGUID from_u64(uint64_t obj);
};

/// Write an FIntrepidNetworkGUID into the bunch bit-stream.
/// Matches the layout `client_routine` reads: 4 consecutive uint32s LSB-first.
void write_intrepid_guid(BunchWriter& bw, const FIntrepidNetworkGUID& g);

/// Read an FIntrepidNetworkGUID from a bit-stream at `pos`.  Advances `pos`
/// by exactly 128 bits.  Mirror of `client_routine`.
FIntrepidNetworkGUID read_intrepid_guid(const uint8_t* data, size_t buf_len,
                                       size_t& pos);

/// The rep-layout block header a stably named subobject travels in:
///
///   [1 rep layout][0 subobject][u64 object id][u32 server id]
///   [u32 randomizer][1 stably named][SIP payload bits][payload]
///
/// `CharacterInfoCodec::block`, `NpcCombatCodec::is_dead`,
/// `CombatInfoCodec::player_is_dead`, `AbilityComponentCodec::
/// subobject_block`, `OwnerInfoCodec::subobject_block`, `AlignmentCodec::
/// alignments_block`, `ClassIdentityCodec::component`, `MountLinkCodec::
/// component` and `NpcEmitter::rider_block` all wrote this by hand; it is one
/// function because the bits are the same for all nine, only the addressing
/// and the payload differ. Not every subobject header on this wire is this
/// one -- a custom delta (`EffectInstanceCodec::component` and its siblings)
/// opens with [0 custom delta][0 subobject] instead of [1][0], a different
/// stream entirely, and stays its own copy.
BunchWriter write_subobject_rep_layout_block(const FIntrepidNetworkGUID& component,
                                            const BunchWriter& properties);

}}} // namespace aoc::protocol::emit
