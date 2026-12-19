// Unit tests for aoc::world::HateReverseIndex and NpcAggro O(1) hated_by_any / holding parity.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "world/hate_reverse_index.h"
#include "world/npc_aggro.h"

#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    using namespace aoc::world;

    // 1. Direct HateReverseIndex lifecycle (add, idempotency, remove, remove_actor, remove_target).
    {
        HateReverseIndex idx;
        assert(!idx.hated_by_any("alice"));
        assert(idx.actors_hating("alice").empty());

        idx.add(20, "alice");
        idx.add(10, "alice");
        idx.add(10, "alice");  // idempotent
        idx.add(10, "bob");
        assert(idx.hated_by_any("alice"));
        assert(idx.hated_by_any("bob"));
        assert((idx.actors_hating("alice") == std::vector<uint64_t>{10, 20}));
        assert((idx.actors_hating("bob") == std::vector<uint64_t>{10}));

        idx.remove(10, "alice");
        assert(idx.hated_by_any("alice"));
        assert((idx.actors_hating("alice") == std::vector<uint64_t>{20}));

        idx.remove_actor(20);
        assert(!idx.hated_by_any("alice"));
        assert(idx.hated_by_any("bob"));

        idx.remove_target("bob");
        assert(!idx.hated_by_any("bob"));
        assert(idx.target_count() == 0);
    }

    // 2. End-to-end NpcAggro integration across add_hate, add_healing, taunt, drop_target,
    //    prune_hate, calm, forget, and forget_player.
    {
        NpcAggro aggro;
        const auto t0 = NpcAggro::Clock::now();

        aggro.add_hate(100, "p1", 50.0f, 50.0f, t0);
        aggro.add_healing(100, "healer", 20.0f, 10.0f, t0);
        aggro.taunt(200, "tank", t0, t0 + std::chrono::seconds(8));
        aggro.add_hate(200, "p1", 10.0f, 10.0f, t0);

        assert(aggro.hated_by_any("p1"));
        assert(aggro.hated_by_any("healer"));
        assert(aggro.hated_by_any("tank"));
        assert((aggro.holding("p1") == std::vector<uint64_t>{100, 200}));

        aggro.drop_target(100, "p1");
        assert(aggro.hated_by_any("p1"));
        assert((aggro.holding("p1") == std::vector<uint64_t>{200}));

        aggro.prune_hate(100, [](const std::string& k) { return k != "healer"; });
        assert(!aggro.hated_by_any("healer"));

        aggro.calm(200);
        assert(!aggro.hated_by_any("p1"));
        assert(!aggro.hated_by_any("tank"));

        aggro.add_hate(300, "p2", 10.0f, 10.0f, t0);
        aggro.add_hate(400, "p2", 10.0f, 10.0f, t0);
        aggro.forget_player("p2");
        assert(!aggro.hated_by_any("p2"));
        assert(aggro.holding("p2").empty());
    }

    std::puts("test_hate_reverse_index: ok");
    return 0;
}
