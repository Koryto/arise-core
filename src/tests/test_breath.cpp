// Underwater breath, the rules (src/features/players/data/breath.h, docs/breath.md): the idle state is
// breathing air with a full reserve, a dive flips the bool and drains, running out and getting air back
// each report their edge once (the caller grants and revokes General_Drowning on them), the refill lands on
// EXACTLY the max so the client's bar closes (PopulateBar protocol-ref), clear() and death leave the idle
// state without an edge that did not happen. Nothing here is wire bytes; the numbers are cited in
// breath.h and docs/breath.md.
//
// The suite builds with -DNDEBUG, so CHECK aborts in every build.
#include "features/players/data/breath.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#define CHECK(condition, message)                                             \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

using aoc::players::BreathConstants;
using aoc::players::BreathInput;
using aoc::players::BreathSnapshot;
using aoc::players::BreathState;
using aoc::players::BreathStep;

bool close_to(float a, float b) { return std::fabs(a - b) < 1e-3f; }

BreathInput under() {
    BreathInput in;
    in.head_under_water = true;
    return in;
}
BreathInput above() { return BreathInput{}; }

BreathSnapshot snap(bool is_breathing, float seconds) { return BreathSnapshot{is_breathing, seconds}; }

bool no_edges(const BreathStep& s) { return !s.dirty && !s.breathing_changed && !s.went_empty; }

// General_Drowning's revoke is owed when an empty reserve stops being empty: BreathService::release_drowning reads the snapshot
// (test_breath_service drives the revoke itself), so this reads it the same way, before and after one step.
bool step_ends_empty(BreathState& state, float dt, const BreathInput& input, BreathStep& step) {
    const bool was_empty = BreathState::is_empty(state.snapshot());
    step = state.step(dt, input);
    return was_empty && !BreathState::is_empty(state.snapshot());
}

void test_constants() {
    CHECK(BreathConstants::kMaxSeconds == 30.0f, "MaxLungCapacity is 30.0 (structs.hpp:30412; the record's value)");
    CHECK(BreathConstants::kRecoverySecondsPerSecond == 5.0f, "OxygenRecoveryRate is 5.0 per second");
}

void test_idle() {
    BreathState s;
    CHECK(s.snapshot() == snap(true, 30.0f), "idle: bIsBreathing true (air), reserve at the max");
    CHECK(BreathSnapshot{}.is_breathing && BreathSnapshot{}.current_seconds == BreathConstants::kMaxSeconds,
          "the default snapshot is the idle one");
    CHECK(no_edges(s.step(1.0f, above())), "dry land from idle sends and reports nothing");
    const BreathStep st = s.step(0.0f, under());
    CHECK(st.breathing_changed && !s.snapshot().is_breathing && s.snapshot().current_seconds == 30.0f,
          "a zero-length step under water still answers can-breathe: the bool flips, the reserve stays");
}

void test_can_breathe() {
    CHECK(aoc::players::can_breathe(above()), "not swimming: air");
    CHECK(!aoc::players::can_breathe(under()), "head under, a normal rate: no air");
    BreathInput none = under();
    none.consumption_rate = 0.0f;
    CHECK(aoc::players::can_breathe(none), "OxygenConsumptionRate 0: air under water");
    none.consumption_rate = 1e-6f;
    CHECK(aoc::players::can_breathe(none), "OxygenConsumptionRate ~0: air under water");
    none.consumption_rate = -1.0f;
    CHECK(aoc::players::can_breathe(none), "a negative rate is no drain");
    none.consumption_rate = 0.5f;
    CHECK(!aoc::players::can_breathe(none), "a lowered rate still drains");
}

void test_dive() {
    BreathState s;
    BreathStep st = s.step(1.0f, under());
    CHECK(!s.snapshot().is_breathing, "head under: bIsBreathing false");
    CHECK(close_to(s.snapshot().current_seconds, 29.0f), "one second under costs one second of reserve");
    CHECK(st.dirty && st.breathing_changed, "the dive is dirty and the bool flipped");
    CHECK(!st.went_empty && !BreathState::is_empty(s.snapshot()), "a dive is no edge for General_Drowning: the reserve is not empty");
    // 60 = false must go with a real 61, or the bar shows 0/30 forever: the snapshot to send holds both.
    CHECK(s.snapshot() == snap(false, 29.0f), "the snapshot to send carries the bool and the reserve together");
    st = s.step(10.0f, under());
    CHECK(close_to(s.snapshot().current_seconds, 19.0f), "ten more seconds");
    CHECK(st.dirty && !st.breathing_changed, "the reserve moved, the bool did not");

    BreathState fast;
    BreathInput twice = under();
    twice.consumption_rate = 2.0f;
    fast.step(5.0f, twice);
    CHECK(close_to(fast.snapshot().current_seconds, 20.0f), "rate 2 drains twice as fast");
    BreathState slow;
    BreathInput half = under();
    half.consumption_rate = 0.5f;
    slow.step(10.0f, half);
    CHECK(close_to(slow.snapshot().current_seconds, 25.0f), "rate 0.5 drains half as fast");
    CHECK(slow.snapshot().is_breathing == false, "and the character is still without air");
    BreathState potion;
    BreathInput water_breathing = under();
    water_breathing.consumption_rate = 0.0f;
    CHECK(no_edges(potion.step(60.0f, water_breathing)), "a rate of ~0 under water is the idle state, no dive");
}

// The bar closes only at a reserve of exactly the max (protocol-ref: |fraction - 1| <= 1e-8).
void test_refill_lands_on_exactly_max() {
    BreathState s;
    for (int i = 0; i < 80; ++i) s.step(0.25f, under());  // 20 s under, in steps a float holds exactly
    CHECK(s.snapshot() == snap(false, 10.0f), "20 s under leaves 10 s");

    BreathStep st = s.step(0.1f, above());
    CHECK(st.dirty && st.breathing_changed, "surfacing flips the bool at once");
    CHECK(s.snapshot().is_breathing && close_to(s.snapshot().current_seconds, 10.5f),
          "with air again the reserve refills at 5 s per second, from where it was");

    // At 60 Hz, as a server ticks it: every step that moves the reserve is dirty, the one that lands on the
    // max is the last dirty one, and the value is bit-for-bit 30.0f.
    int steps = 0;
    int last_dirty = -1;
    float previous = s.snapshot().current_seconds;
    while (s.snapshot().current_seconds != BreathConstants::kMaxSeconds && steps < 100000) {
        st = s.step(1.0f / 60.0f, above());
        ++steps;
        CHECK(st.dirty == (s.snapshot().current_seconds != previous), "dirty is exactly 'the reserve moved'");
        if (st.dirty) last_dirty = steps;
        previous = s.snapshot().current_seconds;
    }
    CHECK(s.snapshot().current_seconds == BreathConstants::kMaxSeconds, "the refill reaches EXACTLY 30.0f, not 29.99999");
    CHECK(last_dirty == steps, "the step that lands on the max is dirty, so 61 = 30.0 is sent and the bar closes");
    CHECK(steps > 100 && steps < 400, "about 20 / 5 s = 4 s of 60 Hz steps");
    st = s.step(1.0f / 60.0f, above());
    CHECK(no_edges(st), "once at the max the snapshot is not dirty any more");
    CHECK(s.snapshot() == snap(true, 30.0f), "and it is the idle snapshot again");

    // One coarse step over the top clamps to the max as well.
    BreathState c;
    c.step(29.9f, under());
    st = c.step(6.0f, above());  // 0.1 + 6 * 5 = 30.1
    CHECK(c.snapshot().current_seconds == 30.0f && st.dirty, "a step that would overshoot lands on exactly 30.0f");
    CHECK(no_edges(c.step(1.0f, above())), "and the next is quiet");
}

void test_running_out_and_getting_air_back() {
    BreathState s;
    BreathStep st = s.step(29.5f, under());
    CHECK(!st.went_empty && close_to(s.snapshot().current_seconds, 0.5f), "29.5 s under: half a second left");
    st = s.step(0.5f, under());
    CHECK(st.went_empty && s.snapshot().current_seconds == 0.0f, "the reserve is gone: the edge, once");
    CHECK(st.dirty && !st.breathing_changed && BreathState::is_empty(s.snapshot()), "it is a change of the reserve, not of the bool, and the reserve is empty");
    CHECK(!s.snapshot().is_breathing, "the character is still without air");

    st = s.step(5.0f, under());
    CHECK(no_edges(st), "empty and under: nothing to send, nothing to grant twice");
    CHECK(s.snapshot() == snap(false, 0.0f), "the reserve does not go below 0");
    st = s.step(5.0f, under());
    CHECK(no_edges(st), "still quiet");

    CHECK(step_ends_empty(s, 0.1f, above(), st) && st.breathing_changed && st.dirty && !st.went_empty,
          "air again: the empty reserve ends (General_Drowning is revoked on that), the bool flipped, the snapshot dirty");
    CHECK(s.snapshot().is_breathing && close_to(s.snapshot().current_seconds, 0.5f), "the refill starts from 0");
    CHECK(!step_ends_empty(s, 0.1f, above(), st) && !st.went_empty && st.dirty, "the end of the empty reserve comes once; the refill goes on");
}

void test_no_false_edges() {
    BreathState s;
    s.step(29.0f, under());  // 1 s left, never empty
    BreathStep st;
    CHECK(!step_ends_empty(s, 1.0f, above(), st) && !st.went_empty, "surfacing with a reserve left revokes nothing");
    CHECK(!step_ends_empty(s, 1.0f, under(), st) && !st.went_empty && st.breathing_changed,
          "diving again with a reserve left grants nothing");
    // Flapping at the edge: each time out of breath is one grant and one revoke.
    BreathState f;
    int grants = 0;
    int revokes = 0;
    for (int round = 0; round < 3; ++round) {
        for (int i = 0; i < 400; ++i) {
            BreathStep d;
            revokes += step_ends_empty(f, 0.25f, under(), d);
            grants += d.went_empty;
        }
        BreathStep a;
        revokes += step_ends_empty(f, 1.0f, above(), a);
        grants += a.went_empty;
    }
    CHECK(grants == 3 && revokes == 3, "three times out of breath: three grants and three revokes, no more");
}

void test_clear() {
    BreathState idle;
    CHECK(no_edges(idle.clear()), "clear() from the idle state reports nothing");
    CHECK(idle.snapshot() == BreathSnapshot{}, "and leaves it");

    BreathState diving;
    diving.step(20.0f, under());
    const bool diving_was_empty = BreathState::is_empty(diving.snapshot());
    BreathStep st = diving.clear();
    CHECK(diving.snapshot() == snap(true, 30.0f), "clear() leaves breathing air with the full reserve (not 'bar down')");
    CHECK(st.dirty && st.breathing_changed, "the client held (false, 10): it must be told");
    CHECK(!st.went_empty && !diving_was_empty, "no edge that did not happen: the reserve was never empty");
    CHECK(no_edges(diving.step(1.0f, above())), "dry land after the clear is quiet");

    BreathState refilling;
    refilling.step(20.0f, under());
    refilling.step(0.1f, above());
    st = refilling.clear();
    CHECK(st.dirty && !st.breathing_changed, "the bar was already air, but 10.5 differs from 30: dirty, bool not flipped");

    BreathState drowned;
    drowned.step(40.0f, under());
    const bool drowned_was_empty = BreathState::is_empty(drowned.snapshot());
    st = drowned.clear();
    CHECK(drowned_was_empty && !BreathState::is_empty(drowned.snapshot()) && st.dirty && st.breathing_changed && !st.went_empty,
          "clearing an empty reserve is the one real edge: the reserve is not empty any more, General_Drowning comes off");
    CHECK(no_edges(drowned.clear()), "a second clear reports nothing");
    CHECK(no_edges(drowned.step(1.0f, above())), "and neither does the step after");
}

// A dead character is not stepped: BreathService clears it each pass (test_breath_service, "a dead character is cleared").
void test_death() {
    BreathState s;
    s.step(40.0f, under());
    const bool was_empty = BreathState::is_empty(s.snapshot());
    BreathStep st = s.clear();
    CHECK(s.snapshot() == BreathSnapshot{} && st.dirty, "death under water leaves the idle state and tells the client");
    CHECK(was_empty && !BreathState::is_empty(s.snapshot()) && !st.went_empty, "the empty reserve it ended is no longer empty: the revoke is owed");
    st = s.clear();
    CHECK(no_edges(st), "a corpse under water, cleared each pass, reports nothing");
    st = s.step(0.1f, under());
    CHECK(close_to(s.snapshot().current_seconds, 29.9f), "the next life starts from a full reserve");
}

// A whole dive at 20 Hz: one grant, one revoke, and the reserve ends at the idle snapshot.
void test_full_cycle() {
    BreathState s;
    int grants = 0;
    int revokes = 0;
    int granted_at = -1;
    int revoked_at = -1;
    int step_no = 0;
    for (int i = 0; i < 800; ++i, ++step_no) {  // 40 s under
        BreathStep st;
        revokes += step_ends_empty(s, 0.05f, under(), st);
        grants += st.went_empty;
        if (st.went_empty) granted_at = step_no;
    }
    CHECK(grants == 1 && revokes == 0, "40 s under: General_Drowning is granted once");
    CHECK(granted_at >= 599 && granted_at <= 601, "30 s into the dive, give or take a float step");
    for (int i = 0; i < 400; ++i, ++step_no) {  // 20 s of air
        BreathStep st;
        const bool revoke = step_ends_empty(s, 0.05f, above(), st);
        grants += st.went_empty;
        revokes += revoke;
        if (revoke) revoked_at = step_no;
    }
    CHECK(grants == 1 && revokes == 1, "and revoked once");
    CHECK(revoked_at == 800, "on the first step with air");
    CHECK(s.snapshot() == snap(true, 30.0f), "20 s of air from empty (30 / 5 = 6 s) ends at exactly the idle snapshot");
}

}  // namespace

int main() {
    test_constants();
    test_idle();
    test_can_breathe();
    test_dive();
    test_refill_lands_on_exactly_max();
    test_running_out_and_getting_air_back();
    test_no_false_edges();
    test_clear();
    test_death();
    test_full_cycle();
    std::puts("test_breath: ok");
    return 0;
}
