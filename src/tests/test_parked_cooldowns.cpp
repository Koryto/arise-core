// A character's running cooldowns across a relog (abilities/parked_cooldowns.h).
#include <cstdio>
#include <cstdlib>
#include <string>

#include "abilities/parked_cooldowns.h"

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using aoc::abilities::ChargedCooldown;
using aoc::abilities::ParkedCooldowns;

// A single-charge ability used at `start` with `seconds` to get back: one window running.
ChargedCooldown used(double start, float seconds, int32_t maximum = 1, int32_t remaining = 0) {
    ChargedCooldown owed;
    owed.maximum = maximum;
    owed.remaining = remaining;
    owed.seconds = seconds;
    owed.window_start = start;
    owed.refill_at = start + seconds;
    return owed;
}

void test_finished_entries_are_dropped() {
    ParkedCooldowns parked;
    ParkedCooldowns::Table table{{1, used(1000, 300)}, {2, used(1000, 10)}};
    parked.park("hero", table, 1020);   // 20 s later: id 2 is over, the 300 s record is not
    const auto back = parked.take("hero", 1030);
    CHECK(back.size() == 1 && back.count(1) == 1, "only the window still running comes back");
    CHECK(back.at(1).refill_at == 1300, "and it is the same window, not a new one (the Unstuck relog reset)");
}

void test_take_once_and_per_character() {
    ParkedCooldowns parked;
    parked.park("a", {{1, used(1000, 300)}}, 1001);
    parked.park("b", {{2, used(1000, 300)}}, 1001);
    CHECK(parked.take("c", 1002).empty(), "a stranger gets nothing");
    CHECK(parked.take("a", 1002).count(1) == 1, "a gets its own");
    CHECK(parked.take("a", 1003).empty(), "and once");
    CHECK(parked.take("b", 1004).count(2) == 1, "b is untouched by a");
}

void test_a_pool_with_charges_coming_back() {
    ChargedCooldown pool = used(1000, 10, 3, 1);   // 1 of 3 left; the next charge at 1010, the one after at 1020
    CHECK(!ParkedCooldowns::finished(pool, 1015), "one charge back, not full");
    CHECK(ParkedCooldowns::finished(pool, 1020), "two back by 1020: full");
}

void test_an_empty_park_keeps_what_waits() {
    ParkedCooldowns parked;
    parked.park("hero", {{1, used(1000, 300)}}, 1001);
    parked.park("hero", {}, 1010);   // a login that dropped before it took them
    const auto back = parked.take("hero", 1020);
    CHECK(back.size() == 1 && back.count(1) == 1 && back.at(1).refill_at == 1300, "an empty park does not wipe the waiting window");
    parked.park("hero", {{1, used(1000, 300)}}, 1001);
    parked.park("hero", {{2, used(1005, 100)}}, 1010);
    const auto both = parked.take("hero", 1020);
    CHECK(both.size() == 2, "a later park adds its windows to the waiting ones");
    parked.park("hero", {{1, used(1000, 300)}}, 1001);
    parked.park("hero", {{1, used(1100, 300)}}, 1110);
    CHECK(parked.take("hero", 1120).at(1).refill_at == 1400, "and a window in both is the leaving table's");
    parked.park("hero", {{1, used(1000, 10)}}, 1001);
    parked.park("hero", {}, 1500);
    CHECK(parked.take("hero", 1501).empty(), "a waiting window that finished meanwhile is let go");
}

void test_a_cast_that_never_finished_opens_no_window() {
    ChargedCooldown pending;
    pending.maximum = 1;
    pending.seconds = 30;
    pending.due_at = 5000;
    CHECK(ParkedCooldowns::finished(pending, 4000), "a use whose cast had not finished parks nothing");
}

void test_a_later_park_sweeps_old_entries() {
    ParkedCooldowns parked;
    parked.park("gone", {{1, used(1000, 10)}}, 1001);
    CHECK(parked.size() == 1, "one parked");
    parked.park("other", {{1, used(5000, 10)}}, 5001);
    CHECK(parked.size() == 1, "the first character's finished entry went with the next park");
}

}  // namespace

int main() {
    test_finished_entries_are_dropped();
    test_take_once_and_per_character();
    test_a_pool_with_charges_coming_back();
    test_an_empty_park_keeps_what_waits();
    test_a_cast_that_never_finished_opens_no_window();
    test_a_later_park_sweeps_old_entries();
    std::puts("test_parked_cooldowns: all passed");
    return 0;
}
