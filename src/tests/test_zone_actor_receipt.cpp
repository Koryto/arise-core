#include "features/combat/data/zone_actor_receipt.h"

#undef NDEBUG
#include <cassert>
#include <map>

int main() {
    using aoc::combat::remember_zone_actor;
    const aoc::combat::ZoneActorReceipt first{41, 9, 1200, 1000};
    std::map<uint64_t, uint32_t> shown{{9, 1200}};
    std::map<uint64_t, uint64_t> opened;
    assert(remember_zone_actor(first, 41, true, shown, opened));
    assert(opened.at(9) == 1000);

    // The connection disappears while spawn_class is outside its lock.
    assert(!remember_zone_actor(first, 41, false, shown, opened));
    assert(opened.size() == 1);

    // Same address, same field and even a reused channel on a new session:
    // the old completion still must not repopulate that session's map.
    opened.clear();
    shown.clear();
    shown.emplace(9, 1200);
    assert(!remember_zone_actor(first, 42, true, shown, opened));
    assert(opened.empty());
    auto restarted = first;
    restarted.ticket = 42;
    restarted.actor = 1001;
    assert(remember_zone_actor(restarted, 42, true, shown, opened));
    assert(opened.at(9) == 1001);

    // A field closes before its queued open finishes.
    shown.erase(9);
    opened.erase(9);
    assert(!remember_zone_actor(restarted, 42, true, shown, opened));
    assert(opened.empty());

    // A retry owns a different channel; its stale predecessor cannot win.
    shown.emplace(9, 1201);
    assert(!remember_zone_actor(restarted, 42, true, shown, opened));
    restarted.channel = 1201;
    assert(remember_zone_actor(restarted, 42, true, shown, opened));
    assert(opened.at(9) == 1001);
    auto failed = restarted;
    failed.actor = 0;
    assert(!remember_zone_actor(failed, 42, true, shown, opened));
    assert(opened.at(9) == 1001);
}
