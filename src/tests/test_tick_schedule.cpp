// util::TickSchedule (#34): a fixed cadence that does not stretch with the work a pass does, skips
// rather than bursts after an overrun, leaves a rest after every pass however long it was -- and no more than
// the rest once the deadline is gone -- and totals the skips for a throttled log line. Every time point is made here, so nothing depends on the machine's clock
// or speed. The last check pins combat_loop to it.
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "util/tick_schedule.h"

namespace {

using aoc::util::TickSchedule;
using Clock = TickSchedule::Clock;
using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr auto kPeriod = milliseconds(16);
constexpr auto kRest = milliseconds(8);      // half a period, as combat_loop's kCombatRest is of kCombatTick
const Clock::time_point t0{seconds(1000)};   // any fixed origin

// One cycle of the loop: sleep until next(), a pass that costs `cost`, the pass's end. Returns when it ended.
Clock::time_point run_pass(TickSchedule& schedule, Clock::duration cost, TickSchedule::Pass* out = nullptr) {
    const auto began = schedule.next();
    const auto pass = schedule.begin(began);
    if (out) *out = pass;
    const auto ended = began + cost;
    schedule.end(ended);
    return ended;
}

// Passes that start on time stay on the grid start + k * period.
void on_time_passes_stay_on_the_grid() {
    TickSchedule schedule(kPeriod, kRest, t0);
    assert(schedule.next() == t0 + kPeriod);
    for (int k = 1; k <= 10; ++k) {
        const auto pass = schedule.begin(t0 + kPeriod * k);
        assert(pass.skipped == 0);
        assert(pass.late == Clock::duration::zero());
        assert(schedule.next() == t0 + kPeriod * (k + 1));
    }
}

// The defect: sleep_for(16 ms) after a 5 ms pass made the period 21 ms. Waiting for next() instead, a loop
// whose every pass costs 5 ms still runs its 100th pass at start + 100 * 16 ms.
void the_period_does_not_stretch_with_the_work() {
    TickSchedule schedule(kPeriod, kRest, t0);
    const auto work = milliseconds(5);
    auto now = t0;
    for (int k = 1; k <= 100; ++k) {
        now = schedule.next();          // sleep_until(next())
        const auto pass = schedule.begin(now);
        assert(pass.skipped == 0);
        now += work;                    // the pass itself
        schedule.end(now);
        assert(schedule.next() - now == kPeriod - work);   // so the sleep is the rest of the period
    }
    assert(now == t0 + kPeriod * 100 + work);
    assert(schedule.next() == t0 + kPeriod * 101);
}

// Waking a little late (the OS scheduler) is reported as late but moves no later deadline.
void a_late_wakeup_keeps_the_grid() {
    TickSchedule schedule(kPeriod, kRest, t0);
    const auto pass = schedule.begin(t0 + kPeriod + milliseconds(3));
    assert(pass.skipped == 0);
    assert(pass.late == milliseconds(3));
    assert(schedule.next() == t0 + kPeriod * 2);
}

// A pass that ran past whole deadlines does not get them back to back: they are skipped and the next pass is
// due on the first deadline still ahead.
void an_overrun_skips_rather_than_bursts() {
    TickSchedule schedule(kPeriod, kRest, t0);
    // Due at t0+16; begins 40 ms later, at t0+56: the deadlines at t0+32 and t0+48 are gone.
    const auto now = t0 + kPeriod + milliseconds(40);
    const auto pass = schedule.begin(now);
    assert(pass.skipped == 2);
    assert(pass.late == milliseconds(40));
    assert(schedule.next() == t0 + kPeriod * 4);   // t0+64, the first deadline after now
    assert(schedule.next() > now);
    // The pass after it is on time again.
    const auto after = schedule.begin(schedule.next());
    assert(after.skipped == 0);
    assert(schedule.next() == t0 + kPeriod * 5);
}

// Late by exactly whole periods: the pass takes the deadline it begins on; the ones before it are skipped.
void an_overrun_of_whole_periods() {
    TickSchedule schedule(kPeriod, kRest, t0);
    const auto now = t0 + kPeriod * 3;   // due at t0+16, begins on the deadline at t0+48
    const auto pass = schedule.begin(now);
    assert(pass.skipped == 2);
    assert(pass.late == kPeriod * 2);
    assert(schedule.next() == now + kPeriod);
}

// The overrun totals: nothing to say while the loop keeps up, at most one report per interval, the totals
// start over with each report.
void overruns_are_reported_throttled() {
    TickSchedule schedule(kPeriod, kRest, t0);
    const auto every = seconds(5);
    TickSchedule::Overrun out;

    // Keeping up for a while: never a report, however long.
    auto now = t0;
    for (int k = 0; k < 1000; ++k) {
        now = schedule.next();
        schedule.begin(now);
    }
    assert(now - t0 > every);
    assert(!schedule.take_overrun(now, every, out));

    // Two overruns: 2 ticks skipped at 40 ms late, then 5 at 90 ms late.
    schedule.begin(schedule.next() + milliseconds(40));
    schedule.begin(schedule.next() + milliseconds(90));
    now = schedule.next();
    schedule.begin(now);
    assert(schedule.take_overrun(now, every, out));
    assert(out.skipped == 2 + 5);
    assert(out.passes == 2);
    assert(out.worst_late == milliseconds(90));

    // Reported: the totals started over.
    assert(!schedule.take_overrun(now + seconds(60), every, out));

    // Another overrun right after the report waits out the interval, then is reported on its own.
    schedule.begin(schedule.next() + milliseconds(20));
    now = schedule.next();
    schedule.begin(now);
    assert(!schedule.take_overrun(now, every, out));
    const auto later = now + every;
    assert(schedule.take_overrun(later, every, out));
    assert(out.skipped == 1);
    assert(out.passes == 1);
    assert(out.worst_late == milliseconds(20));
}

// A pass that leaves the rest before the next deadline changes nothing: the cadence is the grid.
void a_pass_that_leaves_the_rest_keeps_the_cadence() {
    TickSchedule schedule(kPeriod, kRest, t0);
    for (int k = 1; k <= 100; ++k) {
        TickSchedule::Pass pass;
        const auto ended = run_pass(schedule, kPeriod - kRest, &pass);   // 8 ms of 16: exactly the rest is left
        assert(pass.skipped == 0);
        assert(ended == t0 + kPeriod * k + (kPeriod - kRest));
        assert(schedule.next() == t0 + kPeriod * (k + 1));
    }
}

// One that ends closer to the next deadline than the rest keeps that deadline and begins late, when the rest is
// over. Until 2026-11-23 it gave the deadline up for the one after it: a whole period for a pass 1 ms too long.
void a_pass_that_ends_too_close_begins_after_the_rest() {
    TickSchedule schedule(kPeriod, kRest, t0);
    const auto ended = run_pass(schedule, kPeriod - kRest + milliseconds(1));   // t0+16 to t0+25: 7 ms before t0+32
    assert(schedule.next() == ended + kRest);                                  // t0+33
    // The pass on t0+33 is the one of t0+32, 1 ms late: nothing skipped, and the grid is where it was.
    TickSchedule::Pass pass;
    run_pass(schedule, milliseconds(1), &pass);
    assert(pass.skipped == 0);
    assert(pass.late == milliseconds(1));
    assert(schedule.next() == t0 + kPeriod * 3);
    TickSchedule::Overrun out;
    assert(!schedule.take_overrun(t0 + seconds(10), seconds(5), out));
}

// The defect (live round of 2026-10-10): every pass cost about 42 ms, each began the moment the one before it
// ended, and client_mu_, which a pass holds, was never free for the receive path and the connections' upkeep.
// Until #34 a 16 ms sleep followed every pass. Now a pass is followed by the rest whatever it cost, and the
// deadlines it gave up are counted.
void an_overrunning_loop_still_rests_between_passes() {
    TickSchedule schedule(kPeriod, kRest, t0);
    const auto cost = milliseconds(42);
    auto ended = run_pass(schedule, cost);   // the first is on time
    uint64_t skipped = 0;
    const int passes = 200;
    for (int k = 0; k < passes; ++k) {
        assert(schedule.next() - ended == kRest);   // behind every time: the rest and no more
        // A pass every 50 ms against deadlines every 16: two or three of them go by per pass.
        TickSchedule::Pass pass;
        ended = run_pass(schedule, cost, &pass);
        assert(pass.skipped == 2 || pass.skipped == 3);
        assert(pass.late < kPeriod * 4);
        skipped += pass.skipped;
    }
    // Every deadline is either a pass's own or counted: none lost, none run twice.
    assert((skipped + passes + 1) * kPeriod <= ended - t0);
    assert(ended - t0 < (skipped + passes + 2) * kPeriod + cost);
}

// Whatever a pass costs, from nothing to five periods: the rest is kept and no more than the rest is waited
// once the deadline is gone, and a pass short enough to leave the rest is followed by the very next deadline.
void every_pass_length_leaves_the_rest() {
    for (auto cost = milliseconds(0); cost <= kPeriod * 5; cost += milliseconds(1)) {
        TickSchedule schedule(kPeriod, kRest, t0);
        const auto began = schedule.next();
        const auto ended = run_pass(schedule, cost);
        assert(schedule.next() - ended >= kRest);
        if (cost <= kPeriod - kRest) assert(schedule.next() == began + kPeriod);
        else assert(schedule.next() == ended + kRest);
    }
}

// The live case (2026-11-02, 45 players): passes of 11 ms. With half a tick of rest a pass begins every 19 ms;
// the queued loop's 2 ms keeps the 16. (Until 2026-11-23 the half tick gave up every second deadline: 31.)
void an_11_ms_pass_keeps_the_cadence_on_the_queued_rest() {
    const auto cost = milliseconds(11);
    const auto passes_in = [&](Clock::duration rest) {
        TickSchedule schedule(kPeriod, rest, t0);
        int passes = 0;
        while (schedule.next() < t0 + seconds(1)) {
            run_pass(schedule, cost);
            ++passes;
        }
        return passes;
    };
    assert(passes_in(kRest) == 52);               // every 19 ms from t0 + 16
    assert(passes_in(milliseconds(2)) == 62);     // every 16 ms: 1 s / 16 ms, the first due at t0 + 16
}

// Live's shape (2026-11-22, 130 players): most passes 8 ms, one in twenty 17 ms, 2 ms of rest. The long ones
// cost a late start each, not a tick: the loop keeps its 62 passes a second where it had 60.
void a_long_pass_in_twenty_costs_no_tick() {
    TickSchedule schedule(kPeriod, milliseconds(2), t0);
    int passes = 0;
    uint64_t skipped = 0;
    while (schedule.next() < t0 + seconds(1)) {
        TickSchedule::Pass pass;
        run_pass(schedule, milliseconds(passes % 20 == 19 ? 17 : 8), &pass);
        skipped += pass.skipped;
        ++passes;
    }
    assert(passes == 62);
    assert(skipped == 0);
}

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

// combat_loop waits for the schedule, not for a fixed sleep after its work, and tells it when a pass ended.
void the_combat_loop_runs_on_the_schedule() {
    const auto source = read_source(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/game_server.cpp");
    const auto begin = source.find("void GameServer::combat_loop() {");
    assert(begin != std::string::npos);
    const auto end = source.find("\nvoid GameServer::", begin + 1);
    assert(end != std::string::npos);
    const std::string_view body(source.data() + begin, end - begin);
    assert(body.find("TickSchedule schedule(kCombatTick, inbound_queued_ ? kQueuedRest : kCombatRest,") != std::string_view::npos);
    // On the precise sleep (util/precise_sleep.h): the standard one wakes on a timer interrupt on Windows, which
    // skipped one deadline in three on an empty server.
    assert(body.find("sleep.until(schedule.next());") != std::string_view::npos);
    assert(body.find("std::this_thread::sleep_until") == std::string_view::npos);
    assert(body.find("schedule.begin(tick_started);") != std::string_view::npos);
    assert(body.find("schedule.take_overrun(") != std::string_view::npos);
    assert(body.find("sleep_for") == std::string_view::npos);
    // The end of a pass is told once, after the try block the pass's lock lives in: the rest is time in which
    // client_mu_ is free.
    const auto locked = body.find("std::lock_guard<std::mutex> lk(client_mu_);");
    const auto caught = body.find("} catch (const std::exception& ex) {");
    const auto ended = body.find("schedule.end(std::chrono::steady_clock::now());");
    assert(locked != std::string_view::npos);
    assert(caught != std::string_view::npos);
    assert(ended != std::string_view::npos);
    assert(locked < caught);
    assert(caught < ended);
    assert(body.find("schedule.end(", ended + 1) == std::string_view::npos);
    // Half a tick: what makes the rest after an overrunning pass a whole tick on average, as it was until #34.
    assert(body.find("constexpr auto kCombatRest = kCombatTick / 2;") != std::string_view::npos);
    // With the inbound queue the rest is the drain's (drain_inbound_until), which handles every datagram before the next
    // pass anyway: 2 ms, so a pass of up to 14 ms keeps the 16 ms cadence instead of every one over 8 ms halving it.
    assert(body.find("constexpr auto kQueuedRest = std::chrono::milliseconds(2);") != std::string_view::npos);
}

}  // namespace

// `phased_due`: every key once a period, on phases spread over it, and a loop that fell behind does not burst to catch up.
void phased_turns_spread_over_the_period() {
    using namespace std::chrono_literals;
    const auto t0 = aoc::util::TickSchedule::Clock::time_point{} + 1h;
    const auto period = std::chrono::steady_clock::duration(100ms);
    std::vector<aoc::util::TickSchedule::Clock::time_point> due(600);
    std::vector<int> turns(600), per_pass;
    for (int pass = 0; pass < 60; ++pass) {   // one second of 60 Hz passes
        const auto now = t0 + pass * std::chrono::steady_clock::duration(16667us);
        int here = 0;
        for (size_t i = 0; i < due.size(); ++i)
            if (aoc::util::phased_due(due[i], "bot:Swarm" + std::to_string(i), now, period)) { ++turns[i]; ++here; }
        per_pass.push_back(here);
    }
    // Ten periods in a second, and the first turn at once: each key ten or eleven turns.
    for (const auto n : turns) assert(n >= 10 && n <= 11);
    // The first pass is everyone's first turn; from the second on they are spread.
    assert(per_pass[0] == 600);
    // Spread: no pass holds anything like all of them (600 in one pass is what this replaces).
    for (size_t pass = 1; pass < per_pass.size(); ++pass) assert(per_pass[pass] < 300);
    // Falling a whole second behind gives one turn, not ten.
    auto one = t0;
    assert(aoc::util::phased_due(one, "k", t0 + 1s, period) && !aoc::util::phased_due(one, "k", t0 + 1s, period));
}

// `next_on_phase`: the population period's passes, each on its own phase of a grid from the clock's epoch, never share
// a combat pass, and a late pass moves none of them -- `now + period` lined them all up behind the first slow pass.
void population_passes_keep_their_phases() {
    using namespace std::chrono_literals;
    const auto period = std::chrono::steady_clock::duration(200ms);
    const double phases[] = {aoc::util::kMonsterPopulationPhase, aoc::util::kRemotePlayersPhase, aoc::util::kWorldObjectsPhase,
                             aoc::util::kFoliagePhase, aoc::util::kGatherablesPhase};
    // Every one after `now`, at most a period ahead, and on its phase of the grid.
    const auto now = aoc::util::TickSchedule::Clock::time_point{} + 1h + 7ms;
    for (const double phase : phases) {
        const auto next = aoc::util::next_on_phase(now, period, phase);
        assert(next > now && next <= now + period);
        const auto offset = std::chrono::duration_cast<std::chrono::steady_clock::duration>(period * phase);
        assert((next.time_since_epoch() - offset) % period == std::chrono::steady_clock::duration::zero());
    }
    // All five come due on a 60 Hz loop that ran one 80 ms pass: each falls on a pass of its own, every period.
    std::vector<aoc::util::TickSchedule::Clock::time_point> due(5);
    auto t = aoc::util::TickSchedule::Clock::time_point{} + 1h;
    for (int pass = 0; pass < 120; ++pass) {
        t += pass == 30 ? std::chrono::steady_clock::duration(80ms) : std::chrono::steady_clock::duration(16667us);
        int here = 0;
        for (size_t i = 0; i < due.size(); ++i)
            if (t >= due[i]) {
                due[i] = aoc::util::next_on_phase(t, period, phases[i]);
                ++here;
            }
        assert(pass == 0 || pass == 30 || here <= 1);   // the first pass and the long one: everyone owed meanwhile
    }
    // The pass after the long one is the one exception, and the next period is spread again: the grid did not move.
    for (size_t i = 0; i < due.size(); ++i)
        for (size_t j = i + 1; j < due.size(); ++j) assert(due[i] != due[j]);
    assert(aoc::util::next_on_phase(t, std::chrono::steady_clock::duration::zero(), 0.5) == t);
    // Near the clock epoch (now < offset): floor division lands on the first grid slot after now without skipping a period.
    const auto near_epoch = aoc::util::TickSchedule::Clock::time_point{} + 20ms;
    assert(aoc::util::next_on_phase(near_epoch, period, 0.2) == aoc::util::TickSchedule::Clock::time_point{} + 40ms);
}

int main() {
    phased_turns_spread_over_the_period();
    population_passes_keep_their_phases();
    on_time_passes_stay_on_the_grid();
    the_period_does_not_stretch_with_the_work();
    a_late_wakeup_keeps_the_grid();
    an_overrun_skips_rather_than_bursts();
    an_overrun_of_whole_periods();
    overruns_are_reported_throttled();
    a_pass_that_leaves_the_rest_keeps_the_cadence();
    a_pass_that_ends_too_close_begins_after_the_rest();
    an_overrunning_loop_still_rests_between_passes();
    every_pass_length_leaves_the_rest();
    an_11_ms_pass_keeps_the_cadence_on_the_queued_rest();
    a_long_pass_in_twenty_costs_no_tick();
    the_combat_loop_runs_on_the_schedule();
    std::cout << "test_tick_schedule: all checks passed\n";
    return 0;
}
