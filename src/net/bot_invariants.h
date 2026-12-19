#pragma once
// Rules that must hold for every character at every moment, checked while
// a test bot is logged in.
//
// A test round only finds what its checks ask about. These are the things
// nobody writes a check for because they should simply never happen: more
// health than the maximum, a pool below zero, an effect still standing
// after its time ran out, a use that never ends, a dead character with
// health. `check_state` reads them off the same `WorldState` `!state`
// writes (net/world_view.h) -- the stores the use path itself judges by --
// and `BotInvariants` turns that into `[Invariant]` log lines: one when a
// break starts, one when it clears, nothing in between.
//
// A break is only said once it is seen on two checks in a row (the bots'
// upkeep, every 200 ms): a state read between two halves of one change is
// not a bug.
#include "net/world_view.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace aoc::net {

struct InvariantBreak {
    std::string rule;     // stable key, with its subject: "effect_overdue:Burning"
    std::string detail;   // the numbers
};

struct InvariantLimits {
    double slack = 0.5;             // a pool may be this far past a bound (rounding)
    double effect_grace_s = 1.5;    // an effect may stand this long past its end (the expiry tick)
    double cast_stuck_s = 60.0;     // a use still playing after this is stuck
};

namespace invariant_detail {
inline std::string num(double value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", value);
    return buf;
}
inline void pool(std::vector<InvariantBreak>& out, const char* name, const WorldState::Pool& pool, const InvariantLimits& limits) {
    if (std::isnan(pool.current) || std::isnan(pool.maximum))
        return out.push_back({std::string(name) + "_nan", "not a number"});
    if (pool.current < -limits.slack) out.push_back({std::string(name) + "_negative", num(pool.current)});
    if (pool.maximum > 0 && pool.current > pool.maximum + limits.slack)
        out.push_back({std::string(name) + "_over_max", num(pool.current) + " of " + num(pool.maximum)});
}
}  // namespace invariant_detail

/// Every rule this state breaks; empty when it is sound.
inline std::vector<InvariantBreak> check_state(const WorldState& state, const InvariantLimits& limits = {}) {
    using invariant_detail::num;
    std::vector<InvariantBreak> out;
    invariant_detail::pool(out, "hp", state.hp, limits);
    invariant_detail::pool(out, "mana", state.mana, limits);
    invariant_detail::pool(out, "stamina", state.stamina, limits);
    if (state.dead && state.hp.current > limits.slack) out.push_back({"dead_with_health", num(state.hp.current)});
    if (!state.dead && !state.god && state.hp.maximum > 0 && state.hp.current <= 0)
        out.push_back({"alive_without_health", num(state.hp.current) + " of " + num(state.hp.maximum)});
    for (const auto& [name, value] : state.resources)
        if (std::isnan(value) || value < -limits.slack) out.push_back({"resource_negative:" + name, num(value)});
    for (const auto& cooldown : state.cooldowns) {
        if (cooldown.charges < 0 || (cooldown.max_charges > 0 && cooldown.charges > cooldown.max_charges))
            out.push_back({"charges_out_of_range:" + cooldown.ability,
                           std::to_string(cooldown.charges) + " of " + std::to_string(cooldown.max_charges)});
        if (std::isnan(cooldown.remaining_s) || cooldown.remaining_s < -limits.effect_grace_s)
            out.push_back({"cooldown_overdue:" + cooldown.ability, num(cooldown.remaining_s) + " s"});
    }
    for (const auto& effect : state.effects) {
        if (effect.stacks < 1) out.push_back({"effect_no_stacks:" + effect.name, std::to_string(effect.stacks)});
        if (effect.remaining_s && (std::isnan(*effect.remaining_s) || *effect.remaining_s < -limits.effect_grace_s))
            out.push_back({"effect_overdue:" + effect.name, num(*effect.remaining_s) + " s"});
    }
    if (state.casting && state.casting->elapsed_s > limits.cast_stuck_s)
        out.push_back({"use_never_ends:" + state.casting->ability,
                       "use " + std::to_string(state.casting->use) + " playing for " + num(state.casting->elapsed_s) + " s"});
    return out;
}

class BotInvariants {
public:
    /// One check of `who`. The `[Invariant]` lines to log now: a break seen
    /// for the second check running (`[Invariant] <who> <rule>: <detail>`),
    /// and one that was said and is gone (`[Invariant] <who> <rule> cleared`).
    std::vector<std::string> check(const std::string& who, const WorldState& state, const InvariantLimits& limits = {}) {
        ++checks_;
        std::vector<std::string> lines;
        auto& mine = seen_[who];
        std::set<std::string> now;
        for (const auto& found : check_state(state, limits)) {
            now.insert(found.rule);
            if (mine.said.count(found.rule)) continue;
            if (!mine.once.count(found.rule)) continue;   // first sighting: said if it is still there next check
            mine.said.insert(found.rule);
            ++breaks_;
            lines.push_back("[Invariant] " + who + " " + found.rule + ": " + found.detail);
        }
        for (auto it = mine.said.begin(); it != mine.said.end();) {
            if (now.count(*it)) { ++it; continue; }
            lines.push_back("[Invariant] " + who + " " + *it + " cleared");
            it = mine.said.erase(it);
        }
        mine.once = std::move(now);
        return lines;
    }

    /// A character gone: what was open on it is dropped unsaid.
    void forget(const std::string& who) { seen_.erase(who); }

    uint64_t checks() const { return checks_; }
    /// Breaks said since the server started.
    uint64_t breaks() const { return breaks_; }

    /// `[Invariants] checks=<n> breaks=<n> open=<n>[: <who> <rule>; ...]`
    std::string summary() const {
        std::string open;
        size_t count = 0;
        for (const auto& [who, mine] : seen_)
            for (const auto& rule : mine.said) {
                open += (count++ ? "; " : ": ") + who + " " + rule;
            }
        return "[Invariants] checks=" + std::to_string(checks_) + " breaks=" + std::to_string(breaks_) +
               " open=" + std::to_string(count) + open;
    }

private:
    struct Seen {
        std::set<std::string> once;   // broken at the last check
        std::set<std::string> said;   // logged, and still broken
    };
    std::map<std::string, Seen> seen_;
    uint64_t checks_ = 0, breaks_ = 0;
};

}  // namespace aoc::net