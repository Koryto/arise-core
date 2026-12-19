#pragma once
// The rules of a mayoral election (docs/mayor-elections.md sections 2.1 and 2.4): retail's definitions and each node's
// definition and minimum citizens (design/mayor-elections.json, CacheDB t59/t102/t57, design generator), this
// server's knobs (config/elections.json), and the calendar -- pure UTC functions of a definition.
//
// The calendar (SEEN against three retail countdowns, docs/mayor-elections.md W3/W7/W9): S(m), the election's start in
// month m, is day ElectionPeriodStartDay at ElectionPeriodStartHour. Registration runs RegistrationPeriodDurationDays
// before it; voting from S to the end of hour ElectionPeriodEndHour on day StartDay + DurationDays - 1; the results at the
// first ElectionResultsHour:00 at or after that end (INFERRED from the field's name); the term (PostElection) until the
// next month's registration. Scientific_Election_Definition: registration from the 26th/27th 00:00 to the 1st 00:00,
// voting to the 6th 00:00, the results at the 6th 01:00.
#include "features/elections/data/mayor_election.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::elections {

/// The FirstTime* seconds: a first election's (and, INFERRED, an unscheduled one's) three windows. An empty seat's
/// (ElectionSettings::empty_seat_windows) have the same shape.
struct FirstTimeWindows {
    int64_t registration_s = 86400;
    int64_t election_s = 86400;
    int64_t results_s = 10;
};

/// One t59 FCityNodeElectionDefRecord (client type layout).
struct ElectionDefinition {
    int64_t id = 0;
    std::string name;
    int32_t registration_days = 5;    // RegistrationPeriodDurationDays
    int32_t election_start_day = 1;   // ElectionPeriodStartDay (day of the month)
    int32_t election_start_hour = 0;  // ElectionPeriodStartHour
    int32_t election_days = 5;        // ElectionPeriodDurationDays
    int32_t election_end_hour = 23;   // ElectionPeriodEndHour (voting ends when this hour ends)
    int32_t results_hour = 1;         // ElectionResultsHour
    int32_t minimum_term_days = 0;    // MinimumLengthOfTermDays
    int64_t required_quest = 0;       // RequiredQuestId; 0 = none (not enforced: no quest gate is known to the server)
    FirstTimeWindows first_time;
};

/// One scheduled cycle's four boundaries, unix seconds UTC.
struct CalendarCycle {
    int64_t registration_start = 0;
    int64_t election_start = 0;  // S
    int64_t election_end = 0;
    int64_t results_at = 0;
};

/// The scheduled phase an instant falls in: [start, end), and the cycle it belongs to (PostElection: the one that ended
/// at `start`; `next` is the one whose registration ends it).
struct CalendarPhase {
    MayorElectionState state = MayorElectionState::PostElection;
    int64_t start = 0, end = 0;
    CalendarCycle cycle, next;
};

namespace calendar {
/// Days since 1970-01-01 of a civil date; `day` may run past the month's end (day 32 of January is 1 February).
int64_t days_from_civil(int64_t year, int month, int64_t day);
/// The cycle of month `month` (1-12) of `year`.
CalendarCycle cycle(const ElectionDefinition& def, int64_t year, int month);
/// The first ElectionResultsHour:00 at or after `end`.
int64_t results_at(const ElectionDefinition& def, int64_t end);
/// The scheduled phase at `now`.
CalendarPhase phase_at(const ElectionDefinition& def, int64_t now);
/// The first cycle whose registration has not begun at `t` and whose S is at least MinimumLengthOfTermDays after `t`
/// (a term that starts at `t`, the results of a first or an unscheduled election, joins the calendar there, INFERRED).
/// `skipped` says whether a cycle was passed over for the minimum term (bFirstTermTooShort).
CalendarCycle next_cycle_after(const ElectionDefinition& def, int64_t t, bool* skipped = nullptr);
}  // namespace calendar

/// config/elections.json. A missing file is `enabled` false.
struct ElectionSettings {
    bool enabled = false;
    int64_t first_election_delay_s = 604800;
    std::optional<int32_t> minimum_citizens;          // null: each node's own
    std::optional<FirstTimeWindows> first_time_overrides;
    /// NOT retail, this server's choice (docs/mayor-elections.md section 4): a town with no mayor votes in hours. The windows of
    /// a cycle on an empty seat (ElectionRules::windows_for). With it on, an empty seat also skips first_election_delay_s, a
    /// cycle found running on one shrinks to them, a vote that opened in downtime with no ballot runs them in full, a catch-up
    /// past the calendar's registration does not land on the calendar, and a rolling registration tells the town once. Null:
    /// none of that, and an empty seat has the first-time windows.
    std::optional<FirstTimeWindows> empty_seat_windows = FirstTimeWindows{3600, 3600, 10};
    /// NOT retail, this server's choice (owner's decision 2026-12-03): every node's mayoral election runs on the one global
    /// calendar. A node with no mayor waits for the calendar's next registration (joining one that is running) instead of an
    /// unscheduled or first election of its own, and nobody standing on an empty seat leads to the term, not a rolling
    /// registration. A GM's `!election` and a vote that fell inside downtime (reopen_vote) stay off the calendar. Refused with
    /// empty_seat_windows set: its shrink would end a calendar vote early. Off in test_cycle.
    bool calendar_only = false;
    int64_t ban_check_s = 300;
    /// How long a term lasts when it does not follow the calendar; 0: it follows the calendar. Never read from the file and
    /// never stored: test_cycle sets it, for the process's life.
    int64_t term_s = 0;

    /// Throws on a malformed file; a missing one is the default (off).
    static ElectionSettings load(const std::filesystem::path& path);
    /// AOC_ELECTION_TEST_SECONDS: a private test server's whole cycle in minutes. Registration, voting, the term and the
    /// wait before a first election each last `seconds`, the results kTestResultsSeconds, and the calendar is ignored.
    static constexpr int64_t kTestResultsSeconds = 5;
    void test_cycle(int64_t seconds);
};

class ElectionRules {
public:
    struct NodeElection {
        int64_t definition = 0;      // 0: the node holds no election
        int32_t minimum_citizens = 0;
    };

    ElectionRules() = default;
    ElectionRules(std::vector<ElectionDefinition> definitions, std::map<int64_t, NodeElection> nodes,
                  int32_t ranked_limit, ElectionSettings settings);

    /// design/mayor-elections.json and the settings; throws when the file is missing or malformed.
    static ElectionRules load(const std::filesystem::path& design, ElectionSettings settings);

    /// The node's definition, null for a node that holds no election.
    const ElectionDefinition* definition_of(int64_t node) const;
    /// The citizens a node needs before a registration opens: the setting's override, else the node's own.
    int32_t minimum_citizens(int64_t node) const;
    /// RankedChoiceVoteCountLimit (t102): how many candidates one ballot ranks.
    int32_t ranked_limit() const { return ranked_limit_; }
    /// A first or an unscheduled election's windows: the overrides, else the definition's FirstTime* seconds.
    FirstTimeWindows first_time(const ElectionDefinition& def) const;
    /// The windows of a cycle given whether the node's seat is empty: first_time_overrides over everything (the
    /// AOC_ELECTION_TEST_SECONDS cycle is one), then an empty seat's empty_seat_windows, else first_time. NOT retail, which has
    /// one set: retail's windows still apply under a seated mayor, as the calendar does once a mayor is seated, and to a GM's
    /// `!election <node> <phase>` on either seat (force() asks first_time).
    FirstTimeWindows windows_for(const ElectionDefinition& def, bool seat_empty) const;
    /// Whether an empty seat goes without first_election_delay_s: when empty_seat_windows is on, except in the test cycle,
    /// which sets that wait itself.
    bool empty_seat_skips_wait() const { return settings_.empty_seat_windows && !settings_.term_s; }
    /// Every node that holds an election, ascending.
    std::vector<int64_t> nodes() const;
    const ElectionSettings& settings() const { return settings_; }
    ElectionSettings& settings() { return settings_; }

private:
    std::map<int64_t, ElectionDefinition> definitions_;
    std::map<int64_t, NodeElection> nodes_;
    int32_t ranked_limit_ = 3;
    ElectionSettings settings_;
};

}  // namespace aoc::elections
