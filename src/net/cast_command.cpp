#include "net/cast_command.h"

#include "net/world_view.h"
#include "stats/stat_sheet.h"

#include <algorithm>
#include <cctype>

namespace aoc::net {

namespace {

// "x3" or "X3": a count of 1..kMostTimes.
std::optional<int> count_word(const std::string& word) {
    if (word.size() < 2 || (word[0] != 'x' && word[0] != 'X')) return std::nullopt;
    if (word.size() > 4) return std::nullopt;
    int value = 0;
    for (size_t i = 1; i < word.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(word[i]))) return std::nullopt;
        value = value * 10 + (word[i] - '0');
    }
    return value;
}

}  // namespace

std::optional<CastRequest> read_cast(const std::vector<std::string>& all_words,
                                     const std::vector<std::string>& creatures, std::string& error) {
    CastRequest request;
    std::vector<std::string> words;
    for (const auto& word : all_words) {
        if (stats::ci_equals(word, "--prep") || stats::ci_equals(word, "--prep=wait")) request.prep = CastPrep::Wait;
        else if (stats::ci_equals(word, "--prep=reset")) request.prep = CastPrep::Reset;
        else if (stats::ci_equals(word, "--proc")) request.proc = true;
        else if (word.rfind("--", 0) == 0) {
            error = "Unknown option " + word + ": --prep, --prep=reset or --proc";
            return std::nullopt;
        } else words.push_back(word);
    }
    size_t end = words.size();
    if (end > 1)
        if (const auto times = count_word(words[end - 1])) {
            if (*times < 1 || *times > CastCommand::kMostTimes) {
                error = "Count must be x1 to x" + std::to_string(CastCommand::kMostTimes);
                return std::nullopt;
            }
            request.times = *times;
            --end;
        }
    if (end > 1) {
        // The expression system's own case-insensitive compare, not a copy.
        const auto& word = words[end - 1];
        if (stats::ci_equals(word, "self")) { request.aim = CastAim::Self; --end; }
        else if (stats::ci_equals(word, "selected")) { request.aim = CastAim::Selected; --end; }
        else if (stats::ci_equals(word, "nearest")) { request.aim = CastAim::Nearest; --end; }
        else if (std::find(creatures.begin(), creatures.end(), words[end - 1]) != creatures.end()) {
            request.aim = CastAim::Named;
            request.target = words[end - 1];
            --end;
        }
    }
    for (size_t i = 0; i < end; ++i) request.ability += (i ? " " : "") + words[i];
    if (request.ability.empty()) {
        error = "Which ability? e.g. !cast Bard_Dance_Maddening nearest x3";
        return std::nullopt;
    }
    return request;
}

void CastCommand::start(const std::string& client_key, const std::vector<std::string>& words) {
    std::vector<std::string> names;
    for (const auto& creature : sink_.creatures_near(client_key)) names.push_back(creature.name);
    std::string error;
    const auto request = read_cast(words, names, error);
    if (!request) return sink_.reply(client_key, error);
    const auto found = sink_.abilities_matching(request->ability);
    if (found.empty()) return sink_.reply(client_key, "No ability matches \"" + request->ability + "\"");
    // The first match: an exact name is the only one, and otherwise the
    // shortest name that contains the words, which is the plain ability
    // rather than one of its variants. Said, so the choice is not silent.
    const auto& [ability, name] = found.front();
    series_.push_back({client_key, ability, name, *request, 0, {}});
    sink_.reply(client_key, "Casting " + name + (found.size() > 1 ? " (first of " + std::to_string(found.size()) +
                                                                      " matches)" : std::string()) +
                                (request->times > 1 ? " x" + std::to_string(request->times) : std::string()));
}

CastCommand::Aim CastCommand::aim(const Series& series) {
    switch (series.request.aim) {
    case CastAim::Selected: return {Aim::Kind::Leave};
    case CastAim::Self: return {Aim::Kind::Clear};
    case CastAim::Nearest: {
        // The nearest in front of the caster first, as a player would pick
        // it: a forward hurt box or cone cannot reach one behind. The
        // nearest anywhere only when none is in front.
        std::optional<CastTarget> best;
        const auto better = [&](const CastTarget& creature) {
            if (!best) return true;
            const bool ahead = in_front(creature.bearing_deg), best_ahead = in_front(best->bearing_deg);
            if (ahead != best_ahead) return ahead;
            return creature.distance_cm < best->distance_cm;
        };
        for (const auto& creature : sink_.creatures_near(series.client_key))
            if (creature.harmable && better(creature)) best = creature;
        // No creature to aim at is not a cast on oneself: said and refused.
        if (!best) return {Aim::Kind::Missing};
        return {Aim::Kind::Select, best->actor};
    }
    case CastAim::Named:
        for (const auto& creature : sink_.creatures_near(series.client_key))
            if (creature.name == series.request.target) return {Aim::Kind::Select, creature.actor};
        return {Aim::Kind::Missing};
    }
    return {Aim::Kind::Leave};
}

void CastCommand::tick(Clock::time_point now) {
    for (auto& series : series_) {
        if (series.done >= series.request.times || now < series.next) continue;
        if (sink_.busy(series.client_key)) continue;
        if (series.request.prep != CastPrep::None) {
            const auto prepared = sink_.prepare(series.client_key, series.ability,
                                                series.request.prep == CastPrep::Reset);
            if (!prepared.ready) {
                // Waiting is not a press: the count is untouched.
                if (!series.said_waiting)
                    sink_.reply(series.client_key, series.name + ": waiting " +
                                                       std::to_string(static_cast<int>(prepared.wait_s + 0.5)) +
                                                       "s for a charge (--prep)");
                series.said_waiting = true;
                series.next = now + kSpacing;
                continue;
            }
            series.said_waiting = false;
        }
        const auto target = aim(series);
        const auto instance = next_instance_++;
        ++series.done;
        const int nth = series.chain.press(std::chrono::duration<double>(now.time_since_epoch()).count());
        series.next = now + kSpacing;
        if (target.kind == Aim::Kind::Missing) {
            const auto wanted = series.request.aim == CastAim::Named ? series.request.target
                                                                     : std::string("a creature it may attack");
            sink_.refuse(series.client_key, series.ability, instance, abilities::Refusal::NoTarget,
                         "no " + wanted + " in reach");
            sink_.reply(series.client_key, series.name + " " + std::to_string(series.done) + "/" +
                                               std::to_string(series.request.times) + ": no target (" + wanted +
                                               " not found)");
            continue;
        }
        if (target.kind == Aim::Kind::Select) sink_.select(series.client_key, target.actor);
        else if (target.kind == Aim::Kind::Clear) sink_.select(series.client_key, std::nullopt);
        const auto pressed = sink_.press(series.client_key, series.ability, instance, nth, series.request.proc);
        sink_.reply(series.client_key,
                    series.name + " " + std::to_string(series.done) + "/" + std::to_string(series.request.times) +
                        ": " +
                        (pressed.accepted ? std::string("used")
                         : pressed.traced ? "refused (see [Ability] use=" + std::to_string(instance) + ")"
                                          : std::string("refused (see the [Timing] lines)")));
    }
    std::erase_if(series_, [](const Series& series) { return series.done >= series.request.times; });
}

void CastCommand::forget(const std::string& client_key) {
    std::erase_if(series_, [&](const Series& series) { return series.client_key == client_key; });
}

}  // namespace aoc::net
