// The calendar's cron expressions (features/dynamic_events/data/event_schedule.h; DESIGN.md 2.4, 5.2), with no server:
// the five shapes the slots use -- `0 0 * * * ?`, `0 */20 * * * ?`, `0 3/10 * * * ?`, `0 R(0-59) R(4-20) * * ?` and the
// wrapping `0 0 21-3 * * ?` -- each from a known time to its next fires; R drawn once per period, the same draw for the
// same seed, slot and period, every value in its range; the civil calendar; and what the reader refuses.
#undef NDEBUG
#include "features/dynamic_events/data/event_schedule.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::dynamic_events;

namespace {

int64_t at(int y, int mo, int d, int h, int mi, int s = 0) { return seconds_from_civil({y, mo, d, h, mi, s}); }

/// The next `n` fires after `from`, without R.
std::vector<int64_t> fires(const CronSchedule& cron, int64_t from, int n) {
    std::vector<int64_t> out;
    int64_t t = from;
    for (int i = 0; i < n; ++i) {
        const auto next = cron.next(t, t + 400LL * 86400);
        assert(next);
        out.push_back(*next);
        t = *next;
    }
    return out;
}

void the_calendar() {
    assert(days_from_civil(1970, 1, 1) == 0);
    assert(days_from_civil(2000, 3, 1) - days_from_civil(2000, 2, 28) == 2);  // 2000 was a leap year
    assert(days_from_civil(2100, 3, 1) - days_from_civil(2100, 2, 28) == 1);  // 2100 is not
    assert(day_of_week(0) == 5);                                              // a Thursday
    assert(day_of_week(days_from_civil(2026, 11, 8)) == 1);                   // a Sunday
    const CivilTime t{2026, 11, 8, 6, 16, 30};
    assert(civil_from_seconds(seconds_from_civil(t)) == t);
    assert(civil_from_seconds(-1) == (CivilTime{1969, 12, 31, 23, 59, 59}));
    assert(civil_text(at(2026, 11, 8, 6, 16, 30)) == "2026-11-08 06:16:30");
    // This PC's offset from UTC: a whole quarter hour within a day's reach.
    const double offset = local_utc_offset_seconds(1.78e9);
    assert(std::abs(offset) <= 14 * 3600 && std::fmod(offset, 900) == 0);
}

void on_the_hour() {
    const auto cron = CronSchedule::parse("0 0 * * * ?");
    assert(cron.randoms().empty() && !cron.draw_period());
    assert((fires(cron, at(2026, 11, 8, 6, 16, 30), 3) ==
            std::vector<int64_t>{at(2026, 11, 8, 7, 0), at(2026, 11, 8, 8, 0), at(2026, 11, 8, 9, 0)}));
    // Strictly after: a fire time itself is not its own next.
    assert(*cron.next(at(2026, 11, 8, 7, 0), at(2026, 11, 9, 0, 0)) == at(2026, 11, 8, 8, 0));
    // Over midnight, into a new month and a new year.
    assert(*cron.next(at(2026, 12, 31, 23, 30), at(2027, 1, 2, 0, 0)) == at(2027, 1, 1, 0, 0));
    // Nothing before the bound.
    assert(!cron.next(at(2026, 11, 8, 6, 16), at(2026, 11, 8, 7, 0)));
    assert(cron.matches(at(2026, 11, 8, 7, 0)) && !cron.matches(at(2026, 11, 8, 7, 0, 1)));
}

void every_twenty_minutes() {
    const auto cron = CronSchedule::parse("0 */20 * * * ?");
    assert((fires(cron, at(2026, 11, 8, 6, 16, 30), 4) ==
            std::vector<int64_t>{at(2026, 11, 8, 6, 20), at(2026, 11, 8, 6, 40), at(2026, 11, 8, 7, 0),
                                 at(2026, 11, 8, 7, 20)}));
    int per_day = 0;
    for (int64_t t = at(2026, 11, 8, 0, 0) - 1; (t = *cron.next(t, t + 86400)) < at(2026, 11, 9, 0, 0);) ++per_day;
    assert(per_day == 72);
}

void three_past_every_ten() {
    const auto cron = CronSchedule::parse("0 3/10 * * * ?");
    assert((fires(cron, at(2026, 11, 8, 6, 16, 30), 6) ==
            std::vector<int64_t>{at(2026, 11, 8, 6, 23), at(2026, 11, 8, 6, 33), at(2026, 11, 8, 6, 43),
                                 at(2026, 11, 8, 6, 53), at(2026, 11, 8, 7, 3), at(2026, 11, 8, 7, 13)}));
    // The Grem's own slot: 6 past every ten.
    const auto grem = CronSchedule::parse("0 6/10 * * * ?");
    assert(*grem.next(at(2026, 11, 8, 6, 56), at(2026, 11, 9, 0, 0)) == at(2026, 11, 8, 7, 6));
    // A range with a step.
    const auto ranged = CronSchedule::parse("0 0 4-20/4 * * ?");
    assert((fires(ranged, at(2026, 11, 8, 0, 0), 6) ==
            std::vector<int64_t>{at(2026, 11, 8, 4, 0), at(2026, 11, 8, 8, 0), at(2026, 11, 8, 12, 0),
                                 at(2026, 11, 8, 16, 0), at(2026, 11, 8, 20, 0), at(2026, 11, 9, 4, 0)}));
}

void wrapping_hours() {
    const auto cron = CronSchedule::parse("0 0 21-3 * * ?");
    assert((fires(cron, at(2026, 11, 8, 12, 0), 8) ==
            std::vector<int64_t>{at(2026, 11, 8, 21, 0), at(2026, 11, 8, 22, 0), at(2026, 11, 8, 23, 0),
                                 at(2026, 11, 9, 0, 0), at(2026, 11, 9, 1, 0), at(2026, 11, 9, 2, 0),
                                 at(2026, 11, 9, 3, 0), at(2026, 11, 9, 21, 0)}));
    assert(!cron.matches(at(2026, 11, 8, 4, 0)) && !cron.matches(at(2026, 11, 8, 20, 0)));
    // A wrapping range of days of week: FRI-MON is Friday, Saturday, Sunday, Monday.
    const auto weekend = CronSchedule::parse("0 0 12 ? * FRI-MON");
    std::set<int> days;
    for (int64_t t = at(2026, 11, 1, 0, 0), i = 0; i < 8; ++i) {
        t = *weekend.next(t, t + 8 * 86400);
        days.insert(day_of_week(t / 86400));
    }
    assert((days == std::set<int>{6, 7, 1, 2}));
}

void drawn_hour_and_minute() {
    const auto cron = CronSchedule::parse("0 R(0-59) R(4-20) * * ?");
    assert(cron.randoms().size() == 2);
    assert(cron.randoms()[0].field == CronSchedule::Minute && cron.randoms()[0].low == 0 &&
           cron.randoms()[0].high == 59);
    assert(cron.randoms()[1].field == CronSchedule::Hour && cron.randoms()[1].low == 4 &&
           cron.randoms()[1].high == 20);
    // Drawn once a day.
    assert(cron.draw_period() == CronSchedule::DayOfMonth);
    const int64_t noon = at(2026, 11, 8, 12, 0);
    const int64_t day = cron.period_of(noon);
    assert(day == days_from_civil(2026, 11, 8) && cron.period_start(day) == at(2026, 11, 8, 0, 0));
    assert(cron.period_of(cron.period_start(day + 1) - 1) == day && cron.period_of(cron.period_start(day + 1)) == day + 1);

    // The same seed, slot and period: the same draw; one fire in the day, at the drawn hour and minute.
    const auto draw = draw_randoms(cron, 7, "6F6A", day);
    assert(draw == draw_randoms(cron, 7, "6F6A", day));
    assert(draw.size() == 2 && draw[0] >= 0 && draw[0] <= 59 && draw[1] >= 4 && draw[1] <= 20);
    const int64_t start = cron.period_start(day), end = cron.period_start(day + 1);
    const auto first = cron.next(start - 1, end, draw);
    assert(first && *first == start + draw[1] * 3600 + draw[0] * 60);
    assert(!cron.next(*first, end, draw));

    // Over 3000 days every value stays in range, both ends come up, and the draws differ by day and by slot.
    std::set<int> hours, minutes;
    int same_as_other_slot = 0;
    for (int64_t p = day; p < day + 3000; ++p) {
        const auto d = draw_randoms(cron, 7, "6F6A", p);
        assert(d[0] >= 0 && d[0] <= 59 && d[1] >= 4 && d[1] <= 20);
        minutes.insert(d[0]);
        hours.insert(d[1]);
        if (d == draw_randoms(cron, 7, "OTHER", p)) ++same_as_other_slot;
    }
    assert(hours.size() == 17 && *hours.begin() == 4 && *hours.rbegin() == 20);
    assert(minutes.size() == 60);
    assert(same_as_other_slot < 30);  // 1 in 1003 by chance
    int other_seed_differs = 0;
    for (int64_t p = day; p < day + 10; ++p)
        if (draw_randoms(cron, 8, "6F6A", p) != draw_randoms(cron, 7, "6F6A", p)) ++other_seed_differs;
    assert(other_seed_differs >= 8);

    // An R minute alone is drawn once an hour.
    const auto hourly = CronSchedule::parse("0 R(1-59) * * * ?");
    assert(hourly.draw_period() == CronSchedule::Hour);
    assert(hourly.period_of(noon) == noon / 3600);
}

void refused() {
    const auto refuses = [](const char* text) {
        try {
            (void)CronSchedule::parse(text);
        } catch (const std::invalid_argument& e) {
            assert(std::string(e.what()).find(text) != std::string::npos);
            return true;
        }
        return false;
    };
    assert(refuses("0 0 * * *"));            // five fields
    assert(refuses("0 0 * L * ?"));          // L
    assert(refuses("0 0 * * * 2#3"));        // #
    assert(refuses("0 61 * * * ?"));         // out of range
    assert(refuses("0 */0 * * * ?"));        // a step of 0
    assert(refuses("0 R(20-4) * * * ?"));    // an R that runs backwards
    assert(refuses("0 0 0 1 1 ? R(1-2)"));   // a drawn year
    assert(!refuses("0 0 0 1 1 ? 2027"));    // a year
    const auto in_2027 = CronSchedule::parse("0 0 0 1 1 ? 2027");
    assert(*in_2027.next(at(2026, 6, 1, 0, 0), at(2030, 1, 1, 0, 0)) == at(2027, 1, 1, 0, 0));
    assert(!in_2027.next(at(2027, 1, 1, 0, 0), at(2030, 1, 1, 0, 0)));
}

int run_all() {
    the_calendar();
    on_the_hour();
    every_twenty_minutes();
    three_past_every_ten();
    wrapping_hours();
    drawn_hour_and_minute();
    refused();
    std::cout << "test_event_schedule: ok\n";
    return 0;
}

}  // namespace

int main() {
    try {
        return run_all();
    } catch (const std::exception& e) {
        std::cerr << "test_event_schedule: " << e.what() << "\n";
        return 1;
    }
}
