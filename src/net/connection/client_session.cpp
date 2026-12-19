// Holds the bodies moved out of client_session.h.
// The header's own file comment explains the thing.
#include "net/connection/client_session.h"

namespace aoc { namespace net {

const char* to_string(ClientPhase p) {
    switch (p) {
        case ClientPhase::AWAITING_HANDSHAKE:    return "AWAITING_HANDSHAKE";
        case ClientPhase::HANDSHAKE_IN_PROGRESS: return "HANDSHAKE_IN_PROGRESS";
        case ClientPhase::NMT_NEGOTIATING:       return "NMT_NEGOTIATING";
        case ClientPhase::AUTHENTICATED:         return "AUTHENTICATED";
        case ClientPhase::LOADING_MAP:           return "LOADING_MAP";
        case ClientPhase::SPAWNING:              return "SPAWNING";
        case ClientPhase::IN_WORLD:              return "IN_WORLD";
        case ClientPhase::DISCONNECTING:         return "DISCONNECTING";
    }
    return "UNKNOWN";
}

}}  // namespace aoc::net
