#include "features/elections/data/election_rules.h"

#include <fstream>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::elections {

const char* state_name(MayorElectionState state) {
    switch (state) {
        case MayorElectionState::AwaitingFirstElection: return "AwaitingFirstElection";
        case MayorElectionState::RegistrationPeriod: return "RegistrationPeriod";
        case MayorElectionState::ActiveElection: return "ActiveElection";
        case MayorElectionState::AwaitingElectionResults: return "AwaitingElectionResults";
        case MayorElectionState::PostElection: return "PostElection";
    }
    return "?";
}

namespace calendar {
namespace {
constexpr int64_t kDay = 86400;
constexpr int64_t kHour = 3600;

int64_t floor_div(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

/// The civil (year, month) of a unix time, UTC (Howard Hinnant's civil_from_days).
std::pair<int64_t, int> month_of(int64_t t) {
    const int64_t z = floor_div(t, kDay) + 719468;
    const int64_t era = floor_div(z, 146097);
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    return {yoe + era * 400 + (month <= 2), month};
}

std::pair<int64_t, int> add_months(int64_t year, int month, int64_t k) {
    const int64_t index = year * 12 + (month - 1) + k;
    return {floor_div(index, 12), static_cast<int>(index - floor_div(index, 12) * 12) + 1};
}
}  // namespace

int64_t days_from_civil(int64_t year, int month, int64_t day) {
    year -= month <= 2;
    const int64_t era = floor_div(year, 400);
    const int64_t yoe = year - era * 400;
    const int64_t doy = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t results_at(const ElectionDefinition& def, int64_t end) {
    int64_t t = floor_div(end, kDay) * kDay + def.results_hour * kHour;
    if (t < end) t += kDay;
    return t;
}

CalendarCycle cycle(const ElectionDefinition& def, int64_t year, int month) {
    CalendarCycle out;
    out.election_start = days_from_civil(year, month, def.election_start_day) * kDay + def.election_start_hour * kHour;
    out.registration_start = out.election_start - static_cast<int64_t>(def.registration_days) * kDay;
    out.election_end = days_from_civil(year, month, def.election_start_day + def.election_days - 1) * kDay +
                       (def.election_end_hour + 1) * kHour;
    out.results_at = results_at(def, out.election_end);
    return out;
}

CalendarPhase phase_at(const ElectionDefinition& def, int64_t now) {
    const auto [year, month] = month_of(now);
    for (int64_t k = -2; k <= 2; ++k) {
        const auto [y, m] = add_months(year, month, k);
        const auto [ny, nm] = add_months(y, m, 1);
        const auto c = cycle(def, y, m);
        const auto next = cycle(def, ny, nm);
        CalendarPhase out;
        out.cycle = c;
        out.next = next;
        if (now >= c.registration_start && now < c.election_start) {
            out.state = MayorElectionState::RegistrationPeriod;
            out.start = c.registration_start, out.end = c.election_start;
        } else if (now >= c.election_start && now < c.election_end) {
            out.state = MayorElectionState::ActiveElection;
            out.start = c.election_start, out.end = c.election_end;
        } else if (now >= c.election_end && now < c.results_at) {
            out.state = MayorElectionState::AwaitingElectionResults;
            out.start = c.election_end, out.end = c.results_at;
        } else if (now >= c.results_at && now < next.registration_start) {
            out.state = MayorElectionState::PostElection;
            out.start = c.results_at, out.end = next.registration_start;
        } else {
            continue;
        }
        return out;
    }
    throw std::logic_error("election calendar: no phase holds the instant (a definition whose windows overlap)");
}

CalendarCycle next_cycle_after(const ElectionDefinition& def, int64_t t, bool* skipped) {
    if (skipped) *skipped = false;
    auto [year, month] = month_of(t);
    for (int k = -1; k <= 36; ++k) {
        const auto [y, m] = add_months(year, month, k);
        const auto c = cycle(def, y, m);
        if (c.registration_start < t) continue;
        if (c.election_start - t < static_cast<int64_t>(def.minimum_term_days) * kDay) {
            if (skipped) *skipped = true;
            continue;
        }
        return c;
    }
    throw std::logic_error("election calendar: no cycle within three years");
}
}  // namespace calendar

namespace {
FirstTimeWindows windows(const nlohmann::json& j) {
    FirstTimeWindows out;
    out.registration_s = j.at("registration_s").get<int64_t>();
    out.election_s = j.at("election_s").get<int64_t>();
    out.results_s = j.at("results_s").get<int64_t>();
    if (out.registration_s <= 0 || out.election_s <= 0 || out.results_s < 0)
        throw std::runtime_error("first-time windows must be positive");
    return out;
}

int64_t hex_or_zero(const nlohmann::json& j, const char* key) {
    if (!j.contains(key) || j.at(key).is_null()) return 0;
    return static_cast<int64_t>(std::stoull(j.at(key).get<std::string>(), nullptr, 16));
}
}  // namespace

ElectionSettings ElectionSettings::load(const std::filesystem::path& path) {
    ElectionSettings out;
    std::ifstream stream(path);
    if (!stream) return out;  // no file: off
    const auto j = nlohmann::json::parse(stream);
    out.enabled = j.value("enabled", false);
    out.first_election_delay_s = j.value("first_election_delay_s", out.first_election_delay_s);
    if (j.contains("minimum_citizens") && !j.at("minimum_citizens").is_null())
        out.minimum_citizens = j.at("minimum_citizens").get<int32_t>();
    if (j.contains("first_time_overrides") && !j.at("first_time_overrides").is_null())
        out.first_time_overrides = windows(j.at("first_time_overrides"));
    if (j.contains("empty_seat_windows")) {
        if (j.at("empty_seat_windows").is_null()) out.empty_seat_windows.reset();
        else out.empty_seat_windows = windows(j.at("empty_seat_windows"));
    }
    out.calendar_only = j.value("calendar_only", false);
    if (out.calendar_only) {
        // A missing key is null here (the default windows are no one's choice); an explicit object is refused.
        if (j.contains("empty_seat_windows") && !j.at("empty_seat_windows").is_null())
            throw std::runtime_error("config/elections.json: calendar_only needs \"empty_seat_windows\": null (its shrink would end a calendar vote early)");
        out.empty_seat_windows.reset();
    }
    out.ban_check_s = j.value("ban_check_s", out.ban_check_s);
    if (out.first_election_delay_s < 0 || out.ban_check_s <= 0 || (out.minimum_citizens && *out.minimum_citizens < 0))
        throw std::runtime_error("config/elections.json: a negative delay or minimum, or a ban check that is not positive");
    return out;
}

void ElectionSettings::test_cycle(int64_t seconds) {
    first_time_overrides = FirstTimeWindows{seconds, seconds, kTestResultsSeconds};
    first_election_delay_s = seconds;
    term_s = seconds;
    calendar_only = false;  // the test cycle has no calendar
}

ElectionRules::ElectionRules(std::vector<ElectionDefinition> definitions, std::map<int64_t, NodeElection> nodes,
                             int32_t ranked_limit, ElectionSettings settings)
    : nodes_(std::move(nodes)), ranked_limit_(ranked_limit), settings_(std::move(settings)) {
    for (auto& def : definitions) definitions_[def.id] = std::move(def);
    if (ranked_limit_ < 1) throw std::runtime_error("RankedChoiceVoteCountLimit must be at least 1");
    for (const auto& [node, election] : nodes_)
        if (election.definition && !definitions_.count(election.definition))
            throw std::runtime_error("a node names an election definition the data does not hold");
}

ElectionRules ElectionRules::load(const std::filesystem::path& design, ElectionSettings settings) {
    std::ifstream stream(design);
    if (!stream) throw std::runtime_error("cannot open " + design.string());
    const auto j = nlohmann::json::parse(stream);
    std::vector<ElectionDefinition> definitions;
    for (const auto& d : j.at("definitions")) {
        ElectionDefinition def;
        def.id = hex_or_zero(d, "id");
        def.name = d.at("name").get<std::string>();
        def.registration_days = d.at("registration_days").get<int32_t>();
        def.election_start_day = d.at("election_start_day").get<int32_t>();
        def.election_start_hour = d.at("election_start_hour").get<int32_t>();
        def.election_days = d.at("election_days").get<int32_t>();
        def.election_end_hour = d.at("election_end_hour").get<int32_t>();
        def.results_hour = d.at("results_hour").get<int32_t>();
        def.minimum_term_days = d.at("minimum_term_days").get<int32_t>();
        def.required_quest = hex_or_zero(d, "required_quest");
        def.first_time = windows(d.at("first_time"));
        if (def.election_days < 1 || def.registration_days < 0 || def.election_start_day < 1 ||
            def.election_start_hour < 0 || def.election_start_hour > 23 || def.election_end_hour < 0 ||
            def.election_end_hour > 23 || def.results_hour < 0 || def.results_hour > 23)
            throw std::runtime_error(design.string() + ": " + def.name + " has a day or hour out of range");
        definitions.push_back(std::move(def));
    }
    std::map<int64_t, NodeElection> nodes;
    for (const auto& n : j.at("nodes"))
        nodes[hex_or_zero(n, "guid")] = {hex_or_zero(n, "election_definition"), n.at("minimum_citizens").get<int32_t>()};
    return ElectionRules(std::move(definitions), std::move(nodes), j.at("ranked_choice_vote_count_limit").get<int32_t>(),
                         std::move(settings));
}

const ElectionDefinition* ElectionRules::definition_of(int64_t node) const {
    const auto it = nodes_.find(node);
    if (it == nodes_.end() || !it->second.definition) return nullptr;
    const auto def = definitions_.find(it->second.definition);
    return def == definitions_.end() ? nullptr : &def->second;
}

int32_t ElectionRules::minimum_citizens(int64_t node) const {
    if (settings_.minimum_citizens) return *settings_.minimum_citizens;
    const auto it = nodes_.find(node);
    return it == nodes_.end() ? 0 : it->second.minimum_citizens;
}

FirstTimeWindows ElectionRules::first_time(const ElectionDefinition& def) const {
    return settings_.first_time_overrides ? *settings_.first_time_overrides : def.first_time;
}

FirstTimeWindows ElectionRules::windows_for(const ElectionDefinition& def, bool seat_empty) const {
    if (seat_empty && !settings_.first_time_overrides && settings_.empty_seat_windows) return *settings_.empty_seat_windows;
    return first_time(def);
}

std::vector<int64_t> ElectionRules::nodes() const {
    std::vector<int64_t> out;
    for (const auto& [node, election] : nodes_)
        if (election.definition) out.push_back(node);
    return out;
}

}  // namespace aoc::elections
