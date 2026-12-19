#pragma once
// Who the player is attacking (docs/abilities.md).
//
//   AAoCPlayerCharacter::ServerSetActiveTarget(...)   client -> server
//
// The server needs this before it can resolve a swing into a hit: the trigger
// RPC carries a `Targets` array, but the parameter layout of a block
// addressed to a subobject is not decoded yet, while this one is a plain
// actor RPC and decodes cleanly.
//
// Three captures fix the shape. Targeting two different NPCs:
//
//   01 0a 00 02 00 00 00 00 78 00 00 00 02 74 e9 07 06   133 bits
//   01 02 00 02 00 00 00 00 78 00 00 00 3e 4f 9d 32 06   133 bits
//
// and clearing the target:
//
//   06                                                     5 bits
//
// which reads as
//
//   [1 bit sent][u64 ObjectId][u32 ServerId][u32 Randomizer][4 trailing bits]
//
// The trailing bits are 0x3 in all three, including the cleared one: [1 written][3 bits] of
// EActiveTargetSlot (Offensive 1; Defensive 2 is Dual Mode's, `decode_call`). The object ids
// resolve: 0x1000100 is the actor GUID the NPC emitter minted for
// `spawn-villager`, 0x1000500 another NPC's, and both carry the same server
// id the rest of the session uses.
#include "protocol/emit/intrepid_netguid.h"
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

/// EActiveTargetSlot (client type layout): None 0, Offensive 1, Defensive 2.
enum class ActiveTargetSlot : uint8_t { None = 0, Offensive = 1, Defensive = 2 };

/// A whole ServerSetActiveTarget call: the target (empty when cleared) and the slot it is for.
struct ActiveTargetCall {
    std::optional<FIntrepidNetworkGUID> target;
    ActiveTargetSlot slot = ActiveTargetSlot::Offensive;
};

class ActiveTargetCodec {
public:
    // Both parameters: after the reference come [1 written][3 bits EActiveTargetSlot]
    // (docs/abilities.md, "The target, decoded"). A payload too short for the slot, or one that
    // names None, reads as Offensive: the slot every call carried before Dual Mode was told apart.
    static ActiveTargetCall decode_call(const uint8_t* data, size_t data_len,
                                        size_t payload_start, size_t payload_bits);

    // The target, or nothing when the player cleared it. Returns nullopt for
    // a payload too short to hold a reference, which is also how a cleared
    // target arrives.
    static std::optional<FIntrepidNetworkGUID> decode(const uint8_t* data, size_t data_len,
                                                      size_t payload_start, size_t payload_bits);
};
}
