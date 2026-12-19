#include "features/elections/net/mayor_elections.h"

#include "features/accounts/data/development_account.h"
#include "protocol/emit/character_guid_codec.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <exception>
#include <tuple>
#include <utility>

namespace aoc::elections {

using aoc::net::CommandAnswer;
using aoc::protocol::emit::CharacterGuidCodec;
using aoc::protocol::emit::CitizenshipGuid;
using aoc::protocol::emit::CitizenshipMapEntryA;
using aoc::protocol::emit::CitizenshipMapEntryB;
using aoc::protocol::emit::CitizenshipNotification;
using aoc::protocol::emit::EssentialCitizenshipWindowData;
using State = MayorElectionState;

namespace {
/// ENodeSystemNotificationType (client type layout): MayorElected 6, MayorElectionStateChanged 7.
constexpr uint8_t kMayorElected = 6;
constexpr uint8_t kMayorElectionStateChanged = 7;
/// What every captured entry carries in WarEndReason (+0x71): EWarEndReason's count, "none".
constexpr uint8_t kNoWarEndReason = 3;
/// EMayorElectionType Scientific: the only type CacheDB's definitions use (docs/mayor-elections.md D4).
constexpr uint8_t kScientific = 0;

bool running(State s) {
    return s == State::RegistrationPeriod || s == State::ActiveElection || s == State::AwaitingElectionResults;
}

CitizenshipGuid guid_of(const std::string& character_id) {
    return CharacterGuidCodec::parse(character_id).value_or(CitizenshipGuid{});
}

std::string lowered(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

CitizenshipNotification state_entry(State state, int64_t from, int64_t until) {
    CitizenshipNotification n;
    n.type = kMayorElectionStateChanged;
    n.t08 = from + 1;  // W7: the transition, boundary + 1 s
    n.t10 = until;     // the end of that phase, as entry_end() says it
    n.u29 = static_cast<uint8_t>(state);
    n.u28 = kScientific;
    n.u71 = kNoWarEndReason;
    return n;
}

std::string plural(int32_t n) { return n == 1 ? "" : "s"; }

/// Whether the global calendar's registration is running at `now` (calendar_only: the one place a node with no cycle joins).
bool registration_running(const ElectionDefinition& def, int64_t now) {
    return calendar::phase_at(def, now).state == State::RegistrationPeriod;
}
}  // namespace

std::string election_account_key(std::string_view account, const std::string& character_id) {
    return aoc::accounts::development_or_no_account(account) ? "character:" + character_id : std::string(account);
}

std::string MayorElections::utc(int64_t t) {
    const int64_t days = t >= 0 ? t / 86400 : (t - 86399) / 86400;
    const int64_t secs = t - days * 86400;
    // civil_from_days
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp < 10 ? mp + 3 : mp - 9;
    const int64_t y = yoe + era * 400 + (m <= 2);
    return fmt::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02} UTC", y, m, d, secs / 3600, secs / 60 % 60, secs % 60);
}

MayorElections::MayorElections(const ElectionRules& rules, IMayorElectionRepository& repository, IMayorElectionSink& sink)
    : rules_(rules), repository_(repository), sink_(sink) {}

const MayorElection* MayorElections::election(int64_t node) const {
    const auto it = elections_.find(node);
    return it == elections_.end() ? nullptr : &it->second;
}

bool MayorElections::minimum_met(int64_t node) {
    return static_cast<int64_t>(sink_.citizen_count(node)) >= rules_.minimum_citizens(node);
}

void MayorElections::save(const MayorElection& e) {
    try {
        repository_.save(e);
    } catch (const std::exception& ex) {
        spdlog::warn("[Elections] the election of {} could not be saved: {}", sink_.node_name(e.node), ex.what());
    }
}

void MayorElections::push(int64_t node) {
    for (const auto& key : sink_.online_citizens(node)) sink_.send_window(key);
}

// ---- the cycle -----------------------------------------------------------------------------------------------------

void MayorElections::begin_cycle(MayorElection& e, const ElectionDefinition& def, int64_t at, CycleKind kind) {
    const auto w = rules_.windows_for(def, !sink_.seated_mayor(e.node));
    e.kind = kind;
    e.unscheduled = kind == CycleKind::Unscheduled;
    e.state = State::RegistrationPeriod;
    e.registration_start = at;
    e.election_start = at + w.registration_s;
    e.election_end = e.election_start + w.election_s;
    e.results_at = e.election_end + w.results_s;
    e.phase_started_at = at;
    e.phase_ends_at = e.election_start;
    e.candidates.clear();
    e.ballots.clear();
    e.retry_at = 0;
    e.count_attempts = 0;
}

void MayorElections::enter_post(MayorElection& e, const ElectionDefinition& def, int64_t at) {
    bool skipped = false;
    const auto term_s = rules_.settings().term_s;
    const auto next_registration = term_s ? at + term_s : calendar::next_cycle_after(def, at, &skipped).registration_start;
    e.state = State::PostElection;
    e.kind = CycleKind::Scheduled;
    e.unscheduled = false;
    e.first_term_too_short = skipped;
    e.phase_started_at = at;
    e.phase_ends_at = next_registration;
    e.candidates.clear();
    e.ballots.clear();
    e.retry_at = 0;
    e.count_attempts = 0;
}

void MayorElections::reopen_vote(MayorElection& e, const ElectionDefinition& def, int64_t now) {
    const auto w = rules_.windows_for(def, !sink_.seated_mayor(e.node));
    e.kind = CycleKind::Unscheduled;
    e.unscheduled = true;
    e.state = State::ActiveElection;
    e.election_start = now;
    e.election_end = now + w.election_s;
    e.results_at = e.election_end + w.results_s;
    e.phase_started_at = now;
    e.phase_ends_at = e.election_end;
    spdlog::info("[Elections] {}: the vote fell inside downtime with no ballot; its {} candidate(s) stay and voting reopens",
                 sink_.node_name(e.node), e.candidates.size());
}

bool MayorElections::shrink_on_empty_seat(MayorElection& e, const ElectionDefinition& def, int64_t now) {
    if (!under_empty_seat_rule(e)) return false;
    const auto w = rules_.windows_for(def, true);
    const std::tuple was{e.phase_ends_at, e.election_start, e.election_end, e.results_at};
    if (e.state == State::RegistrationPeriod) {
        e.phase_ends_at = std::min(e.phase_ends_at, now + w.registration_s);
        e.election_start = e.phase_ends_at;
        e.election_end = std::min(e.election_end, e.election_start + w.election_s);
    } else if (e.state == State::ActiveElection) {
        e.phase_ends_at = std::min(e.phase_ends_at, now + w.election_s);
        e.election_end = e.phase_ends_at;
    } else {
        return false;
    }
    e.results_at = std::min(e.results_at, e.election_end + w.results_s);
    if (was == std::tie(e.phase_ends_at, e.election_start, e.election_end, e.results_at)) return false;
    spdlog::info("[Elections] {}: the seat is empty, so the cycle shrinks: {} until {} (it was {}), the results at {}",
                 sink_.node_name(e.node), state_name(e.state), utc(e.phase_ends_at), utc(std::get<0>(was)), utc(e.results_at));
    return true;
}

void MayorElections::from_calendar(MayorElection& e, const ElectionDefinition& def, int64_t now) {
    const auto phase = calendar::phase_at(def, now);
    e.state = phase.state;
    e.kind = CycleKind::Scheduled;
    e.unscheduled = false;
    e.phase_started_at = phase.start;
    e.phase_ends_at = phase.end;
    e.registration_start = phase.cycle.registration_start;
    e.election_start = phase.cycle.election_start;
    e.election_end = phase.cycle.election_end;
    e.results_at = phase.cycle.results_at;
}

void MayorElections::rebuild_on_calendar(MayorElection& e, const ElectionDefinition& def, int64_t now) {
    if (rules_.settings().term_s) return enter_post(e, def, now);  // the test cycle has no calendar to join
    from_calendar(e, def, now);
    if (!running(e.state) || minimum_met(e.node)) return;
    // Below the minimum no registration opens (advance()'s PostElection rule): the term the skipped cycle would have
    // ended runs on to the next cycle's registration, as on a server that was running when the skipped one began.
    const int64_t skipped = e.registration_start;
    from_calendar(e, def, skipped - 1);
    e.phase_ends_at = calendar::next_cycle_after(def, skipped + 1).registration_start;
}

std::optional<MayorElections::Tally> MayorElections::instant_runoff(const std::vector<ElectionCandidate>& candidates,
                                                                    const std::vector<ElectionBallot>& ballots) {
    std::vector<std::string> live;
    for (const auto& c : candidates)
        if (std::find(live.begin(), live.end(), c.character_id) == live.end()) live.push_back(c.character_id);
    Tally out;
    while (!live.empty()) {
        ++out.rounds;
        std::map<std::string, int32_t> counts;
        int32_t total = 0;
        for (const auto& b : ballots)
            for (const auto& choice : b.ranked)
                if (std::find(live.begin(), live.end(), choice) != live.end()) {
                    ++counts[choice];
                    ++total;
                    break;
                }
        if (total == 0) return std::nullopt;
        // The leader: the most votes, the earliest registered among equals (`live` is in registration order).
        const std::string* leader = &live.front();
        for (const auto& id : live)
            if (counts[id] > counts[*leader]) leader = &id;
        if (live.size() == 1 || static_cast<int64_t>(counts[*leader]) * 2 > total) {
            out.winner = *leader;
            out.votes = counts[*leader];
            return out;
        }
        // The last: the fewest votes, the latest registered among equals.
        size_t last = live.size() - 1;
        for (size_t i = live.size(); i-- > 0;)
            if (counts[live[i]] < counts[live[last]]) last = i;
        live.erase(live.begin() + static_cast<std::ptrdiff_t>(last));
    }
    return std::nullopt;
}

void MayorElections::nobody_stood(MayorElection& e, const ElectionDefinition& def, int64_t at, int64_t now) {
    const auto name = sink_.node_name(e.node);
    const auto online = sink_.online_citizens(e.node);
    std::string said;  // NOT retail: the server's own words
    // calendar_only: no rolling registration; nobody standing leaves the seat to the term and the calendar's next cycle.
    if (!sink_.seated_mayor(e.node) && minimum_met(e.node) && !rules_.settings().calendar_only) {
        // A quiet town is told once, not every hour, and a restart does not tell it again: a registration that rolled keeps
        // phase_started_at before registration_start, which nothing else leaves it. Its timer and button stay on the window.
        // A step with nobody online told nobody, so the mark waits for one that did. With the rule off every step tells it.
        const bool once = rules_.settings().empty_seat_windows.has_value();
        const bool rolled = once && e.state == State::RegistrationPeriod && e.phase_started_at < e.registration_start;
        const int64_t began = std::min(e.phase_started_at, e.registration_start);
        begin_cycle(e, def, now, CycleKind::Unscheduled);
        if (once && (rolled || !online.empty())) e.phase_started_at = began;
        if (!rolled)
            said = fmt::format("No candidate stands for mayor of {}. Registration stays open until {}.", name, utc(e.phase_ends_at));
    } else {
        enter_post(e, def, at);
        said = fmt::format("No candidate stands for mayor of {}, so no vote is held.", name);
    }
    if (said.empty()) return;
    for (const auto& key : online) sink_.send_callout(key, said);
}

MayorElections::Count MayorElections::decide(MayorElection& e, int64_t at) {
    const auto name = sink_.node_name(e.node);
    // A candidate who is no longer a citizen of the node (renounced, moved, deleted) is not counted. A store that cannot
    // say is not "no longer a citizen": the count waits for it.
    std::vector<ElectionCandidate> eligible;
    for (const auto& c : e.candidates) {
        const auto node = sink_.citizen_node(c.character_id);
        if (!node) {
            spdlog::warn("[Elections] {}: the citizenship of candidate {} could not be read; the count waits", name, c.name);
            return Count::Unfinished;
        }
        if (*node == e.node) eligible.push_back(c);
    }
    auto tally = instant_runoff(eligible, e.ballots);
    // Candidates and no ballot naming one: all tied at 0, so a tie's rule, the earliest registered, takes an empty seat
    // rather than leave a quiet town mayorless cycle after cycle. A seated mayor stays. Retail's answer is UNKNOWN.
    if (!tally && !eligible.empty() && !sink_.seated_mayor(e.node)) tally = Tally{eligible.front().character_id, 0, 0};
    if (!tally) {
        spdlog::info("[Elections] {}: {} candidate(s), {} ballot(s), no winner; the mayor stays who it was", name,
                     eligible.size(), e.ballots.size());
        return Count::NoWinner;
    }
    const auto winner = std::find_if(eligible.begin(), eligible.end(),
                                     [&](const ElectionCandidate& c) { return c.character_id == tally->winner; });
    if (!sink_.appoint(e.node, winner->character_id, winner->name)) {
        spdlog::warn("[Elections] {}: {} won with {} vote(s) but could not be appointed; the count waits", name,
                     winner->name, tally->votes);
        return Count::Unfinished;
    }
    e.last_result = ElectionResult{winner->character_id, winner->name, tally->votes, at};
    spdlog::info("[Elections] {}: {} is elected mayor with {} vote(s) of {} ballot(s) after {} round(s)", name,
                 winner->name, tally->votes, e.ballots.size(), tally->rounds);
    // [NodeInstance] MayoralVoteWin and YouAreMayor (retail locres, the Alpha-One string set; when retail sends them is
    // INFERRED).
    const auto announcement = fmt::format("{} has been elected Mayor of the {} Node with {} vote{}", winner->name, name,
                                          tally->votes, plural(tally->votes));
    for (const auto& key : sink_.online_citizens(e.node)) sink_.send_callout(key, announcement);
    if (const auto key = sink_.client_of(winner->character_id))
        sink_.send_callout(*key, fmt::format("Congratulations! You are now Mayor of the {} Node", name));
    return Count::Elected;
}

bool MayorElections::advance(MayorElection& e, int64_t now) {
    const auto* def = rules_.definition_of(e.node);
    if (!def) return false;
    bool changed = false;
    const bool calendar_only = rules_.settings().calendar_only;
    // calendar_only: the node's cycle is the global calendar's, so it joins a registration that is running, as one that was
    // on the calendar from its start (candidates and ballots of an earlier cycle are gone).
    const auto join_calendar = [&] {
        from_calendar(e, *def, now);
        e.candidates.clear();
        e.ballots.clear();
        e.retry_at = 0;
        e.count_attempts = 0;
    };
    // Whatever led here -- the last candidate withdrawn, a stored row, a rebuild, a GM's phase -- a vote with nobody to vote
    // for stops, and an empty seat with enough citizens does not wait for the calendar (unless calendar_only: then it joins a
    // registration the calendar is in, and otherwise waits).
    if (e.state == State::ActiveElection && e.candidates.empty()) {
        nobody_stood(e, *def, now, now);
        changed = true;
    } else if (e.state == State::PostElection && !sink_.seated_mayor(e.node) && minimum_met(e.node)) {
        if (!calendar_only) {
            begin_cycle(e, *def, now, CycleKind::Unscheduled);
            changed = true;
        } else if (registration_running(*def, now)) {
            // Nothing else is done outside the window: the seat waits, and `changed` stays false so no tick saves or pushes.
            join_calendar();
            changed = true;
        }
    } else if (e.state == State::AwaitingFirstElection && e.phase_ends_at > now && skips_wait(e) && minimum_met(e.node)) {
        // NOT retail: a town with no mayor and the citizens does not sit out first_election_delay_s; the case below opens it.
        // With too few the wait stands, for a mayor seated before they come.
        e.phase_ends_at = now;
        changed = true;
    }
    if (changed) spdlog::info("[Elections] {}: {} until {}", sink_.node_name(e.node), state_name(e.state), utc(e.phase_ends_at));
    for (int guard = 0; guard < 64 && e.phase_ends_at <= now; ++guard) {
        switch (e.state) {
            case State::AwaitingFirstElection: {
                // An empty seat opens the first tick the minimum is met, as a term does; the citizens are a cached read.
                const bool no_wait = skips_wait(e);
                if (e.retry_at > now && !no_wait) return changed;
                if (!minimum_met(e.node)) {
                    if (!e.retry_at)
                        spdlog::info("[Elections] {}: {} of {} citizens; the first registration waits",
                                     sink_.node_name(e.node), sink_.citizen_count(e.node),
                                     rules_.minimum_citizens(e.node));
                    e.retry_at = now + kRetrySeconds;
                    return changed;
                }
                if (calendar_only) {
                    // The wait is over: join the registration that is running, else wait for the next one. No cycle of its own.
                    if (registration_running(*def, now)) join_calendar();
                    else {
                        e.phase_ends_at = calendar::next_cycle_after(*def, now).registration_start;
                        e.retry_at = 0;
                    }
                    break;
                }
                // On time, from the boundary; after a wait for citizens, or with no wait, from now.
                begin_cycle(e, *def, e.retry_at || no_wait ? now : e.phase_ends_at, CycleKind::FirstTime);
                break;
            }
            case State::RegistrationPeriod:
                if (e.candidates.empty()) {
                    nobody_stood(e, *def, e.phase_ends_at, now);
                    break;
                }
                // The whole vote fell inside downtime: no client ever saw it, so it decides nothing. On an empty seat, nor does
                // one that only opened in downtime: what is left may be seconds, and no ballot would seat the earliest candidate.
                if (now >= e.election_end ||
                    (e.ballots.empty() && now - e.election_start >= kMissedVoteSeconds && under_empty_seat_rule(e))) {
                    reopen_vote(e, *def, now);
                    break;
                }
                e.state = State::ActiveElection;
                e.phase_started_at = e.election_start;
                e.phase_ends_at = e.election_end;
                break;
            case State::ActiveElection:
                // Its end fell inside downtime and nobody had voted: the same. With a ballot the count runs.
                if (e.ballots.empty() && now - e.election_end >= kMissedVoteSeconds) {
                    reopen_vote(e, *def, now);
                    break;
                }
                e.state = State::AwaitingElectionResults;
                e.phase_started_at = e.election_end;
                e.phase_ends_at = e.results_at;
                break;
            case State::AwaitingElectionResults:
                if (decide(e, e.results_at) == Count::Unfinished) {
                    // The store could not answer: the count is no result. It runs again in kRetrySeconds with the
                    // candidates and ballots kept (and saved), the results time unchanged, for up to kCountAttempts.
                    if (++e.count_attempts < kCountAttempts) {
                        e.phase_ends_at = now + kRetrySeconds;
                        save(e);
                        return changed;
                    }
                    spdlog::error("[Elections] {}: the count could not finish in {} tries; the cycle ends without it and "
                                  "the mayor stays who it was", sink_.node_name(e.node), e.count_attempts);
                }
                enter_post(e, *def, e.results_at);
                break;
            case State::PostElection: {
                const int64_t at = e.phase_ends_at;
                const auto term_s = rules_.settings().term_s;
                if (!minimum_met(e.node)) {
                    // INFERRED: no registration opens below the minimum; the term runs on to the next cycle's.
                    e.phase_ends_at = term_s ? now + term_s : calendar::next_cycle_after(*def, at + 1).registration_start;
                    spdlog::info("[Elections] {}: {} of {} citizens; no registration until {}", sink_.node_name(e.node),
                                 sink_.citizen_count(e.node), rules_.minimum_citizens(e.node), utc(e.phase_ends_at));
                    break;
                }
                if (term_s) {
                    begin_cycle(e, *def, now, CycleKind::Scheduled);
                    break;
                }
                // A catch-up lands here when a cycle with no winner ended before a calendar registration already past. An empty
                // seat does not wait for the calendar, as at the top of advance().
                if (under_empty_seat_rule(e)) {
                    begin_cycle(e, *def, now, CycleKind::Unscheduled);
                    break;
                }
                from_calendar(e, *def, at);
                e.candidates.clear();
                e.ballots.clear();
                break;
            }
        }
        changed = true;
        spdlog::info("[Elections] {}: {} until {}", sink_.node_name(e.node), state_name(e.state), utc(e.phase_ends_at));
    }
    return changed;
}

// ---- the entrances -------------------------------------------------------------------------------------------------

bool MayorElections::start() {
    if (!sink_.levels_loaded()) {
        spdlog::warn("[Elections] the node levels are not loaded yet; trying again in a minute");
        return false;
    }
    std::map<int64_t, MayorElection> stored;
    std::map<int64_t, aoc::world::NodeMayor> mayors;
    std::map<int64_t, int64_t> since;
    try {
        stored = repository_.load_all();
        mayors = sink_.mayors();
        since = sink_.level_since();
    } catch (const std::exception& ex) {
        spdlog::warn("[Elections] the stored elections, mayors or level times could not be read ({}); trying again in a "
                     "minute", ex.what());
        return false;
    }
    const auto now = sink_.now_unix();
    elections_.clear();
    int rebuilt = 0;
    for (const auto node : rules_.nodes()) {
        if (sink_.node_level(node) < kVillage) continue;
        const auto* def = rules_.definition_of(node);
        if (const auto it = stored.find(node); it != stored.end()) {
            elections_[node] = it->second;
            continue;
        }
        MayorElection e;
        e.node = node;
        if (mayors.count(node)) {
            rebuild_on_calendar(e, *def, now);
        } else {
            // A Village without a mayor: no wait (NOT retail, ElectionRules::empty_seat_skips_wait), so its first election
            // opens now on an empty seat's windows, or the first tick the minimum is met. With that rule off or in the test
            // cycle: the wait from its level time, then the first election on the FirstTime windows counted from the wait's
            // end -- the same windows after every restart, so restarts cannot keep it from finishing; advance() brings it up
            // to now. Once those windows are over (it found no winner, or the citizens were too few to open it), the node
            // follows the calendar like one whose first election found no winner. A row held shut for the citizens keeps the
            // wait from its level time either way, for a mayor seated before they come.
            const auto at = since.find(node);
            const int64_t reached = at == since.end() ? 0 : at->second;
            const int64_t wait_ends = reached + rules_.settings().first_election_delay_s;
            const int64_t opens = rules_.empty_seat_skips_wait() ? now : wait_ends;
            const auto w = rules_.windows_for(*def, true);
            // calendar_only: no first election of its own; the stored wait is all, and advance() joins the calendar's
            // registration when it is over (a wait long past included).
            if (!rules_.settings().calendar_only && now >= opens + w.registration_s + w.election_s + w.results_s) {
                rebuild_on_calendar(e, *def, now);
            } else {
                e.state = State::AwaitingFirstElection;
                e.kind = CycleKind::FirstTime;
                e.phase_started_at = reached;
                e.phase_ends_at = wait_ends;
                // Below the minimum the wait goes on: advance() opens the election when the citizens are there.
                if (!rules_.settings().calendar_only && opens <= now && minimum_met(node)) {
                    begin_cycle(e, *def, opens, CycleKind::FirstTime);
                    advance(e, now);
                }
            }
        }
        ++rebuilt;
        elections_[node] = e;
        save(e);
    }
    // A cycle stored before the seat emptied or before this rule (a 24 h registration, a calendar vote) runs on an empty
    // seat's windows from here.
    for (auto& [node, e] : elections_)
        if (shrink_on_empty_seat(e, *rules_.definition_of(node), now)) save(e);
    started_ = true;
    next_ban_check_ = now + rules_.settings().ban_check_s;
    spdlog::info("[Elections] {} Village+ node(s) hold an election ({} read from the store, {} rebuilt from the mayors and "
                 "level times)", elections_.size(), elections_.size() - rebuilt, rebuilt);
    for (const auto& [node, e] : elections_)
        spdlog::info("[Elections] {}: {} until {}", sink_.node_name(node), state_name(e.state), utc(e.phase_ends_at));
    return true;
}

void MayorElections::tick() {
    const auto now = sink_.now_unix();
    if (now == last_tick_) return;
    last_tick_ = now;
    if (!started_) {
        if (now < next_start_try_) return;
        next_start_try_ = now + 60;
        if (!start()) return;
    }
    std::vector<int64_t> changed;
    for (auto& [node, e] : elections_)
        if (advance(e, now)) changed.push_back(node);
    for (const auto node : changed) {
        if (const auto* e = election(node)) save(*e);
        push(node);
    }
    if (now >= next_ban_check_) {
        next_ban_check_ = now + rules_.settings().ban_check_s;
        check_bans();
    }
}

void MayorElections::check_bans() {
    std::vector<int64_t> banned;
    try {
        banned = sink_.banned_mayor_nodes();
    } catch (const std::exception& ex) {
        spdlog::warn("[Elections] the mayors' accounts could not be read for a ban: {}", ex.what());
        return;
    }
    for (const auto node : banned) {
        if (!elections_.count(node)) continue;
        spdlog::info("[Elections] {}: the mayor's account is banned; the office is vacated", sink_.node_name(node));
        if (sink_.vacate(node, "banned")) on_vacancy(node);  // the vacancy listener calls it too; a second call does nothing
    }
}

void MayorElections::level_changed(int64_t node, uint8_t level) {
    if (!started_) return;  // start() reads every level when it runs
    const auto it = elections_.find(node);
    if (level >= kVillage) {
        if (it != elections_.end() || !rules_.definition_of(node)) return;
        MayorElection e;
        e.node = node;
        e.state = State::AwaitingFirstElection;
        e.kind = CycleKind::FirstTime;
        e.phase_started_at = sink_.now_unix();
        e.phase_ends_at = e.phase_started_at + rules_.settings().first_election_delay_s;
        elections_[node] = e;
        save(e);
        spdlog::info("[Elections] {} reached Village: AwaitingFirstElection until {}", sink_.node_name(node),
                     utc(e.phase_ends_at));
        push(node);
    } else if (it != elections_.end()) {
        // UNKNOWN in retail: the cycle is cancelled; the mayor (player.node_roles) is left as it is.
        elections_.erase(it);
        try {
            repository_.remove(node);
        } catch (const std::exception& ex) {
            spdlog::warn("[Elections] the election of {} could not be removed: {}", sink_.node_name(node), ex.what());
        }
        spdlog::info("[Elections] {} fell below Village (level {}): its election is cancelled", sink_.node_name(node),
                     level);
        push(node);
    }
}

void MayorElections::on_vacancy(int64_t node) {
    const auto it = elections_.find(node);
    if (it == elections_.end()) return;
    auto& e = it->second;
    const auto name = sink_.node_name(node);
    if (e.state == State::AwaitingFirstElection) {
        // The first election fills the seat. With an empty seat and the citizens the next tick opens it (advance()), whatever
        // is left of the wait. With calendar_only the wait stands and ends in the calendar's registration.
        if (rules_.settings().calendar_only) {
            spdlog::info("[Elections] {} has no mayor; its wait ends {}, then it joins the calendar's registration", name,
                         utc(e.phase_ends_at));
            return;
        }
        spdlog::info("[Elections] {} has no mayor; its first election, {}, fills the seat", name,
                     !rules_.empty_seat_skips_wait() ? "due " + utc(e.phase_ends_at)
                     : minimum_met(node)             ? std::string("opening now")
                                                     : std::string("opening at the minimum citizens"));
        return;
    }
    if (e.state != State::PostElection) {
        spdlog::info("[Elections] {} has no mayor; the {} running fills the seat", name, state_name(e.state));
        // A calendar's registration or vote that has just lost its mayor runs on an empty seat's windows from here.
        if (shrink_on_empty_seat(e, *rules_.definition_of(node), sink_.now_unix())) {
            save(e);
            push(node);
        }
        return;
    }
    if (rules_.settings().calendar_only) {
        // The next tick (advance()) joins a registration that is running; otherwise the calendar's next one opens by itself.
        spdlog::info("[Elections] {} has no mayor; the seat waits for the calendar's next registration", name);
        return;
    }
    if (!minimum_met(node)) {
        spdlog::info("[Elections] {} has no mayor; {} of {} citizens, so no unscheduled election", name,
                     sink_.citizen_count(node), rules_.minimum_citizens(node));
        return;
    }
    begin_cycle(e, *rules_.definition_of(node), sink_.now_unix(), CycleKind::Unscheduled);
    save(e);
    spdlog::info("[Elections] {} has no mayor: an unscheduled election, registration until {}", name,
                 utc(e.phase_ends_at));
    push(node);
}

void MayorElections::citizenship_changed(const std::string& character_id, int64_t citizen) {
    for (auto& [node, e] : elections_) {
        if (node == citizen) continue;  // a citizen of this node: its candidacy and ballot stand
        const auto candidates = e.candidates.size(), ballots = e.ballots.size();
        std::erase_if(e.candidates, [&](const ElectionCandidate& c) { return c.character_id == character_id; });
        std::erase_if(e.ballots, [&](const ElectionBallot& b) { return b.voter_id == character_id; });
        if (e.candidates.size() == candidates && e.ballots.size() == ballots) continue;
        save(e);
        spdlog::info("[Elections] {}: {} is no longer its citizen; {} candidacy and {} ballot withdrawn", sink_.node_name(node),
                     character_id, candidates - e.candidates.size(), ballots - e.ballots.size());
        push(node);
    }
}

void MayorElections::character_deleted(const std::string& character_id) { citizenship_changed(character_id, 0); }

std::optional<std::string> MayorElections::register_candidate(const ElectionCharacter& who, int64_t node,
                                                              bool any_running_phase) {
    if (!node) return std::string("You must be a citizen of a node to run for mayor.");
    const auto name = sink_.node_name(node);
    const auto it = elections_.find(node);
    if (it == elections_.end()) return fmt::format("{} holds no mayoral election.", name);
    auto& e = it->second;
    if (who.citizen != node) return fmt::format("You must be a citizen of {} to run for its mayor.", name);
    if (any_running_phase ? !running(e.state) : e.state != State::RegistrationPeriod)
        return fmt::format("Candidate registration for mayor of {} is not open.", name);
    for (const auto& c : e.candidates) {
        if (c.character_id == who.id) return fmt::format("You are already a candidate for mayor of {}.", name);
        if (c.account == who.account)
            return fmt::format("Another character of your account is already a candidate for mayor of {}.", name);
    }
    e.candidates.push_back({who.id, who.name, who.account, sink_.now_unix()});
    save(e);
    spdlog::info("[Elections] {}: {} registers as a candidate ({} now)", name, who.name, e.candidates.size());
    return std::nullopt;
}

std::optional<std::string> MayorElections::cast(const ElectionCharacter& who, std::vector<std::string> ranked,
                                                bool& replaced, bool* unchanged) {
    replaced = false;
    if (!who.citizen) return std::string("You must be a citizen of a node to vote for its mayor.");
    const auto name = sink_.node_name(who.citizen);
    const auto it = elections_.find(who.citizen);
    if (it == elections_.end()) return fmt::format("{} holds no mayoral election.", name);
    auto& e = it->second;
    if (e.state != State::ActiveElection) return fmt::format("Voting for mayor of {} is not open.", name);
    // One ballot per account (AccountBallot::Refuse, the user's rule): another character's ballot, in any running
    // election, keeps this one out; the voter's own may be changed below.
    if (account_ballot_ == AccountBallot::Refuse)
        for (const auto& running_election : elections_)
            for (const auto& b : running_election.second.ballots)
                if (b.account == who.account && b.voter_id != who.id) return std::string(kAccountAlreadyVoted);
    if (ranked.empty()) return std::string("Choose a candidate to vote for.");
    if (static_cast<int32_t>(ranked.size()) > rules_.ranked_limit())
        return fmt::format("A ballot may rank at most {} candidates.", rules_.ranked_limit());
    for (size_t i = 0; i < ranked.size(); ++i) {
        if (std::find(ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(i), ranked[i]) !=
            ranked.begin() + static_cast<std::ptrdiff_t>(i))
            return std::string("A ballot may name each candidate once.");
        if (std::none_of(e.candidates.begin(), e.candidates.end(),
                         [&](const ElectionCandidate& c) { return c.character_id == ranked[i]; }))
            return fmt::format("That candidate is not running for mayor of {}.", name);
    }
    // A connection's ballot: every save below is a transaction under client_mu_, so a resent ballot must cost none and a
    // changing one only one every kBallotChangeSeconds. The time is the earlier ballot's, so it holds across nodes and restarts,
    // and across characters where AccountBallot::Replace lets one past the check above; a cast time ahead of the clock
    // locks nobody out. A ballot is the voter's by its account or by its own id, as the erase below reads it.
    if (unchanged) {
        const auto now = sink_.now_unix();
        for (const auto& [node, other] : elections_) {
            for (const auto& b : other.ballots) {
                if (b.account != who.account && b.voter_id != who.id) continue;
                if (node == who.citizen && b.voter_id == who.id && b.ranked == ranked) {
                    *unchanged = true;
                    return std::nullopt;
                }
                if (now >= b.cast_at && now - b.cast_at < kBallotChangeSeconds) return std::string(kBallotTooSoon);
            }
        }
    }
    // One live ballot per account, in any node (retail's callout): the earlier one goes, wherever it is -- the voter's own,
    // or, with AccountBallot::Replace, another character's (with Refuse that one was refused above). The voter's own goes
    // whatever key it was stored under: a development character's ballot cast before election_account_key read "local"
    // as the development account was stored under "local".
    for (auto& [node, other] : elections_) {
        const auto before = other.ballots.size();
        std::erase_if(other.ballots,
                      [&](const ElectionBallot& b) { return b.account == who.account || b.voter_id == who.id; });
        if (other.ballots.size() != before) {
            replaced = true;
            if (node != who.citizen) save(other);
        }
    }
    e.ballots.push_back({who.id, who.account, std::move(ranked), sink_.now_unix()});
    save(e);
    spdlog::info("[Elections] {}: {} casts a ballot{} ({} now)", name, who.name, replaced ? ", replacing the account's earlier one" : "",
                 e.ballots.size());
    return std::nullopt;
}

bool MayorElections::register_from(const std::string& client_key, const ElectionCharacter& who, int64_t node, const char* via) {
    if (const auto refusal = register_candidate(who, node, false)) {
        sink_.send_callout(client_key, *refusal);  // NOT retail: no capture holds a 397 refused
        spdlog::info("[Elections] {} may not register ({}): {}", who.name, via, *refusal);
        return false;
    }
    // NOT retail wording: no capture holds a 397's answer.
    sink_.send_callout(client_key, fmt::format("You are now a candidate for mayor of {}.", sink_.node_name(node)));
    sink_.send_window(client_key);
    // The node's other online citizens hold a 209 from before this registration (the cycle's start, a phase change or their
    // last 862); a window already open would list the candidates it was sent. They get the new list now, not at the next
    // phase change.
    for (const auto& key : sink_.online_citizens(node))
        if (key != client_key) sink_.send_window(key);
    return true;
}

bool MayorElections::on_add_candidate(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    return who && register_from(client_key, *who, who->citizen, "397");
}

bool MayorElections::on_dialogue_register(const std::string& client_key, int64_t node) {
    const auto who = sink_.character(client_key);
    return who && register_from(client_key, *who, node, "the Sheriff");
}

bool MayorElections::on_ranked_vote(const std::string& client_key, const std::vector<CitizenshipGuid>& guids) {
    const auto who = sink_.character(client_key);
    if (!who) return false;
    // The guids name candidates; an all-zero one (the 209's padding) names nobody.
    std::vector<std::string> ranked;
    const auto* e = election(who->citizen);
    for (const auto& guid : guids) {
        if (guid == CitizenshipGuid{}) continue;
        std::string id;
        if (e)
            for (const auto& c : e->candidates)
                if (guid_of(c.character_id) == guid) id = c.character_id;
        ranked.push_back(id.empty() ? fmt::format("{:08x}{:08x}{:08x}{:08x}", guid[0], guid[1], guid[2], guid[3]) : id);
    }
    // The shipping client sends one choice, and every ballot of f227 and f249 holds one. A second can only be a crafted 763,
    // and would let that voter's ballot pass on in the count where nobody else's can.
    if (ranked.size() > 1) {
        sink_.send_callout(client_key, kBallotOneChoice);
        spdlog::info("[Elections] {}'s ballot (763) is refused: it names {} candidates", who->name, ranked.size());
        return false;
    }
    bool replaced = false, unchanged = false;
    if (const auto refusal = cast(*who, std::move(ranked), replaced, &unchanged)) {
        sink_.send_callout(client_key, *refusal);  // NOT retail: no capture holds a 763 refused
        spdlog::info("[Elections] {}'s ballot (763) is refused: {}", who->name, *refusal);
        return false;
    }
    if (unchanged) {
        // Nothing stored and no 209: the client's own 862 after a 763 brings the window (docs/mayor-elections.md section 3).
        sink_.send_callout(client_key, kBallotRecorded);
        return true;
    }
    if (replaced) sink_.send_callout(client_key, kBallotReplaced);
    sink_.send_callout(client_key, kBallotRecorded);
    sink_.send_window(client_key);
    return true;
}

int64_t MayorElections::entry_end(int64_t node, State state, int64_t end) const {
    const auto* def = rules_.definition_of(node);
    if (!def || notification_timer_ == NotificationTimer::Retail) return end;
    constexpr int64_t kDay = 86400;
    switch (state) {
        case State::RegistrationPeriod: return end - def->registration_days * kDay;
        case State::ActiveElection: return end - def->election_days * kDay;
        case State::AwaitingElectionResults: return end - def->results_hour * kDay;
        default: return end;  // the client adds nothing at 0 and 4
    }
}

void MayorElections::fill(EssentialCitizenshipWindowData& window, int64_t node, const std::string& viewer_id) const {
    const auto* e = election(node);
    if (!e) return;
    const auto now = sink_.now_unix();
    window.election_state = static_cast<uint8_t>(e->state);
    window.countdown = static_cast<int32_t>(std::clamp<int64_t>(e->phase_ends_at - now, 0, INT32_MAX));
    window.map08.clear();
    window.map58.clear();
    if (running(e->state)) {
        const auto limit = static_cast<size_t>(rules_.ranked_limit());
        const auto viewer = guid_of(viewer_id);
        for (const auto& b : e->ballots) {
            const auto voter = guid_of(b.voter_id);
            if (ballot_view_ == BallotView::Own && (viewer == CitizenshipGuid{} || voter != viewer)) continue;
            CitizenshipMapEntryA entry;
            entry.guid = voter;  // AccountId is sent empty (W5)
            for (const auto& id : b.ranked) entry.members.push_back(guid_of(id));
            entry.members.resize(std::max(limit, entry.members.size()), CitizenshipGuid{});
            window.map08.push_back(std::move(entry));
        }
        for (const auto& c : e->candidates) window.map58.push_back({guid_of(c.character_id), c.name});
    }
    // The cycle's notifications, newest first (W7).
    std::vector<CitizenshipNotification> entries;
    switch (e->state) {
        case State::AwaitingFirstElection:
            entries.push_back(state_entry(e->state, e->phase_started_at, e->phase_ends_at));
            break;
        case State::AwaitingElectionResults:
            entries.push_back(state_entry(State::AwaitingElectionResults, e->election_end,
                                          entry_end(node, State::AwaitingElectionResults, e->results_at)));
            [[fallthrough]];
        case State::ActiveElection:
            entries.push_back(state_entry(State::ActiveElection, e->election_start,
                                          entry_end(node, State::ActiveElection, e->election_end)));
            [[fallthrough]];
        case State::RegistrationPeriod:
            entries.push_back(state_entry(State::RegistrationPeriod, e->registration_start,
                                          entry_end(node, State::RegistrationPeriod, e->election_start)));
            break;
        case State::PostElection:
            entries.push_back(state_entry(State::PostElection, e->phase_started_at, e->phase_ends_at));
            if (e->last_result && e->last_result->decided_at == e->phase_started_at) {
                // INFERRED: NodeNotification_MayorElected names the mayor (FNodeNotificationDetails.MayorName, +0x18);
                // its other leaves as every non-election entry carries them.
                CitizenshipNotification elected;
                elected.type = kMayorElected;
                elected.t08 = elected.t10 = e->last_result->decided_at + 1;
                elected.s18 = e->last_result->winner_name;
                elected.u29 = 5;
                elected.u28 = 4;
                elected.u71 = kNoWarEndReason;
                entries.push_back(std::move(elected));
            }
            break;
    }
    for (auto& entry : entries) {
        const auto at = std::find_if(window.notifications.begin(), window.notifications.end(),
                                     [&](const CitizenshipNotification& n) { return n.t08 < entry.t08; });
        window.notifications.insert(at, std::move(entry));
    }
}

// ---- GM tools ------------------------------------------------------------------------------------------------------

CommandAnswer MayorElections::describe(int64_t node) const {
    const auto name = sink_.node_name(node);
    const auto* e = election(node);
    if (!e) return CommandAnswer::refused("not_found", fmt::format("{} holds no mayoral election (it needs a definition and Village, level 3)", name));
    const auto now = sink_.now_unix();
    CommandAnswer out;
    out.say(fmt::format("{}: {}{} until {} ({} s); citizens {} of {}", name, state_name(e->state),
                        e->unscheduled ? " (unscheduled)" : e->kind == CycleKind::FirstTime ? " (first election)" : "",
                        utc(e->phase_ends_at), std::max<int64_t>(0, e->phase_ends_at - now), sink_.citizen_count(node),
                        rules_.minimum_citizens(node)));
    if (running(e->state)) {
        std::map<std::string, int32_t> first;
        for (const auto& b : e->ballots)
            if (!b.ranked.empty()) ++first[b.ranked.front()];
        std::string list;
        for (const auto& c : e->candidates)
            list += fmt::format("{}{} ({})", list.empty() ? "" : ", ", c.name, first[c.character_id]);
        out.say(fmt::format("Candidates ({}): {}; ballots {}; voting {} to {}", e->candidates.size(),
                            list.empty() ? "none" : list, e->ballots.size(), utc(e->election_start), utc(e->election_end)));
    }
    out.say(fmt::format("Mayor: {}", sink_.seated_mayor(node).value_or("none")));
    if (e->last_result)
        out.say(fmt::format("Last result: {} with {} vote{} at {}", e->last_result->winner_name, e->last_result->votes,
                            plural(e->last_result->votes), utc(e->last_result->decided_at)));
    out.data = {{"state", static_cast<int>(e->state)}, {"ends_at", e->phase_ends_at},
                {"candidates", e->candidates.size()}, {"ballots", e->ballots.size()}};
    return out;
}

CommandAnswer MayorElections::force(int64_t node, State target, std::optional<int64_t> seconds) {
    const auto name = sink_.node_name(node);
    const auto it = elections_.find(node);
    const auto* def = rules_.definition_of(node);
    if (it == elections_.end() || !def)
        return CommandAnswer::refused("not_found", fmt::format("{} holds no mayoral election (it needs a definition and Village, level 3)", name));
    if (seconds && *seconds < 0) return CommandAnswer::refused("bad_params", "The seconds may not be negative");
    auto& e = it->second;
    const auto now = sink_.now_unix();
    // A GM's windows, on either seat. They stand: shrink_on_empty_seat runs at a start and a vacancy, never on a tick.
    const auto w = rules_.first_time(*def);
    const bool fresh = !running(e.state);
    switch (target) {
        case State::AwaitingFirstElection:
            e.candidates.clear();
            e.ballots.clear();
            e.state = target;
            e.kind = CycleKind::FirstTime;
            e.unscheduled = false;
            e.phase_started_at = now;
            e.phase_ends_at = now + seconds.value_or(rules_.settings().first_election_delay_s);
            e.retry_at = 0;
            e.count_attempts = 0;
            break;
        case State::RegistrationPeriod:
        case State::ActiveElection:
        case State::AwaitingElectionResults:
            if (fresh) {
                e.candidates.clear();
                e.ballots.clear();
                e.registration_start = e.election_start = e.election_end = now;
            }
            if (target == State::RegistrationPeriod) {
                if (e.state != State::RegistrationPeriod) e.registration_start = now;
                e.election_start = now + seconds.value_or(w.registration_s);
                e.election_end = e.election_start + w.election_s;
                e.results_at = e.election_end + w.results_s;
                e.phase_started_at = e.registration_start;
                e.phase_ends_at = e.election_start;
            } else if (target == State::ActiveElection) {
                if (e.state != State::ActiveElection) e.election_start = now;
                e.election_end = now + seconds.value_or(w.election_s);
                e.results_at = e.election_end + w.results_s;
                e.phase_started_at = e.election_start;
                e.phase_ends_at = e.election_end;
            } else {
                if (e.state != State::AwaitingElectionResults) e.election_end = now;
                e.results_at = now + seconds.value_or(w.results_s);
                e.phase_started_at = e.election_end;
                e.phase_ends_at = e.results_at;
            }
            e.state = target;
            e.kind = CycleKind::Unscheduled;
            e.unscheduled = true;
            e.retry_at = 0;
            e.count_attempts = 0;
            break;
        case State::PostElection:
            enter_post(e, *def, now);
            if (seconds) e.phase_ends_at = now + *seconds;
            break;
    }
    save(e);
    spdlog::info("[Elections] {}: {} forced until {}", name, state_name(e.state), utc(e.phase_ends_at));
    push(node);
    return describe(node);
}

CommandAnswer MayorElections::gm_candidate(const ElectionCharacter& who, int64_t node, bool remove) {
    const auto name = sink_.node_name(node);
    if (remove) {
        const auto it = elections_.find(node);
        if (it == elections_.end()) return CommandAnswer::refused("not_found", fmt::format("{} holds no mayoral election", name));
        const auto before = it->second.candidates.size();
        std::erase_if(it->second.candidates, [&](const ElectionCandidate& c) { return c.character_id == who.id; });
        if (it->second.candidates.size() == before)
            return CommandAnswer::refused("not_found", fmt::format("{} is not a candidate for mayor of {}", who.name, name));
        save(it->second);
        push(node);
        CommandAnswer out;
        out.say(fmt::format("{} is no longer a candidate for mayor of {}", who.name, name));
        return out;
    }
    if (const auto refusal = register_candidate(who, node, true)) return CommandAnswer::refused("refused", *refusal);
    push(node);
    CommandAnswer out;
    out.say(fmt::format("{} is now a candidate for mayor of {}", who.name, name));
    return out;
}

CommandAnswer MayorElections::gm_ballot(const ElectionCharacter& who, const std::vector<std::string>& candidate_names) {
    const auto* e = election(who.citizen);
    if (!e) return CommandAnswer::refused("not_found", fmt::format("{} is not a citizen of a node that holds an election", who.name));
    std::vector<std::string> ranked;
    for (const auto& wanted : candidate_names) {
        const auto c = std::find_if(e->candidates.begin(), e->candidates.end(),
                                    [&](const ElectionCandidate& c) { return lowered(c.name) == lowered(wanted); });
        if (c == e->candidates.end())
            return CommandAnswer::refused("not_found", fmt::format("No candidate named \"{}\" in {}", wanted, sink_.node_name(who.citizen)));
        ranked.push_back(c->character_id);
    }
    bool replaced = false;
    if (const auto refusal = cast(who, std::move(ranked), replaced)) return CommandAnswer::refused("refused", *refusal);
    CommandAnswer out;
    if (replaced) out.say(fmt::format("{}: {}", who.name, kBallotReplaced));
    out.say(fmt::format("{}: {}", who.name, kBallotRecorded));
    return out;
}

}  // namespace aoc::elections
