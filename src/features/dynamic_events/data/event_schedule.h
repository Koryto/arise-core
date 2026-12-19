#pragma once
// The calendar's cron expressions (t68 ActiveQuest timeslots, design/world-events.json `slots[].cron`; DESIGN.md 2.4,
// D25): Quartz's six fields -- second, minute, hour, day of month, month, day of week (1 = Sunday) -- and an optional
// seventh, the year. A field is `*` or `?` (any), a number, a list (`1,5`), a range (`4-20`; one that wraps, `21-3`,
// is 21..23 then 0..3), a step (`*/20`, `3/10`, `4-20/2`), or Intrepid's `R(a-b)`: a value drawn between a and b.
//
// R is drawn once per period, the unit just coarser than the coarsest R field (an R minute: once an hour; an R hour:
// once a day), so `0 R(0-59) R(4-20) * * ?` fires once a day at a drawn time (INFERRED: the data's 33 R slots are
// all of that shape, and an R value drawn on every match would fire at random many times a period). The draw itself
// is `draw_randoms`: the same seed, slot and period give the same values; the scheduler keeps the values it used in
// the state file (runtime/event_scheduler.h).
//
// Times here are civil seconds: seconds since 1970-01-01 00:00 of the slot's own clock (UTC for the wall clock, this
// PC's local time for the realm clock; the conversion is the scheduler's).
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::dynamic_events {

/// A civil date and time.
struct CivilTime {
    int year = 1970, month = 1, day = 1, hour = 0, minute = 0, second = 0;
    bool operator==(const CivilTime&) const = default;
};
/// Days since 1970-01-01 of a proleptic Gregorian date, and back (H. Hinnant's algorithms).
int64_t days_from_civil(int year, int month, int day);
CivilTime civil_from_seconds(int64_t civil);
int64_t seconds_from_civil(const CivilTime& time);
/// 1 = Sunday ... 7 = Saturday, Quartz's numbering.
int day_of_week(int64_t days);
/// `2026-11-08 06:16:00`.
std::string civil_text(int64_t civil);

/// The offset of this PC's local time from UTC at a Unix instant, in seconds (east positive), from the C runtime.
double local_utc_offset_seconds(double unix_seconds);

class CronSchedule {
public:
    enum Field { Second, Minute, Hour, DayOfMonth, Month, DayOfWeek, Year };

    /// Throws std::invalid_argument naming the expression and the field.
    static CronSchedule parse(std::string_view text);

    const std::string& text() const { return text_; }

    struct Random {
        Field field = Second;
        int low = 0, high = 0;
    };
    /// The R fields in field order: what a draw fills, one value each.
    const std::vector<Random>& randoms() const { return randoms_; }
    /// The unit one draw lasts: Minute for an R second, Hour for an R minute, DayOfMonth (one day) for an R hour, Month
    /// for an R day of month, Year for an R month, DayOfWeek (a week from Sunday) for an R day of week. Nothing without
    /// R.
    std::optional<Field> draw_period() const { return period_; }
    /// The period that holds civil second `civil`, and the civil second a period starts at. Without R: one period, 0.
    int64_t period_of(int64_t civil) const;
    int64_t period_start(int64_t period) const;

    /// Whether civil second `civil` matches, with `draw` the R values (`randoms()` order).
    bool matches(int64_t civil, const std::vector<int>& draw = {}) const;
    /// The first civil second strictly after `after` and strictly before `before` that matches with `draw`; nothing
    /// when none does.
    std::optional<int64_t> next(int64_t after, int64_t before, const std::vector<int>& draw = {}) const;

private:
    struct FieldSet {
        uint64_t bits = 0;   // bit v: value v allowed (all but the year)
        std::set<int> years; // the year field; empty with `any`
        bool any = false;
        int random = -1;     // index into randoms_, or -1
        bool allows(int v, const std::vector<int>& draw) const;
    };
    std::array<FieldSet, 7> fields_;
    std::vector<Random> randoms_;
    std::optional<Field> period_;
    std::string text_;

    bool day_matches(int64_t days, const std::vector<int>& draw) const;
};

/// One period's R values for a slot: each drawn from (seed, slot, period, field) with splitmix64, uniform in its range.
std::vector<int> draw_randoms(const CronSchedule& cron, uint64_t seed, std::string_view slot, int64_t period);

}  // namespace aoc::dynamic_events
