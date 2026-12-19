#pragma once
// What one connection is held to: the budgets and the judges of its RPCs, chat and walk. Per-connection state, a member of
// ClientState; the rules it is made of are data/ (rules.h, move_judge.h, move_exemption.h). What the detection module keeps
// per connection is `watch` (module_watch.h).
#include <cstdint>

#include "features/anticheat/data/move_exemption.h"
#include "features/anticheat/data/move_judge.h"
#include "features/anticheat/data/rules.h"
#include "features/anticheat/net/module_watch.h"

namespace aoc::anticheat {

/// Everything one connection is held to; a member of ClientState so that client_state.h is touched once.
struct ConnectionGuard {
    TokenBucket rpc;          // client RPCs of the controller and the pawn (dispatch_client_rpcs)
    TokenBucket chat;         // chat lines per connection
    TokenBucket global_chat;  // GLOBAL-category chat lines per connection
    MoveJudge move;
    ExemptBudget ability_exempt;   // how much of this connection's moves a movement ability may exempt (move_exemption.h)
    // The server's count of inbound stretches that lost datagrams (GameServer::inbound_drop_epoch_) as the walk's gate last saw it: when it has moved on, the path since
    // the last move is unknown and the gate is anchored again, with no finding (a stall that filled the inbound queue: the walk it hid is not a jump).
    uint64_t drop_epoch = 0;
    WatchPtr watch;                // the detection module's state of this connection: nothing until a hook of the module makes it
};

}  // namespace aoc::anticheat
