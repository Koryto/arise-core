// `ClientState::refused_trigger_owed`/`end_refused_trigger`: whether a
// refused ability trigger still owes the client an end of its own predicted
// instance. A held key repeats the same `ClientInstanceId` every frame for
// as long as the server keeps refusing it (docs/abilities.md, "'No valid
// weapon available'"; game_server.h, `handle_ability_trigger`), and ending
// it again on every repeat instead of only the first is what caused the
// block/attack flicker (docs/open-question-block-attack-flicker.md, "one
// confirmation then 27 `ClientEndAbility` in 840 ms"). `GameServer::
// end_refused_trigger` (game_server_abilities.inl) is the one call site
// every refusal in `handle_ability_trigger` uses; this pins the state
// machine underneath it without a GameServer.
#undef NDEBUG
#include "net/connection/client_state.h"

#include <cassert>
#include <chrono>
#include <cstdio>

int main() {
    {
        // A fresh id is owed; `end_refused_trigger` sends it once and marks
        // it, and the same id is not owed again.
        ClientState cs;
        assert(cs.refused_trigger_owed(179));
        int sends = 0;
        cs.end_refused_trigger(179, [&] { ++sends; return true; });
        assert(sends == 1);
        assert(cs.last_refused_instance == 179);
        assert(!cs.refused_trigger_owed(179));
    }

    {
        // A held key repeats the same ClientInstanceId every frame while
        // refused: only the first repeat sends.
        ClientState cs;
        int sends = 0;
        auto send = [&] { ++sends; return true; };
        for (int repeat = 0; repeat < 27; ++repeat) cs.end_refused_trigger(179, send);
        assert(sends == 1);
    }

    {
        // A fresh press names a new id, which is owed again even though the
        // last one was already ended.
        ClientState cs;
        int sends = 0;
        auto send = [&] { ++sends; return true; };
        cs.end_refused_trigger(179, send);
        cs.end_refused_trigger(179, send);
        assert(sends == 1);
        assert(cs.refused_trigger_owed(180));
        cs.end_refused_trigger(180, send);
        assert(sends == 2);
        assert(cs.last_refused_instance == 180);
    }

    {
        // 0 is what no trigger decoded looks like (`send_client_end_ability`'s
        // own no-op), and is never owed.
        ClientState cs;
        int sends = 0;
        assert(!cs.refused_trigger_owed(0));
        cs.end_refused_trigger(0, [&] { ++sends; return true; });
        assert(sends == 0);
        assert(cs.last_refused_instance == 0);
    }

    {
        // A send that does not go out -- the component GUID is not ready
        // yet, or the reliable channel is full -- leaves the id owed, so the
        // next repeat tries again rather than giving up silently.
        ClientState cs;
        int sends = 0;
        bool goes_out = false;
        auto send = [&] { ++sends; return goes_out; };
        cs.end_refused_trigger(179, send);
        assert(sends == 1);
        assert(cs.last_refused_instance == 0);
        assert(cs.refused_trigger_owed(179));
        goes_out = true;
        cs.end_refused_trigger(179, send);
        assert(sends == 2);
        assert(cs.last_refused_instance == 179);
    }

    {
        // `init_sequences` -- the reset a fresh handshake on the same
        // endpoint runs (client_state.h, "A new handshake can reuse the
        // same UDP endpoint") -- clears last_refused_instance the same way
        // it already clears holding/hold_repeats, so a restarted client
        // that reuses a low ClientInstanceId is owed its refusal again
        // rather than finding it already "answered" by the last session.
        ClientState cs;
        int sends = 0;
        cs.end_refused_trigger(179, [&] { ++sends; return true; });
        assert(cs.last_refused_instance == 179);
        assert(!cs.refused_trigger_owed(179));
        // `refused_under`/`refused_until` (the last lock a trigger was
        // refused under, which de-duplicates the "cannot use" log line in
        // `world::lock_refusing_use`'s own caller) are not reset either, so
        // a reconnected client's first refusal under the same lock name and
        // expiry as the last session's could go unlogged.
        cs.refused_under = "Stunned";
        cs.refused_until = std::chrono::steady_clock::now() + std::chrono::seconds(5);

        cs.init_sequences(0, 0);
        assert(cs.last_refused_instance == 0);
        assert(cs.refused_trigger_owed(179));
        assert(cs.refused_under.empty());
        assert(cs.refused_until == std::chrono::steady_clock::time_point{});
    }

    {
        // When the drawn weapon set was last answered, for `WeaponSetPolicy`
        // (abilities/weapon_set_policy.h): a connection that has had no
        // answer is a day away from one, so a first swing of the other set
        // is not held back by the wait; one answered a moment ago is that
        // moment away; and a reconnect on the same endpoint starts over.
        ClientState cs;
        const auto now = std::chrono::steady_clock::now();
        assert(cs.since_weapon_set_answered(now) >= std::chrono::hours(1));
        cs.weapon_set_answered = now;
        assert(cs.since_weapon_set_answered(now + std::chrono::milliseconds(820)) == std::chrono::milliseconds(820));
        cs.init_sequences(0, 0);
        assert(!cs.weapon_set_answered);
        assert(cs.since_weapon_set_answered(now) >= std::chrono::hours(1));
    }

    std::puts("test_ability_refusal_gate: all passed");
    return 0;
}
