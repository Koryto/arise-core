// Edge cases, boundaries, invariants, and multi-trigger transitions for pending hit release logic.
#include "net/connection/pending_hit_release.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::net::hit_is_last_trigger_use;
using aoc::net::release_stranded_awaiting_hits;

namespace {

ClientState::PendingHit make_hit(int32_t instance, bool awaits) {
    ClientState::PendingHit h;
    h.instance = instance;
    h.awaits_branch = awaits;
    return h;
}

ClientState::PendingHit make_populated_hit(int32_t instance, bool awaits) {
    ClientState::PendingHit h;
    h.due = std::chrono::steady_clock::time_point(std::chrono::milliseconds(12345));
    h.target = 0xCAFEBABEDEADULL;
    h.ability_id = 88888ULL;
    h.damage = 500;
    h.shot = 3;
    h.shots = 6;
    h.hit_key = 4;
    h.planned = 2.5;
    h.awaits_branch = awaits;
    h.instance = instance;
    h.montage = 0.75f;
    h.charge = 0.5f;
    h.depth = 1;
    h.projectile = 202;
    h.animation = 2;
    h.on_self = true;
    h.moves_nothing = true;
    h.extra_hit = 77777ULL;
    h.reaim = true;
    h.from_release = true;
    return h;
}

}  // namespace

int main() {
    // Group 1: `hit_is_last_trigger_use` asymmetry: zero last_trigger matches any hit, but zero hit does not match non-zero trigger.
    assert(!hit_is_last_trigger_use(0, 1));
    assert(!hit_is_last_trigger_use(0, 5));
    assert(!hit_is_last_trigger_use(0, -1));
    assert(!hit_is_last_trigger_use(0, INT32_MIN));
    assert(!hit_is_last_trigger_use(0, INT32_MAX));

    // Group 2: `hit_is_last_trigger_use` negative instances, directional mismatches, and sign flips.
    assert(hit_is_last_trigger_use(-1, -1));
    assert(hit_is_last_trigger_use(-100, -100));
    assert(hit_is_last_trigger_use(-1, 0));
    assert(!hit_is_last_trigger_use(-1, 1));
    assert(!hit_is_last_trigger_use(1, -1));
    assert(!hit_is_last_trigger_use(-5, -6));
    assert(!hit_is_last_trigger_use(2, 1));
    assert(!hit_is_last_trigger_use(1, 2));

    // Group 3: `hit_is_last_trigger_use` extreme 32-bit signed integer limits (INT32_MIN and INT32_MAX).
    assert(hit_is_last_trigger_use(INT32_MIN, INT32_MIN));
    assert(hit_is_last_trigger_use(INT32_MAX, INT32_MAX));
    assert(!hit_is_last_trigger_use(INT32_MIN, INT32_MAX));
    assert(!hit_is_last_trigger_use(INT32_MAX, INT32_MIN));
    assert(hit_is_last_trigger_use(INT32_MIN, 0));
    assert(hit_is_last_trigger_use(INT32_MAX, 0));

    // Group 4: `release_stranded_awaiting_hits` empty queue boundary is a no-op across varied trigger values.
    {
        std::vector<ClientState::PendingHit> pending;
        release_stranded_awaiting_hits(pending, 0);
        assert(pending.empty());
        release_stranded_awaiting_hits(pending, 10);
        assert(pending.empty());
        release_stranded_awaiting_hits(pending, -1);
        assert(pending.empty());
        assert(pending.size() == 0);
    }

    // Group 5: `release_stranded_awaiting_hits` directional inequality: hit instance greater than new trigger instance.
    {
        std::vector<ClientState::PendingHit> pending{make_hit(25, true)};
        release_stranded_awaiting_hits(pending, 15);
        assert(!pending[0].awaits_branch);
        assert(pending[0].instance == 25);
    }

    // Group 6: `release_stranded_awaiting_hits` zero instance transitions and matching.
    {
        std::vector<ClientState::PendingHit> pending{make_hit(0, true)};
        release_stranded_awaiting_hits(pending, 10);
        assert(!pending[0].awaits_branch);
        assert(pending[0].instance == 0);
    }
    {
        std::vector<ClientState::PendingHit> pending{make_hit(0, true)};
        release_stranded_awaiting_hits(pending, 0);
        assert(pending[0].awaits_branch);
        assert(pending[0].instance == 0);
    }
    {
        std::vector<ClientState::PendingHit> pending{make_hit(10, true)};
        release_stranded_awaiting_hits(pending, 0);
        assert(!pending[0].awaits_branch);
        assert(pending[0].instance == 10);
    }

    // Group 7: `release_stranded_awaiting_hits` negative instances and extreme integer boundaries.
    {
        std::vector<ClientState::PendingHit> pending{make_hit(-1, true)};
        release_stranded_awaiting_hits(pending, -1);
        assert(pending[0].awaits_branch);
    }
    {
        std::vector<ClientState::PendingHit> pending{make_hit(-1, true)};
        release_stranded_awaiting_hits(pending, 1);
        assert(!pending[0].awaits_branch);
    }
    {
        std::vector<ClientState::PendingHit> pending{make_hit(INT32_MIN, true)};
        release_stranded_awaiting_hits(pending, INT32_MIN);
        assert(pending[0].awaits_branch);
        release_stranded_awaiting_hits(pending, INT32_MAX);
        assert(!pending[0].awaits_branch);
    }
    {
        std::vector<ClientState::PendingHit> pending{make_hit(INT32_MAX, true)};
        release_stranded_awaiting_hits(pending, INT32_MAX);
        assert(pending[0].awaits_branch);
        release_stranded_awaiting_hits(pending, INT32_MIN);
        assert(!pending[0].awaits_branch);
    }

    // Group 8: `release_stranded_awaiting_hits` homogeneous queues: all matching retained, all non-awaiting untouched.
    {
        std::vector<ClientState::PendingHit> pending{
            make_hit(42, true), make_hit(42, true), make_hit(42, true)};
        release_stranded_awaiting_hits(pending, 42);
        assert(pending.size() == 3);
        assert(pending[0].awaits_branch);
        assert(pending[1].awaits_branch);
        assert(pending[2].awaits_branch);
    }
    {
        std::vector<ClientState::PendingHit> pending{
            make_hit(10, false), make_hit(20, false), make_hit(30, false),
            make_hit(0, false),  make_hit(-5, false)};
        release_stranded_awaiting_hits(pending, 20);
        assert(pending.size() == 5);
        assert(!pending[0].awaits_branch);
        assert(!pending[1].awaits_branch);
        assert(!pending[2].awaits_branch);
        assert(!pending[3].awaits_branch);
        assert(!pending[4].awaits_branch);
    }

    // Group 9: `release_stranded_awaiting_hits` field preservation: non-interference with all other PendingHit members.
    {
        std::vector<ClientState::PendingHit> pending{make_populated_hit(7, true)};
        release_stranded_awaiting_hits(pending, 8);
        assert(!pending[0].awaits_branch);
        assert(pending[0].instance == 7);
        assert((pending[0].due == std::chrono::steady_clock::time_point(std::chrono::milliseconds(12345))));
        assert(pending[0].target == 0xCAFEBABEDEADULL);
        assert(pending[0].ability_id == 88888ULL);
        assert(pending[0].damage == 500);
        assert(pending[0].shot == 3);
        assert(pending[0].shots == 6);
        assert(pending[0].hit_key == 4);
        assert(pending[0].planned == 2.5);
        assert(pending[0].montage == 0.75f);
        assert(pending[0].charge == 0.5f);
        assert(pending[0].depth == 1);
        assert(pending[0].projectile == 202);
        assert(pending[0].animation == 2);
        assert(pending[0].on_self);
        assert(pending[0].moves_nothing);
        assert(pending[0].extra_hit == 77777ULL);
        assert(pending[0].reaim);
        assert(pending[0].from_release);
    }

    // Group 10: `release_stranded_awaiting_hits` idempotence: consecutive invocations with same trigger produce identical state.
    {
        std::vector<ClientState::PendingHit> pending{
            make_hit(100, true), make_hit(200, true), make_hit(100, false)};
        release_stranded_awaiting_hits(pending, 200);
        assert(!pending[0].awaits_branch);
        assert(pending[1].awaits_branch);
        assert(!pending[2].awaits_branch);

        // Second pass: state is unchanged.
        release_stranded_awaiting_hits(pending, 200);
        assert(!pending[0].awaits_branch);
        assert(pending[1].awaits_branch);
        assert(!pending[2].awaits_branch);
    }

    // Group 11: `release_stranded_awaiting_hits` sequential multi-trigger transitions across multiple ability casts.
    {
        std::vector<ClientState::PendingHit> pending{
            make_hit(10, true), make_hit(20, true), make_hit(30, true)};

        // Trigger 20 takes the slot: instances 10 and 30 are stranded.
        release_stranded_awaiting_hits(pending, 20);
        assert(!pending[0].awaits_branch);
        assert(pending[1].awaits_branch);
        assert(!pending[2].awaits_branch);

        // Trigger 30 takes the slot: instance 20 is now stranded.
        // Instance 30 was already cleared and does NOT re-await.
        release_stranded_awaiting_hits(pending, 30);
        assert(!pending[0].awaits_branch);
        assert(!pending[1].awaits_branch);
        assert(!pending[2].awaits_branch);
    }

    // Group 12: `release_stranded_awaiting_hits` relative ordering and element identity preservation in interleaved queue.
    {
        std::vector<ClientState::PendingHit> pending{
            make_hit(50, true),  make_hit(60, false), make_hit(50, false),
            make_hit(70, true),  make_hit(60, true),  make_hit(50, true)};
        release_stranded_awaiting_hits(pending, 50);

        assert(pending.size() == 6);
        assert(pending[0].instance == 50);
        assert(pending[0].awaits_branch);
        assert(pending[1].instance == 60);
        assert(!pending[1].awaits_branch);
        assert(pending[2].instance == 50);
        assert(!pending[2].awaits_branch);
        assert(pending[3].instance == 70);
        assert(!pending[3].awaits_branch);
        assert(pending[4].instance == 60);
        assert(!pending[4].awaits_branch);
        assert(pending[5].instance == 50);
        assert(pending[5].awaits_branch);
    }

    std::cout << "test_pending_hit_release_edges: ok\n";
    return 0;
}
