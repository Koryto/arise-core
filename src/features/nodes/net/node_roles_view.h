#pragma once
// What this connection was last told about its character's stored mayor/
// citizen pair (protocol notes), OwnerInfo's MayorNode/
// CitizenNodeGuid. ClientState supplies the readiness gate (`ready`: the
// OwnerInfo component the bunch is addressed to was exported and the pawn
// channel is ready, the same two gates MemberStatus reads).
#include <cstdint>

struct NodeRolesView {
    // The stored pair sent once at login; `owed()` below. `!mayor` clears this
    // to re-arm a resend of its own change; `offer` below is what marks it
    // again, once that change (or the heartbeat's retry of it) actually goes out.
    bool sent = false;
    // Set the first time `offer` runs for this connection, whether or not it
    // actually sent anything, and never cleared again by `!mayor` the way
    // `sent` is (node_commands.inl clears that one after every write, set or
    // off, to re-arm a resend). A stored {0, 0} before this is true is a
    // connection that has never been anything, needing no send -- a fresh
    // OwnerInfo export already defaults both fields to 0. The same {0, 0}
    // once this is true is a `!mayor off` clear still waiting on delivery,
    // and is sent like any other value, explicit zero included.
    bool offered = false;

    bool owed(bool ready) const { return ready && !sent; }

    // What GameServer::replicate_character_state does with the stored pair
    // every heartbeat: nothing sent while nothing is owed, and a failed send
    // stays owed for the next heartbeat. `!mayor` (node_commands.inl) also
    // calls this directly, right after clearing `sent`, for an immediate
    // attempt. Login usually precedes a chat command, so `offered` is already
    // true there and its own {0, 0} (an `!mayor off`) is sent explicitly
    // rather than skipped the way a still-default connection's first {0, 0}
    // is skipped below; on the rarer command that beats login's own first
    // offer, the same two gates make `owed()` false too, so this call does
    // nothing -- the connection's own first real offer, once ready, then
    // still only skips a {0, 0} nothing was ever sent for in the first place.
    template <typename Send>
    void offer(bool ready, int64_t mayor, int64_t citizen, Send&& send) {
        if (!owed(ready)) return;
        if (!offered && !mayor && !citizen) sent = true;
        else if (send(mayor, citizen)) sent = true;
        offered = true;
    }

    void reset() { *this = {}; }
};
