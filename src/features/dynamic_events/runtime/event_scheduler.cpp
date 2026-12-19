#include "features/dynamic_events/runtime/event_scheduler.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace aoc::dynamic_events {

using Json = nlohmann::json;

namespace {

// How far ahead a next fire is looked for: past two years a slot is taken to have none.
constexpr int64_t kHorizonS = 2LL * 366 * 86400;

}  // namespace

EventScheduler::EventScheduler(uint64_t seed, Offset realm_offset)
    : seed_(seed), realm_offset_(std::move(realm_offset)) {
    if (!realm_offset_) realm_offset_ = [](double wall) { return local_utc_offset_seconds(wall); };
}

bool EventScheduler::add(const WorldSlot& slot, std::string event, std::string* why) {
    if (slot.game_time) {
        if (why) *why = "its cron runs on game time, which is not built";
        return false;
    }
    try {
        Entry e{slot.key, std::move(event), CronSchedule::parse(slot.cron), slot.realm_time, slot.start_civil,
                slot.end_civil, std::nullopt, {}, false};
        entries_.push_back(std::move(e));
    } catch (const std::exception& error) {
        if (why) *why = error.what();
        return false;
    }
    return true;
}

EventScheduler::Entry* EventScheduler::entry(std::string_view slot) {
    for (auto& e : entries_)
        if (e.slot == slot) return &e;
    return nullptr;
}

const EventScheduler::Entry* EventScheduler::entry(std::string_view slot) const {
    for (const auto& e : entries_)
        if (e.slot == slot) return &e;
    return nullptr;
}

double EventScheduler::civil_seconds(const Entry& e, double wall) const {
    return e.realm ? wall + realm_offset_(wall) : wall;
}

double EventScheduler::wall_of(const Entry& e, int64_t civil) const {
    if (!e.realm) return static_cast<double>(civil);
    // The offset at the instant itself, found from a first guess (a daylight-saving edge moves it by an hour).
    const double guess = static_cast<double>(civil) - realm_offset_(static_cast<double>(civil));
    return static_cast<double>(civil) - realm_offset_(guess);
}

const std::vector<int>& EventScheduler::draw(Entry& e, int64_t period) {
    auto it = e.draws.find(period);
    if (it == e.draws.end()) {
        it = e.draws.emplace(period, draw_randoms(e.cron, seed_, e.slot, period)).first;
        changed_ = true;
    }
    return it->second;
}

void EventScheduler::find_next(Entry& e, double after_wall) {
    int64_t after = static_cast<int64_t>(std::floor(civil_seconds(e, after_wall)));
    if (e.start_civil && after < *e.start_civil - 1) after = *e.start_civil - 1;
    const int64_t horizon = after + kHorizonS;
    std::optional<int64_t> at;
    if (!e.cron.draw_period()) {
        at = e.cron.next(after, horizon);
    } else {
        for (int64_t p = e.cron.period_of(after + 1); !at && e.cron.period_start(p) < horizon; ++p) {
            const int64_t low = std::max(after, e.cron.period_start(p) - 1);
            at = e.cron.next(low, e.cron.period_start(p + 1), draw(e, p));
            if (at) {
                // The periods before the one that fires are done with.
                const auto first_kept = e.draws.lower_bound(p);
                if (first_kept != e.draws.begin()) {
                    e.draws.erase(e.draws.begin(), first_kept);
                    changed_ = true;
                }
            }
        }
    }
    const auto before = e.next_wall;
    if (!at || (e.end_civil && *at > *e.end_civil)) e.next_wall.reset();
    else e.next_wall = wall_of(e, *at);
    if (e.next_wall != before) changed_ = true;
    e.looked = true;
}

std::vector<EventScheduler::Fire> EventScheduler::due(double wall) {
    std::vector<Fire> out;
    for (auto& e : entries_) {
        if (!e.looked) {
            find_next(e, wall);
            continue;
        }
        if (!e.next_wall || *e.next_wall > wall) continue;
        out.push_back({e.slot, e.event, *e.next_wall});
        find_next(e, wall);
    }
    std::stable_sort(out.begin(), out.end(), [](const Fire& a, const Fire& b) { return a.wall < b.wall; });
    return out;
}

std::optional<double> EventScheduler::next_fire(std::string_view slot) const {
    const auto* e = entry(slot);
    return e ? e->next_wall : std::nullopt;
}

std::optional<std::vector<int>> EventScheduler::draw_of(std::string_view slot, int64_t period) const {
    const auto* e = entry(slot);
    if (!e) return std::nullopt;
    const auto it = e->draws.find(period);
    if (it == e->draws.end()) return std::nullopt;
    return it->second;
}

int64_t EventScheduler::civil_of(std::string_view slot, double wall) const {
    const auto* e = entry(slot);
    return static_cast<int64_t>(std::floor(e ? civil_seconds(*e, wall) : wall));
}

const CronSchedule* EventScheduler::cron_of(std::string_view slot) const {
    const auto* e = entry(slot);
    return e ? &e->cron : nullptr;
}

Json EventScheduler::save() const {
    Json slots = Json::object();
    for (const auto& e : entries_) {
        Json draws = Json::object();
        for (const auto& [period, values] : e.draws) draws[std::to_string(period)] = values;
        slots[e.slot] = {{"event", e.event},
                         {"next_wall", e.next_wall ? Json(*e.next_wall) : Json(nullptr)},
                         {"draws", draws}};
    }
    return {{"slots", slots}};
}

void EventScheduler::restore(const Json& saved, double wall) {
    const auto slots = saved.is_object() ? saved.value("slots", Json::object()) : Json::object();
    for (auto& e : entries_) {
        const auto it = slots.find(e.slot);
        if (it != slots.end() && it->is_object()) {
            const auto draws = it->value("draws", Json::object());
            for (const auto& [period, values] : draws.items())
                e.draws[std::stoll(period)] = values.get<std::vector<int>>();
            const auto next = it->find("next_wall");
            if (next != it->end() && next->is_number() && next->get<double>() > wall) {
                e.next_wall = next->get<double>();
                e.looked = true;
                continue;
            }
        }
        find_next(e, wall);
    }
    changed_ = true;
}

}  // namespace aoc::dynamic_events
