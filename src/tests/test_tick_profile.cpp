// The combat loop's profile and the dev tools' "load" block (features/metrics/data/tick_profile.h,
// features/metrics/net/server_load.h), with a hand-made clock:
//  - TickProfile's spread over hand-timed passes, its window, and nothing while off;
//  - a profile switched on in the middle of a pass records whole passes only;
//  - CreatureTally puts each creature in one tier, and the "load" block carries the spread, the parts, the tiers and
//    the warning when the p95 pass works more than half the tick;
//  - a ServerLoad switched off records nothing;
//  - the work between two passes (`ServerLoad::between`: inbound, upkeep) is counted in arise_tick_part_seconds_total
//    and kept out of the pass's window and its spike line.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/metrics/data/server_metrics.h"
#include "features/metrics/data/tick_profile.h"
#include "features/metrics/net/server_load.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <thread>

using aoc::metrics::TickPart;
using aoc::metrics::TickProfile;
using namespace std::chrono_literals;

int main() {
    {   // the spread over passes, and nothing while off
        TickProfile off;
        const TickProfile::Clock::time_point t0{};
        off.begin(t0);
        off.lap(TickPart::Ai, t0 + 1ms);
        off.end(t0 + 2ms);
        assert(off.passes() == 0 && off.total().max_ms == 0);

        TickProfile on;
        on.enable(true);
        // Passes 1..100 ms long, AI the first half of each, the network the rest.
        auto t = t0;
        for (int i = 1; i <= 100; ++i) {
            on.begin(t);
            on.lap(TickPart::Ai, t + std::chrono::microseconds(500 * i));
            on.lap(TickPart::Network, t + std::chrono::milliseconds(i));
            on.end(t + std::chrono::milliseconds(i));
            t += 200ms;
        }
        assert(on.passes() == 100);
        const auto total = on.total();
        assert(std::abs(total.p50_ms - 50) < 1e-6 && std::abs(total.p95_ms - 95) < 1e-6 && std::abs(total.max_ms - 100) < 1e-6);
        assert(std::abs(total.mean_ms - 50.5) < 1e-6);
        assert(std::abs(on.part(TickPart::Ai).p95_ms - 47.5) < 1e-6);
        assert(on.part(TickPart::Population).max_ms == 0);
        // The window keeps the last kWindow passes.
        for (size_t i = 0; i < TickProfile::kWindow; ++i) {
            on.begin(t);
            on.end(t + 1ms);
            t += 20ms;
        }
        assert(on.passes() == TickProfile::kWindow && std::abs(on.total().max_ms - 1) < 1e-6);
        assert(std::string(aoc::metrics::tick_part_name(TickPart::Ai)) == "ai");
    }

    {   // a profile switched on in the middle of a pass records whole passes only
        TickProfile p;
        const TickProfile::Clock::time_point t0{};
        p.begin(t0);                     // off: not begun
        p.enable(true);
        p.lap(TickPart::Ai, t0 + 5ms);
        p.end(t0 + 6ms);
        assert(p.passes() == 0);
        p.begin(t0 + 10ms);
        p.lap(TickPart::Ai, t0 + 11ms);
        p.end(t0 + 12ms);
        assert(p.passes() == 1 && std::abs(p.total().max_ms - 2) < 1e-6);
        // Switched off mid-pass: that pass is dropped too.
        p.begin(t0 + 20ms);
        p.enable(false);
        p.end(t0 + 30ms);
        assert(p.passes() == 1);
    }

    {   // the creatures by tier: one tier each
        using Walk = aoc::metrics::CreatureTally::Walk;
        aoc::metrics::CreatureTally tally;
        tally.add(false, false, Walk::None, true);            // dead, whoever would ask it
        tally.add(true, true, Walk::Walking, true);           // a grudge outranks its chase
        tally.add(true, false, Walk::Returning, false);       // walking home
        tally.add(true, false, Walk::Walking, false);         // a GM's walk
        tally.add(true, false, Walk::None, true);             // the notice scan asks it: idle
        tally.add(true, false, Walk::None, false);            // nobody within its senses
        tally.add(true, false, Walk::None, false);
        const auto& tiers = tally.tiers();
        assert(tiers.total == 7 && tiers.dead == 1 && tiers.alive == 6);
        assert(tiers.combat == 1 && tiers.returning == 1 && tiers.walking == 1 && tiers.idle == 1);
        assert(tiers.asleep() == 2);
    }

    {   // the "load" block
        aoc::metrics::ServerLoad load;
        assert(!load.enabled());
        load.begin(aoc::metrics::ServerLoad::Clock::now());
        load.lap(TickPart::Ai);
        load.end();
        assert(load.profile().passes() == 0);   // off: nothing recorded
        load.enable(true);
        load.begin(aoc::metrics::ServerLoad::Clock::now());
        load.lap(TickPart::Ai);
        load.lap(TickPart::Network);
        load.end();
        assert(load.profile().passes() == 1);

        aoc::metrics::CreatureTiers tiers;
        tiers.total = 10;
        tiers.alive = 8;
        tiers.dead = 2;
        tiers.idle = 3;
        tiers.population = 9;
        const auto block = load.json(16ms, tiers);
        assert(block.at("ticks") == 1 && block.at("tick_ms") == 16.0);
        assert(block.at("tick").contains("p95") && block.at("parts").size() == aoc::metrics::kTickParts);
        assert(block.at("parts").contains("ai") && block.at("parts").contains("network"));
        assert(block.at("creatures").at("asleep") == 5 && block.at("creatures").at("population") == 9);
        // A real pass here takes microseconds: no warning.
        assert(block.at("warning").is_null());

        // A pass that works more than half its tick is warned about: `ServerLoad` reads the real clock, so the pass
        // sleeps 2 ms of a 1 ms tick.
        aoc::metrics::ServerLoad slow;
        slow.enable(true);
        slow.begin(aoc::metrics::ServerLoad::Clock::now());
        std::this_thread::sleep_for(2ms);
        slow.end();
        const auto warned = slow.json(1ms, tiers);
        assert(warned.at("warning").is_string());
    }

    {   // a spike: a pass over 150 ms is said once, with its parts; another inside 10 s is counted into the next line
        aoc::metrics::ServerLoad load;
        const auto t0 = aoc::metrics::ServerLoad::Clock::now();
        load.begin(t0);
        load.end(t0 + 100ms);
        assert(load.last_spike().empty());
        load.begin(t0 + 1s);
        load.end(t0 + 1s + 400ms);
        assert(load.last_spike().find("took 400 ms") != std::string::npos);
        load.begin(t0 + 2s);
        load.end(t0 + 2s + 300ms);
        assert(load.last_spike().find("took 400 ms") != std::string::npos);   // inside 10 s: counted, not said
        load.begin(t0 + 20s);
        load.end(t0 + 20s + 200ms);
        assert(load.last_spike().find("took 200 ms") != std::string::npos &&
               load.last_spike().find("1 more over 150 ms") != std::string::npos);
        std::cout << "  [ok] a pass over 150 ms is logged with its parts, at most once in 10 s\n";
    }

    {   // a pass longer than the tick: its parts are counted a second time, as what the slow passes are made of
        using aoc::metrics::ServerLoad;
        auto& slow = aoc::metrics::g_metrics.tick_slow_part_ns;
        const auto ai = static_cast<size_t>(TickPart::Ai);
        const auto before = slow[ai].load();
        ServerLoad load;
        const auto t0 = ServerLoad::Clock::now();
        load.begin(t0);
        load.lap(TickPart::Ai);
        load.end(t0 + 2ms);                     // an ordinary pass
        assert(slow[ai].load() == before);
        const auto began = ServerLoad::Clock::now() - 20ms;   // 20 ms of creature AI already done
        load.begin(began);
        load.lap(TickPart::Ai);
        load.end(began + 20ms);
        assert(slow[ai].load() - before >= 20'000'000);
        assert(load.last_spike().empty());    // slow, not a spike
        std::cout << "  [ok] the parts of a pass over 16 ms are counted in arise_tick_slow_part_seconds_total\n";
    }

    {   // between two passes: counted, never in a pass
        using aoc::metrics::ServerLoad;
        auto& counter = aoc::metrics::g_metrics.tick_part_ns;
        const auto inbound_before = counter[static_cast<size_t>(TickPart::Inbound)].load();
        const auto upkeep_before = counter[static_cast<size_t>(TickPart::Upkeep)].load();
        ServerLoad load;
        load.enable(true);
        auto since = ServerLoad::Clock::now() - 5ms;   // 5 ms of datagrams already handled
        since = ServerLoad::between(TickPart::Inbound, since);
        std::this_thread::sleep_for(2ms);
        const auto after = ServerLoad::between(TickPart::Upkeep, since);
        assert(after >= since + 2ms);
        assert(counter[static_cast<size_t>(TickPart::Inbound)].load() - inbound_before >= 5'000'000);
        assert(counter[static_cast<size_t>(TickPart::Upkeep)].load() - upkeep_before >= 2'000'000);
        assert(load.profile().passes() == 0 && load.last_spike().empty());
        assert(std::string(aoc::metrics::tick_part_name(TickPart::Inbound)) == "inbound");
        assert(std::string(aoc::metrics::tick_part_name(TickPart::Upkeep)) == "upkeep");
        std::cout << "  [ok] the work between two passes is counted as inbound and upkeep, outside every pass\n";
    }

    std::cout << "test_tick_profile: all passed\n";
    return 0;
}
