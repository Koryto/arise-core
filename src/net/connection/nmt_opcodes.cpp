// Holds the bodies moved out of nmt_opcodes.h.
// The header's own file comment explains the thing.
#include "net/connection/nmt_opcodes.h"

namespace aoc::net {

DispatchOp dispatch_op_for_nmt(uint8_t nmt_code) {
    switch (nmt_code) {
        case nmt::Hello:               return DispatchOp::NMT_HELLO;
        case nmt::Welcome:             return DispatchOp::NMT_WELCOME;
        case nmt::Upgrade:             return DispatchOp::NMT_UPGRADE;
        case nmt::Challenge:           return DispatchOp::NMT_CHALLENGE;
        case nmt::Netspeed:            return DispatchOp::NMT_NETSPEED;
        case nmt::Login:               return DispatchOp::NMT_LOGIN;
        case nmt::Failure:             return DispatchOp::NMT_FAILURE;
        case nmt::Join:                return DispatchOp::NMT_JOIN;
        case nmt::JoinSplit:           return DispatchOp::NMT_JOINSPLIT;
        case nmt::Skip:                return DispatchOp::NMT_SKIP;
        case nmt::Abort:               return DispatchOp::NMT_ABORT;
        case nmt::PCSwap:              return DispatchOp::NMT_PCSWAP;
        case nmt::ActorChannelFailure: return DispatchOp::NMT_ACTORCHANNELFAIL;
        case nmt::DebugText:           return DispatchOp::NMT_DEBUGTEXT;
        // Code 18 has DUAL meaning: stock UE5 NetGUIDAssign + AoC
        // "world ready" signal.  Both should advance SPAWNING → IN_WORLD.
        // The dispatcher's handle_nmt_game_specific treats this correctly.
        case nmt::NetGUIDAssign:       return DispatchOp::NMT_GAMESPECIFIC;
        case nmt::SecurityViolation:   return DispatchOp::NMT_SECURITYVIOLATION;
        case nmt::GameSpecific:        return DispatchOp::NMT_GAMESPECIFIC;
        case nmt::EncryptionAck:       return DispatchOp::NMT_ENCRYPTIONACK;
        default:                        return DispatchOp::UNKNOWN;
    }
}

const char* nmt_name(uint8_t code) {
    switch (code) {
        case nmt::Hello:               return "Hello";
        case nmt::Welcome:             return "Welcome";
        case nmt::Upgrade:             return "Upgrade";
        case nmt::Challenge:           return "Challenge";
        case nmt::Netspeed:            return "Netspeed";
        case nmt::Login:               return "Login";
        case nmt::Failure:             return "Failure";
        case nmt::Join:                return "Join";
        case nmt::JoinSplit:           return "JoinSplit";
        case nmt::Skip:                return "Skip";
        case nmt::Abort:               return "Abort";
        case nmt::PCSwap:              return "PCSwap";
        case nmt::ActorChannelFailure: return "ActorChannelFailure";
        case nmt::DebugText:           return "DebugText";
        case nmt::NetGUIDAssign:       return "NetGUIDAssign/AoCGameReady";
        case nmt::SecurityViolation:   return "SecurityViolation";
        case nmt::GameSpecific:        return "GameSpecific";
        case nmt::EncryptionAck:       return "EncryptionAck";
        case nmt::DestructionInfo:     return "DestructionInfo";
        case nmt::CloseReason:         return "CloseReason";
        case nmt::NetPing:             return "NetPing";
        default:                        return "unknown";
    }
}

}  // namespace aoc::net
