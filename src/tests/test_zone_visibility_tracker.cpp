// Unit tests for aoc::combat::ZoneVisibilityTracker and creature-zone PvP force capture exclusion.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "features/combat/data/zone_tick_planner.h"
#include "features/combat/data/zone_visibility_tracker.h"
#include "world/lingering_zones.h"

#include <cassert>
#include <chrono>
#include <cstdio>

namespace {

using namespace aoc;
using namespace std::chrono;

abilities::LingeringZone make_zone(uint64_t id, const char* name) {
    abilities::LingeringZone z;
    z.id = id;
    z.name = name;
    z.actor = "BP_TestZone";
    z.lifetime = 10.0;
    z.tick = 1.0;
    z.radius = 500.0;
    return z;
}

}  // namespace

int main() {
    // 1. ZoneVisibilityTracker close pass skips empty and unchanged clean passes,
    //    re-arms on topology revision change, shown-count change, or deferred bubbles.
    {
        combat::ZoneVisibilityTracker tracker;
        assert(!tracker.needs_close_pass(0, 0));
        assert(tracker.needs_close_pass(1, 3));

        tracker.record_close_pass(1, 3, /*had_deferred_bubbles=*/false);
        assert(!tracker.needs_close_pass(1, 3));
        assert(tracker.needs_close_pass(2, 3));  // a zone expired or appeared
        assert(tracker.needs_close_pass(1, 4));  // a client added a shown entry directly

        // Deferred bubble open must keep close pass active until drained.
        tracker.record_close_pass(2, 2, /*had_deferred_bubbles=*/true);
        assert(tracker.needs_close_pass(2, 2));

        tracker.record_close_pass(2, 1, /*had_deferred_bubbles=*/false);
        assert(!tracker.needs_close_pass(2, 1));
        assert(!tracker.needs_close_pass(2, 0));

        tracker.reset();
        assert(tracker.needs_close_pass(2, 1));
    }

    // 2. ZoneVisibilityTracker erupt pass skips when all shown zones are erupted,
    //    skips clean delayed-FX-only shown zones, and retries when sends are pending.
    {
        combat::ZoneVisibilityTracker tracker;
        assert(!tracker.needs_erupt_pass(1, 0, 0));
        assert(!tracker.needs_erupt_pass(1, 4, 4));
        assert(tracker.needs_erupt_pass(1, 4, 3));

        // Non-delayed zone failed to send because open has not drained -> retry next tick.
        tracker.record_erupt_pass(1, 4, 3, /*any_pending_retry=*/true);
        assert(tracker.needs_erupt_pass(1, 4, 3));

        // Only delayed-tracking-FX zones remain unerupted -> clean until state changes.
        tracker.record_erupt_pass(1, 4, 3, /*any_pending_retry=*/false);
        assert(!tracker.needs_erupt_pass(1, 4, 3));
        assert(tracker.needs_erupt_pass(2, 4, 3));
        assert(tracker.needs_erupt_pass(1, 5, 3));
        assert(tracker.needs_erupt_pass(1, 4, 2));
    }

    // 3. Creature zones NEVER need PvP force capture, and owner-filtered checks ignore other owners.
    {
        world::LingeringZones zones;
        const auto t0 = world::ZoneClock::now();
        const auto rec = make_zone(101, "CreatureOoze");

        world::ZoneStand creature_stand;
        creature_stand.creature = true;
        const auto* cz = zones.place(1, "npc-goblin-shaman-1", rec, 0, 0, 0, 0, t0, creature_stand);
        assert(cz != nullptr);
        assert(zones.topology_revision() == 1);
        assert(!cz->needs_pvp_force_capture(t0));
        assert(!cz->needs_pvp_force_capture(t0 + seconds(5)));
        assert(!zones.has_uncaptured_pvp_force(t0 + seconds(5)));
        assert(!combat::ZoneTickPlanner::needs_pvp_force_capture(false, zones, t0 + seconds(5)));
        assert(!combat::ZoneTickPlanner::needs_pvp_force_capture(false, zones, t0 + seconds(5), "player-1"));

        // Player zone needs capture ONLY for its owner (or when no owner hint is supplied).
        const auto* pz = zones.place(2, "player-1", rec, 0, 0, 0, 0, t0 + seconds(1));
        assert(pz != nullptr);
        assert(zones.topology_revision() == 2);
        assert(!combat::ZoneTickPlanner::needs_pvp_force_capture(false, zones, t0, "player-1"));
        assert(combat::ZoneTickPlanner::needs_pvp_force_capture(false, zones, t0 + seconds(1), "player-1"));
        assert(!combat::ZoneTickPlanner::needs_pvp_force_capture(false, zones, t0 + seconds(1), "player-2"));
        assert(combat::ZoneTickPlanner::needs_pvp_force_capture(false, zones, t0 + seconds(1)));

        zones.capture_pvp_force("player-1", t0 + seconds(1), true);
        assert(!combat::ZoneTickPlanner::needs_pvp_force_capture(false, zones, t0 + seconds(1), "player-1"));
        assert(!combat::ZoneTickPlanner::needs_pvp_force_capture(false, zones, t0 + seconds(1)));

        // Advance past expiry bumps topology_revision.
        (void)zones.advance(t0 + seconds(20));
        assert(zones.standing() == 0);
        assert(zones.topology_revision() == 3);
    }

    std::puts("test_zone_visibility_tracker: ok");
    return 0;
}
