// `ClientState::member_status_owed` (issue #3): whether the OwnerInfo
// component's EMemberStatus bunch is still owed a game master. It fires once
// the pawn channel is ready -- `character_replication.ready()`, set by
// `CharacterReplicator::initialized` -- and the OwnerInfo component the bunch
// is addressed to was exported (`owner_info_exported`, only under
// --restore-equipment), and no longer waits on the stat sheet
// (`sheet_declared`), which belongs to a different component
// (net/connection/client_state.h, docs/gm-mode.md). And
// `ClientState::offer_member_status`, the rule GameServer's call site runs:
// what a send that did or did not go out marks.
#undef NDEBUG
#include "net/connection/client_state.h"

#include <cassert>
#include <chrono>
#include <cstdio>

using Clock = std::chrono::steady_clock;

namespace {
// A snapshot with `sheet_declared` false throughout, as issue #3 asks: the
// gate must not need the stat sheet at all.
aoc::world::CharacterSnapshot snapshot(bool game_master) {
    aoc::world::CharacterSnapshot s;
    s.identity.id = "gm";
    s.identity.world_id = "world";
    s.identity.name = "Muffz";
    s.identity.class_name = "Fighter";
    s.identity.game_master = game_master;
    s.sheet_declared = false;
    return s;
}
}  // namespace

int main() {
    const auto now = Clock::now();

    {
        // A GM snapshot is not owed before the pawn channel is ready --
        // `character_replication` starts unready on a fresh record -- and
        // is owed once `initialized` marks it ready.
        ClientState cs;
        const auto gm = snapshot(true);
        cs.owner_info_exported = true;
        assert(!cs.character_replication.ready());
        assert(!cs.member_status_owed(gm));
        cs.character_replication.initialized(1, now);
        assert(cs.character_replication.ready());
        assert(cs.member_status_owed(gm));
    }

    {
        // Without the OwnerInfo export (a server started without
        // --restore-equipment) the client has nothing to address the bunch
        // to, so a ready game master is not owed it.
        ClientState cs;
        const auto gm = snapshot(true);
        cs.character_replication.initialized(1, now);
        assert(!cs.owner_info_exported);
        assert(!cs.member_status_owed(gm));
        cs.owner_info_exported = true;
        assert(cs.member_status_owed(gm));
    }

    {
        // A non-GM snapshot is never owed, ready or not.
        ClientState cs;
        const auto player = snapshot(false);
        cs.owner_info_exported = true;
        assert(!cs.member_status_owed(player));
        cs.character_replication.initialized(1, now);
        assert(cs.character_replication.ready());
        assert(!cs.member_status_owed(player));
    }

    {
        // Once the bunch has gone out, it is not owed again.
        ClientState cs;
        const auto gm = snapshot(true);
        cs.owner_info_exported = true;
        cs.character_replication.initialized(1, now);
        assert(cs.member_status_owed(gm));
        cs.member_status_sent = true;
        assert(!cs.member_status_owed(gm));
    }

    {
        // `init_sequences` -- the reset a fresh handshake on the same
        // endpoint runs (client_state.h, "A new handshake can reuse the
        // same UDP endpoint") -- clears the sent flag, the export and the
        // pawn channel's readiness, so a fresh connection owes the bunch
        // again only once its own ClientRestart exported OwnerInfo and it is
        // ready a second time, not before.
        ClientState cs;
        const auto gm = snapshot(true);
        cs.owner_info_exported = true;
        cs.character_replication.initialized(1, now);
        cs.member_status_sent = true;
        assert(!cs.member_status_owed(gm));

        cs.init_sequences(0, 0);
        assert(!cs.member_status_sent);
        assert(!cs.owner_info_exported);
        assert(!cs.character_replication.ready());
        assert(!cs.member_status_owed(gm));

        cs.character_replication.initialized(1, now);
        assert(!cs.member_status_owed(gm));
        cs.owner_info_exported = true;
        assert(cs.member_status_owed(gm));
    }

    {
        // `offer_member_status`, the rule replicate_character_state runs
        // every heartbeat: nothing is sent while nothing is owed; a failed
        // send leaves it owed and the tag untimed, so the next heartbeat
        // tries again; a sent one is marked and times the GM tag
        // `tag_delay` behind it; and it is never sent twice.
        ClientState cs;
        const auto gm = snapshot(true);
        const auto delay = std::chrono::seconds(1);
        int sends = 0;
        bool goes_out = false;
        auto send = [&] { ++sends; return goes_out; };

        cs.offer_member_status(gm, now, delay, send);
        assert(sends == 0);

        cs.owner_info_exported = true;
        cs.character_replication.initialized(1, now);
        cs.offer_member_status(gm, now, delay, send);
        assert(sends == 1);
        assert(!cs.member_status_sent);
        assert(!cs.gm_tag_due);
        assert(cs.member_status_owed(gm));

        goes_out = true;
        const auto later = now + std::chrono::seconds(2);
        cs.offer_member_status(gm, later, delay, send);
        assert(sends == 2);
        assert(cs.member_status_sent);
        assert(cs.gm_tag_due && *cs.gm_tag_due == later + delay);

        cs.offer_member_status(gm, later, delay, send);
        assert(sends == 2);

        // Without the OwnerInfo export nothing is sent, but the GM tag --
        // PlayerInfo's, not OwnerInfo's -- is still timed, once per
        // connection: `raise_gm_tag` clearing `gm_tag_due` does not time it
        // again, and `init_sequences` lets a new connection time it anew.
        ClientState bare;
        bare.character_replication.initialized(1, now);
        bare.offer_member_status(gm, now, delay, send);
        assert(sends == 2);
        assert(!bare.member_status_sent);
        assert(bare.gm_tag_due && *bare.gm_tag_due == now + delay);
        bare.gm_tag_due.reset();
        bare.offer_member_status(gm, later, delay, send);
        assert(!bare.gm_tag_due);
        bare.init_sequences(0, 0);
        assert(!bare.gm_tag_timed);

        // A player who is no game master is never sent anything.
        ClientState player_cs;
        player_cs.owner_info_exported = true;
        player_cs.character_replication.initialized(1, now);
        player_cs.offer_member_status(snapshot(false), now, delay, send);
        assert(sends == 2);
        assert(!player_cs.gm_tag_due);
    }

    {
        // `ClientState::node_roles_owed` (protocol notes):
        // the same two gates as `member_status_owed` above -- the OwnerInfo
        // export and the pawn channel's readiness -- without that one's own
        // `game_master` term, since whether this character has a row at all
        // is the database read behind the flag's own caller, not this
        // predicate.
        ClientState cs;
        assert(!cs.node_roles_owed());
        cs.owner_info_exported = true;
        assert(!cs.node_roles_owed()); // not ready yet
        cs.character_replication.initialized(1, now);
        assert(cs.character_replication.ready());
        assert(cs.node_roles_owed());

        // Once sent, not owed again.
        cs.node_roles.sent = true;
        assert(!cs.node_roles_owed());

        // Without the export, ready alone is not enough.
        ClientState unexported;
        unexported.character_replication.initialized(1, now);
        assert(!unexported.node_roles_owed());
        unexported.owner_info_exported = true;
        assert(unexported.node_roles_owed());

        // `init_sequences` clears the sent flag along with the export and
        // the pawn channel's readiness, so a fresh connection owes it again
        // only once both are true a second time, not before.
        cs.init_sequences(0, 0);
        assert(!cs.node_roles.sent);
        assert(!cs.node_roles.offered);
        assert(!cs.owner_info_exported);
        assert(!cs.character_replication.ready());
        assert(!cs.node_roles_owed());
        cs.character_replication.initialized(1, now);
        assert(!cs.node_roles_owed());
        cs.owner_info_exported = true;
        assert(cs.node_roles_owed());
    }

    {
        // `offer_node_roles`, the rule replicate_character_state runs every
        // heartbeat -- the same shape `offer_member_status` follows above,
        // for the stored mayor/citizen pair (protocol notes).
        // Nothing sent while nothing is owed; a stored {0, 0} before the
        // first offer is skipped (a fresh OwnerInfo export already defaults
        // both fields to 0); a failed send stays owed and is tried again.
        ClientState cs;
        int sends = 0;
        bool goes_out = false;
        auto send = [&](int64_t, int64_t) { ++sends; return goes_out; };

        cs.offer_node_roles(0, 0, send);
        assert(sends == 0);  // not owed yet: no export, not ready

        cs.owner_info_exported = true;
        cs.character_replication.initialized(1, now);
        cs.offer_node_roles(0, 0, send);
        assert(sends == 0);              // stored {0, 0}, never offered before: skipped
        assert(cs.node_roles.sent);      // ...but resolved, so not owed again
        assert(cs.node_roles.offered);
        assert(!cs.node_roles_owed());

        // A nonzero pair is always sent, never skipped; a failed send stays
        // owed for the next heartbeat, same as `offer_member_status`.
        ClientState mayor_cs;
        mayor_cs.owner_info_exported = true;
        mayor_cs.character_replication.initialized(1, now);
        mayor_cs.offer_node_roles(0x1234, 0x1234, send);
        assert(sends == 1 && !mayor_cs.node_roles.sent && mayor_cs.node_roles_owed());
        goes_out = true;
        mayor_cs.offer_node_roles(0x1234, 0x1234, send);
        assert(sends == 2 && mayor_cs.node_roles.sent && !mayor_cs.node_roles_owed());
        goes_out = false;

        // `!mayor off` mid-session: node_commands.inl clears node_roles.sent
        // itself after every write, set or off, so a failed clear is
        // retried -- and because node_roles.offered is already true by then
        // (this connection's own login already resolved once), the retry
        // sends the zeros explicitly rather than skipping them the way a
        // still-default connection's own first {0, 0} was skipped above
        // (review findings #1/#2).
        mayor_cs.node_roles.sent = false;
        mayor_cs.offer_node_roles(0, 0, send);
        assert(sends == 3);               // attempted, not skipped
        assert(!mayor_cs.node_roles.sent && mayor_cs.node_roles_owed());  // goes_out is false: stays owed

        goes_out = true;
        mayor_cs.offer_node_roles(0, 0, send);
        assert(sends == 4 && mayor_cs.node_roles.sent && !mayor_cs.node_roles_owed());
    }

    std::puts("test_member_status_gate: all passed");
    return 0;
}
