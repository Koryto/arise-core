// Configurable domain tick rates, tick intervals, and manual advance stepping for the simulation world clock.
#include "world/simulation/world_clock.h"
#include <chrono>
#include <cstdint>
#include <iostream>
#include <limits>
#undef NDEBUG
#include <cassert>

using aoc::world::simulation::TickConfig;
using aoc::world::simulation::WorldClock;

int main() {
    // Default tick rates for the 4 timing domains match MMO-standard architecture.
    TickConfig default_cfg;
    assert(default_cfg.simulation_hz == 30);
    assert(default_cfg.replication_hz == 20);
    assert(default_cfg.movement_hz == 30);
    assert(default_cfg.persistence_hz == 1);

    // Zero frequency returns zero duration without dividing by zero.
    const auto zero_interval = WorldClock::interval_us(0);
    assert(zero_interval == std::chrono::microseconds::zero());
    assert(zero_interval.count() == 0);
    assert(zero_interval == std::chrono::microseconds(0));

    // Frequencies just above zero and the configured domain rates compute exact microsecond intervals.
    const auto persistence_interval = WorldClock::interval_us(default_cfg.persistence_hz);
    assert(persistence_interval == std::chrono::microseconds(1'000'000));
    assert(persistence_interval.count() == 1'000'000);
    assert(WorldClock::interval_us(1) == std::chrono::microseconds(1'000'000));

    const auto replication_interval = WorldClock::interval_us(default_cfg.replication_hz);
    assert(replication_interval == std::chrono::microseconds(50'000));
    assert(replication_interval.count() == 50'000);
    assert(WorldClock::interval_us(20) == std::chrono::microseconds(50'000));

    const auto simulation_interval = WorldClock::interval_us(default_cfg.simulation_hz);
    assert(simulation_interval == std::chrono::microseconds(33'333));
    assert(simulation_interval.count() == 33'333);

    const auto movement_interval = WorldClock::interval_us(default_cfg.movement_hz);
    assert(movement_interval == std::chrono::microseconds(33'333));
    assert(movement_interval.count() == 33'333);

    // Exact divisor frequencies compute integer-accurate microsecond intervals.
    assert(WorldClock::interval_us(2).count() == 500'000);
    assert(WorldClock::interval_us(4).count() == 250'000);
    assert(WorldClock::interval_us(5).count() == 200'000);
    assert(WorldClock::interval_us(10).count() == 100'000);
    assert(WorldClock::interval_us(25).count() == 40'000);
    assert(WorldClock::interval_us(40).count() == 25'000);
    assert(WorldClock::interval_us(50).count() == 20'000);
    assert(WorldClock::interval_us(100).count() == 10'000);
    assert(WorldClock::interval_us(200).count() == 5'000);
    assert(WorldClock::interval_us(250).count() == 4'000);
    assert(WorldClock::interval_us(500).count() == 2'000);
    assert(WorldClock::interval_us(1'000).count() == 1'000);

    // Non-divisor frequencies truncate towards zero according to integer division rules.
    assert(WorldClock::interval_us(3).count() == 333'333);
    assert(WorldClock::interval_us(6).count() == 166'666);
    assert(WorldClock::interval_us(7).count() == 142'857);
    assert(WorldClock::interval_us(11).count() == 90'909);
    assert(WorldClock::interval_us(13).count() == 76'923);
    assert(WorldClock::interval_us(60).count() == 16'666);
    assert(WorldClock::interval_us(120).count() == 8'333);
    assert(WorldClock::interval_us(144).count() == 6'944);
    assert(WorldClock::interval_us(240).count() == 4'166);

    // Mathematical relationship confirms interval satisfies the fundamental integer division invariant.
    const uint32_t test_frequencies[] = {
        1, 2, 3, 7, 11, 13, 20, 30, 60, 100, 144, 1000, 33333, 500000, 999999, 1000000
    };
    for (const uint32_t f : test_frequencies) {
        const int64_t us = WorldClock::interval_us(f).count();
        assert(us * static_cast<int64_t>(f) <= 1'000'000LL);
        assert((us + 1) * static_cast<int64_t>(f) > 1'000'000LL);
    }

    // Frequencies around and exceeding 1 MHz transition from 1 microsecond to zero.
    assert(WorldClock::interval_us(500'000).count() == 2);
    assert(WorldClock::interval_us(999'999).count() == 1);
    assert(WorldClock::interval_us(1'000'000).count() == 1);
    assert(WorldClock::interval_us(1'000'001).count() == 0);
    assert(WorldClock::interval_us(2'000'000).count() == 0);
    assert(WorldClock::interval_us(std::numeric_limits<uint32_t>::max()).count() == 0);

    // WorldClock manual advance starts at zero and advancing by zero is an identity.
    WorldClock clock;
    assert(clock.test_advance_ms() == 0);
    clock.advance_test_ms(0);
    assert(clock.test_advance_ms() == 0);

    // Sequential manual advances accumulate additively across multiple steps.
    clock.advance_test_ms(50);
    assert(clock.test_advance_ms() == 50);

    clock.advance_test_ms(33);
    assert(clock.test_advance_ms() == 83);

    clock.advance_test_ms(17);
    assert(clock.test_advance_ms() == 100);

    clock.advance_test_ms(900);
    assert(clock.test_advance_ms() == 1'000);

    // Simulating discrete 33 ms ticks advances the clock deterministically across iterations.
    WorldClock sim_clock;
    const uint64_t tick_step_ms = 33;
    for (uint64_t step = 1; step <= 10; ++step) {
        sim_clock.advance_test_ms(tick_step_ms);
        assert(sim_clock.test_advance_ms() == step * tick_step_ms);
    }
    assert(sim_clock.test_advance_ms() == 330);

    // Const accessors preserve state and independent clock instances do not share advance counters.
    const WorldClock& const_ref = sim_clock;
    assert(const_ref.test_advance_ms() == 330);

    WorldClock clock_a;
    WorldClock clock_b;
    assert(clock_a.test_advance_ms() == 0);
    assert(clock_b.test_advance_ms() == 0);

    clock_a.advance_test_ms(125);
    assert(clock_a.test_advance_ms() == 125);
    assert(clock_b.test_advance_ms() == 0);

    clock_b.advance_test_ms(250);
    assert(clock_a.test_advance_ms() == 125);
    assert(clock_b.test_advance_ms() == 250);

    // Values just before and after the 64-bit unsigned limit wrap according to standard modular arithmetic.
    WorldClock wrap_clock;
    const uint64_t max_u64 = std::numeric_limits<uint64_t>::max();

    wrap_clock.advance_test_ms(max_u64 - 1);
    assert(wrap_clock.test_advance_ms() == max_u64 - 1);

    wrap_clock.advance_test_ms(1);
    assert(wrap_clock.test_advance_ms() == max_u64);

    wrap_clock.advance_test_ms(1);
    assert(wrap_clock.test_advance_ms() == 0);

    wrap_clock.advance_test_ms(42);
    assert(wrap_clock.test_advance_ms() == 42);

    std::cout << "test_simulation_world_clock: TickConfig domain rates, interval_us division and limits, and deterministic manual advance\n";
    return 0;
}
