#include "net/event_log.h"
#include "net/chat_commands.h"
#include "stats/stat_sheet.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace aoc::net {

namespace {

bool names(const ActorEvent& event, const std::string& who) {
    if (stats::ci_equals(event.actor, who)) return true;
    return std::any_of(event.aliases.begin(), event.aliases.end(),
                       [&](const std::string& alias) { return stats::ci_equals(alias, who); });
}

double tenths(double value) { return std::round(value * 10.0) / 10.0; }

std::string number(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%g", value);
    return buffer;
}

}  // namespace

std::string event_json(const ActorEvent& event) {
    using json = nlohmann::ordered_json;
    const auto text = [](const std::string& s) { return s.empty() ? json(nullptr) : json(s); };
    json out;
    out["t"] = std::round(event.t * 1000.0) / 1000.0;
    out["actor"] = event.actor;
    out["kind"] = event.kind;
    out["from"] = text(event.from);
    out["ability"] = text(event.ability);
    out["effect"] = text(event.effect);
    out["value"] = event.value ? json(tenths(*event.value)) : json(nullptr);
    out["stacks"] = event.stacks ? json(*event.stacks) : json(nullptr);
    out["seconds"] = event.seconds ? json(tenths(*event.seconds)) : json(nullptr);
    out["use"] = event.use ? json(*event.use) : json(nullptr);
    return out.dump();
}

double EventLog::unix_now() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void EventLog::record(ActorEvent event) {
    if (event.actor.empty() || event.kind.empty()) return;
    if (event.t == 0) event.t = unix_now();
    sink_.log("[Event] " + event_json(event));
    events_.push_back(std::move(event));
    while (events_.size() > kept_) events_.pop_front();
}

std::vector<ActorEvent> EventLog::recent(const std::string& actor, double seconds, double now, size_t most) const {
    std::vector<ActorEvent> out;
    for (auto it = events_.rbegin(); it != events_.rend() && out.size() < most; ++it) {
        if (it->t < now - seconds) break;
        if (names(*it, actor)) out.push_back(*it);
    }
    std::reverse(out.begin(), out.end());
    return out;
}

void EventLog::command(const std::string& client_key, const std::string& me, const std::vector<std::string>& words,
                       double now) {
    if (words.empty())
        return sink_.reply(client_key, "Whose events? e.g. !events me 30, !events gm-3, !events Buddy 120");
    const std::string who = stats::ci_equals(words[0], "me") ? me : words[0];
    double seconds = kDefaultSeconds;
    if (words.size() > 1) {
        const auto asked = parse_decimal(words[1]);
        if (!asked || *asked <= 0) {
            return sink_.reply(client_key, "'" + words[1] + "' is not a number of seconds");
        }
        seconds = *asked;
    }
    const auto found = recent(who, seconds, now);
    if (found.empty())
        return sink_.reply(client_key, "No events for " + who + " in the last " + number(seconds) + " s");
    sink_.reply(client_key, std::to_string(found.size()) + " event(s) for " + who + " in the last " + number(seconds)
                                + " s" + (found.size() == kMostReplied ? " (the newest only)" : ""));
    for (const auto& event : found) sink_.reply(client_key, event_json(event));
}

}  // namespace aoc::net
