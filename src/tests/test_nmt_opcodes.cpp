// Canonical UE5 control-channel message code -> DispatchOp mapping and opcode names.
#include "net/connection/nmt_opcodes.h"
#include <cstdint>
#include <string_view>
#undef NDEBUG
#include <cassert>
#include <iostream>

using aoc::net::DispatchOp;
using aoc::net::dispatch_op_for_nmt;
using aoc::net::nmt_name;
namespace nmt = aoc::net::nmt;

int main() {
    // Canonical UE5 control-channel wire code constants match Engine/Source/Runtime/Engine/Public/Net/DataChannel.h (lines 173-194).
    assert(nmt::Hello == 0);
    assert(nmt::Welcome == 1);
    assert(nmt::Upgrade == 2);
    assert(nmt::Challenge == 3);
    assert(nmt::Netspeed == 4);
    assert(nmt::Login == 5);
    assert(nmt::Failure == 6);
    assert(nmt::Join == 9);               // UE5 DataChannel.h line 180: Join is 9, not 7
    assert(nmt::JoinSplit == 10);
    assert(nmt::Skip == 12);
    assert(nmt::Abort == 13);              // UE5 DataChannel.h line 183: Abort is 13, not 10
    assert(nmt::PCSwap == 15);
    assert(nmt::ActorChannelFailure == 16);
    assert(nmt::DebugText == 17);
    assert(nmt::NetGUIDAssign == 18);      // UE5 DataChannel.h line 187: NetGUIDAssign is 18, not 14
    assert(nmt::SecurityViolation == 19);
    assert(nmt::GameSpecific == 20);       // UE5 DataChannel.h line 189: GameSpecific is 20
    assert(nmt::EncryptionAck == 21);
    assert(nmt::DestructionInfo == 22);
    assert(nmt::CloseReason == 23);
    assert(nmt::NetPing == 24);

    // AoC-specific alias constant AoC_GameReady_18 shares code 18 with NetGUIDAssign.
    assert(nmt::AoC_GameReady_18 == 18);
    assert(nmt::AoC_GameReady_18 == nmt::NetGUIDAssign);

    // Handled control messages map each canonical constant to its DispatchOp.
    assert(dispatch_op_for_nmt(nmt::Hello) == DispatchOp::NMT_HELLO);
    assert(dispatch_op_for_nmt(nmt::Welcome) == DispatchOp::NMT_WELCOME);
    assert(dispatch_op_for_nmt(nmt::Upgrade) == DispatchOp::NMT_UPGRADE);
    assert(dispatch_op_for_nmt(nmt::Challenge) == DispatchOp::NMT_CHALLENGE);
    assert(dispatch_op_for_nmt(nmt::Netspeed) == DispatchOp::NMT_NETSPEED);
    assert(dispatch_op_for_nmt(nmt::Login) == DispatchOp::NMT_LOGIN);
    assert(dispatch_op_for_nmt(nmt::Failure) == DispatchOp::NMT_FAILURE);
    assert(dispatch_op_for_nmt(nmt::Join) == DispatchOp::NMT_JOIN);
    assert(dispatch_op_for_nmt(nmt::JoinSplit) == DispatchOp::NMT_JOINSPLIT);
    assert(dispatch_op_for_nmt(nmt::Skip) == DispatchOp::NMT_SKIP);
    assert(dispatch_op_for_nmt(nmt::Abort) == DispatchOp::NMT_ABORT);
    assert(dispatch_op_for_nmt(nmt::PCSwap) == DispatchOp::NMT_PCSWAP);
    assert(dispatch_op_for_nmt(nmt::ActorChannelFailure) == DispatchOp::NMT_ACTORCHANNELFAIL);
    assert(dispatch_op_for_nmt(nmt::DebugText) == DispatchOp::NMT_DEBUGTEXT);
    assert(dispatch_op_for_nmt(nmt::SecurityViolation) == DispatchOp::NMT_SECURITYVIOLATION);
    assert(dispatch_op_for_nmt(nmt::EncryptionAck) == DispatchOp::NMT_ENCRYPTIONACK);

    // Handled control messages map each raw wire integer to its DispatchOp.
    assert(dispatch_op_for_nmt(0) == DispatchOp::NMT_HELLO);
    assert(dispatch_op_for_nmt(1) == DispatchOp::NMT_WELCOME);
    assert(dispatch_op_for_nmt(2) == DispatchOp::NMT_UPGRADE);
    assert(dispatch_op_for_nmt(3) == DispatchOp::NMT_CHALLENGE);
    assert(dispatch_op_for_nmt(4) == DispatchOp::NMT_NETSPEED);
    assert(dispatch_op_for_nmt(5) == DispatchOp::NMT_LOGIN);
    assert(dispatch_op_for_nmt(6) == DispatchOp::NMT_FAILURE);
    assert(dispatch_op_for_nmt(9) == DispatchOp::NMT_JOIN);
    assert(dispatch_op_for_nmt(10) == DispatchOp::NMT_JOINSPLIT);
    assert(dispatch_op_for_nmt(12) == DispatchOp::NMT_SKIP);
    assert(dispatch_op_for_nmt(13) == DispatchOp::NMT_ABORT);
    assert(dispatch_op_for_nmt(15) == DispatchOp::NMT_PCSWAP);
    assert(dispatch_op_for_nmt(16) == DispatchOp::NMT_ACTORCHANNELFAIL);
    assert(dispatch_op_for_nmt(17) == DispatchOp::NMT_DEBUGTEXT);
    assert(dispatch_op_for_nmt(19) == DispatchOp::NMT_SECURITYVIOLATION);
    assert(dispatch_op_for_nmt(21) == DispatchOp::NMT_ENCRYPTIONACK);

    // Opcode 18 dual-meaning and opcode 20 both map to DispatchOp::NMT_GAMESPECIFIC.
    assert(dispatch_op_for_nmt(nmt::NetGUIDAssign) == DispatchOp::NMT_GAMESPECIFIC);
    assert(dispatch_op_for_nmt(nmt::AoC_GameReady_18) == DispatchOp::NMT_GAMESPECIFIC);
    assert(dispatch_op_for_nmt(18) == DispatchOp::NMT_GAMESPECIFIC);
    assert(dispatch_op_for_nmt(nmt::GameSpecific) == DispatchOp::NMT_GAMESPECIFIC);
    assert(dispatch_op_for_nmt(20) == DispatchOp::NMT_GAMESPECIFIC);
    assert(dispatch_op_for_nmt(18) == dispatch_op_for_nmt(20));

    // Defined UE5 control codes without dispatch handlers fall through to DispatchOp::UNKNOWN.
    assert(dispatch_op_for_nmt(nmt::DestructionInfo) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(22) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(nmt::CloseReason) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(23) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(nmt::NetPing) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(24) == DispatchOp::UNKNOWN);

    // Unassigned gap codes within the table range map to DispatchOp::UNKNOWN.
    assert(dispatch_op_for_nmt(7) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(8) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(11) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(14) == DispatchOp::UNKNOWN);

    // Boundary and out-of-range codes map to DispatchOp::UNKNOWN.
    assert(dispatch_op_for_nmt(25) == DispatchOp::UNKNOWN);
    assert(dispatch_op_for_nmt(255) == DispatchOp::UNKNOWN);

    // Exhaustive sweep over codes 25 through 255 confirms all map to DispatchOp::UNKNOWN.
    for (int code = 25; code <= 255; ++code) {
        assert(dispatch_op_for_nmt(static_cast<uint8_t>(code)) == DispatchOp::UNKNOWN);
    }

    // Human-readable diagnostic names for all defined UE5 control message codes.
    assert(std::string_view(nmt_name(nmt::Hello)) == "Hello");
    assert(std::string_view(nmt_name(nmt::Welcome)) == "Welcome");
    assert(std::string_view(nmt_name(nmt::Upgrade)) == "Upgrade");
    assert(std::string_view(nmt_name(nmt::Challenge)) == "Challenge");
    assert(std::string_view(nmt_name(nmt::Netspeed)) == "Netspeed");
    assert(std::string_view(nmt_name(nmt::Login)) == "Login");
    assert(std::string_view(nmt_name(nmt::Failure)) == "Failure");
    assert(std::string_view(nmt_name(nmt::Join)) == "Join");
    assert(std::string_view(nmt_name(nmt::JoinSplit)) == "JoinSplit");
    assert(std::string_view(nmt_name(nmt::Skip)) == "Skip");
    assert(std::string_view(nmt_name(nmt::Abort)) == "Abort");
    assert(std::string_view(nmt_name(nmt::PCSwap)) == "PCSwap");
    assert(std::string_view(nmt_name(nmt::ActorChannelFailure)) == "ActorChannelFailure");
    assert(std::string_view(nmt_name(nmt::DebugText)) == "DebugText");
    assert(std::string_view(nmt_name(nmt::SecurityViolation)) == "SecurityViolation");
    assert(std::string_view(nmt_name(nmt::GameSpecific)) == "GameSpecific");
    assert(std::string_view(nmt_name(nmt::EncryptionAck)) == "EncryptionAck");
    assert(std::string_view(nmt_name(nmt::DestructionInfo)) == "DestructionInfo");
    assert(std::string_view(nmt_name(nmt::CloseReason)) == "CloseReason");
    assert(std::string_view(nmt_name(nmt::NetPing)) == "NetPing");

    // Human-readable diagnostic names via raw wire integer codes.
    assert(std::string_view(nmt_name(0)) == "Hello");
    assert(std::string_view(nmt_name(1)) == "Welcome");
    assert(std::string_view(nmt_name(2)) == "Upgrade");
    assert(std::string_view(nmt_name(3)) == "Challenge");
    assert(std::string_view(nmt_name(4)) == "Netspeed");
    assert(std::string_view(nmt_name(5)) == "Login");
    assert(std::string_view(nmt_name(6)) == "Failure");
    assert(std::string_view(nmt_name(9)) == "Join");
    assert(std::string_view(nmt_name(10)) == "JoinSplit");
    assert(std::string_view(nmt_name(12)) == "Skip");
    assert(std::string_view(nmt_name(13)) == "Abort");
    assert(std::string_view(nmt_name(15)) == "PCSwap");
    assert(std::string_view(nmt_name(16)) == "ActorChannelFailure");
    assert(std::string_view(nmt_name(17)) == "DebugText");
    assert(std::string_view(nmt_name(19)) == "SecurityViolation");
    assert(std::string_view(nmt_name(20)) == "GameSpecific");
    assert(std::string_view(nmt_name(21)) == "EncryptionAck");
    assert(std::string_view(nmt_name(22)) == "DestructionInfo");
    assert(std::string_view(nmt_name(23)) == "CloseReason");
    assert(std::string_view(nmt_name(24)) == "NetPing");

    // Diagnostic name for dual-purpose opcode 18 is NetGUIDAssign/AoCGameReady.
    assert(std::string_view(nmt_name(nmt::NetGUIDAssign)) == "NetGUIDAssign/AoCGameReady");
    assert(std::string_view(nmt_name(nmt::AoC_GameReady_18)) == "NetGUIDAssign/AoCGameReady");
    assert(std::string_view(nmt_name(18)) == "NetGUIDAssign/AoCGameReady");

    // Unassigned gap codes within the table return unknown from nmt_name.
    assert(std::string_view(nmt_name(7)) == "unknown");
    assert(std::string_view(nmt_name(8)) == "unknown");
    assert(std::string_view(nmt_name(11)) == "unknown");
    assert(std::string_view(nmt_name(14)) == "unknown");

    // Boundary codes just outside the catalog return unknown from nmt_name.
    assert(std::string_view(nmt_name(25)) == "unknown");
    assert(std::string_view(nmt_name(255)) == "unknown");

    // Exhaustive sweep over codes 25 through 255 confirms all return unknown from nmt_name.
    for (int code = 25; code <= 255; ++code) {
        assert(std::string_view(nmt_name(static_cast<uint8_t>(code))) == "unknown");
    }

    // Invariant: any opcode with a known dispatch mapping must have a known diagnostic name.
    for (int code = 0; code <= 255; ++code) {
        const auto u8 = static_cast<uint8_t>(code);
        if (dispatch_op_for_nmt(u8) != DispatchOp::UNKNOWN) {
            assert(std::string_view(nmt_name(u8)) != "unknown");
        }
    }

    std::cout << "test_nmt_opcodes: all 21 UE5 NMT codes, AoC alias, unmapped opcodes, and dispatch mappings ok\n";
    return 0;
}
