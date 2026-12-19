// `APlayerCharacter::SetPlayerAndCameraRotation`, the turn `!face turn on`
// sends (protocol/emit/pawn_rpc_codec.h, `PlayerRotationCodec`).
//
// No protocol observations carries it (docs/moving-a-player.md), so the bits here
// are the rule's, each cited: the field index and transport from
// `net_function_table.inc` (the pawn block based at 84); the parameter
// shape from docs/rpc-parameter-wire.md (a written bit for the rotator,
// none for the bool); the rotator from `FRotator::NetSerialize` =
// `SerializeCompressedShort` (docs/ue5-actor-replication-wire-format.md
// 1.6: per axis a flag, then the 16-bit angle when it is not zero), whose
// shorts test_npc_emitter proves against captured opens.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "net/rpc/net_function_table.h"

#include <cassert>
#include <cstdint>
#include <iostream>

using namespace aoc::protocol::emit;
using aoc::net::rpc::NetFunctionTable;

namespace {

uint64_t bits(const BunchWriter& out, size_t& pos, int n) {
    return ::ue5::read_bits(out.data(), out.byte_size(), pos, n);
}

}  // namespace

int main() {
    // Pawn field 189, server to client, reliable.
    const auto field = NetFunctionTable::index_of("SetPlayerAndCameraRotation", NetFunctionTable::Cache::Pawn);
    assert(field && *field == 189);
    const auto entry = NetFunctionTable::find(189, NetFunctionTable::Cache::Pawn);
    assert(entry && entry->name == "SetPlayerAndCameraRotation" && !entry->net_server && entry->net_reliable);

    // Yaw 90, camera offset not kept: [1 written][0 pitch][1 yaw][16384][0 roll][0 bool].
    {
        const auto out = PlayerRotationCodec::parameters(0.0, 90.0, false);
        assert(out.bit_pos() == 21);
        size_t pos = 0;
        assert(bits(out, pos, 1) == 1);
        assert(bits(out, pos, 1) == 0);
        assert(bits(out, pos, 1) == 1);
        assert(bits(out, pos, 16) == 16384);   // 90 of 360 is a quarter of 65536
        assert(bits(out, pos, 1) == 0);
        assert(bits(out, pos, 1) == 0);
    }
    // A negative yaw is the same turn the other way round: -90 is 270.
    {
        const auto out = PlayerRotationCodec::parameters(0.0, -90.0, true);
        size_t pos = 3;
        assert(bits(out, pos, 16) == 49152);
        pos += 1;
        assert(bits(out, pos, 1) == 1);        // bMaintainCameraOffset
    }
    // Pitch comes first when it is set.
    {
        const auto out = PlayerRotationCodec::parameters(-10.0, 180.0, false);
        assert(out.bit_pos() == 1 + 17 + 17 + 1 + 1);
        size_t pos = 1;
        assert(bits(out, pos, 1) == 1 && bits(out, pos, 16) == 63716);   // 350 deg
        assert(bits(out, pos, 1) == 1 && bits(out, pos, 16) == 32768);
    }
    // The zero rotator is the default: left out, only its written bit.
    assert(PlayerRotationCodec::parameters(0.0, 0.0, false).bit_pos() == 2);

    // In the pawn frame: 189 in 8 bits against the cache's 198, then the
    // parameters' bit count.
    {
        const auto params = PlayerRotationCodec::parameters(0.0, 90.0, false);
        const auto fields = PawnRpcCodec::fields(189, params);
        size_t pos = 0;
        assert(bits(fields, pos, 8) == 189);
        assert(fields.bit_pos() == 8 + 8 + 21);   // SIP of 21 is one byte
    }

    std::cout << "player rotation codec: field 189, the rotator's compressed shorts, the bool, the pawn frame\n";
    return 0;
}
