#include "abilities/timing_log.h"

#include <cstdio>
#include <limits>

namespace aoc::abilities {

const char* reason_text(Refusal reason) {
    switch (reason) {
    case Refusal::Dead:         return "dead";
    case Refusal::NotInLoadout: return "not in loadout";
    case Refusal::Locked:       return "locked";
    case Refusal::Cooldown:     return "cooldown";
    case Refusal::Requirement:  return "requirement";
    case Refusal::Weapon:       return "wrong weapon";
    case Refusal::Queued:       return "queued";
    case Refusal::Cost:         return "cost";
    case Refusal::Unpriced:     return "unpriced";
    case Refusal::DiedPaying:   return "died paying";
    case Refusal::NoAnimation:  return "no animation";
    case Refusal::NoTarget:     return "no target";
    }
    return "refused";
}

std::string refused_text(const std::string& who, const std::optional<std::string>& ability, Refusal why) {
    return who + " refused " + (ability ? *ability : std::string("an ability")) + ": " + reason_text(why);
}

std::string cooldown_left_text(double left_s, int32_t charges, int32_t max) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1fs, %d of %d charges", left_s < 0.0 ? 0.0 : left_s, charges, max);
    return buf;
}

std::string cost_short_text(double needed, const std::string& stat, double have) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "cost %.0f %s, have %.0f", needed, stat.c_str(), have);
    return buf;
}

double charge_back_in(double refill_at, double due_at, double seconds, double now) {
    if (refill_at > 0.0) return refill_at - now;
    if (due_at > now) return (due_at - now) + seconds;
    return seconds;
}

std::string ready_text(double measured, int32_t spent, double seconds) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "ready after %.1fs measured (expected %.1fs)", measured, spent * seconds);
    return buf;
}

std::string tick_text(int i, int n, std::optional<double> since_previous, double expected) {
    char prefix[32];
    if (n > 0) std::snprintf(prefix, sizeof(prefix), "tick %d of %d", i + 1, n);
    else std::snprintf(prefix, sizeof(prefix), "tick %d", i + 1);
    char buf[160];
    if (!since_previous)
        std::snprintf(buf, sizeof(buf), "%s, first", prefix);
    else
        std::snprintf(buf, sizeof(buf), "%s, %.0f ms since previous (expected %.0f ms, %+.0f ms)", prefix,
                      *since_previous * 1000.0, expected * 1000.0, (*since_previous - expected) * 1000.0);
    return buf;
}

std::string charge_text(double ratio) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.0f%%", ratio * 100.0);
    return buf;
}

std::string gain_text(const std::string& who, double gained, double asked, const std::string& stat,
                      const std::string& from) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), " +%.0f ", gained);
    std::string out = who + buf + stat + " from " + from;
    if (asked - gained >= 0.5) {
        std::snprintf(buf, sizeof(buf), " (asked %.0f, the rest past the maximum)", asked);
        out += buf;
    }
    return out;
}

std::optional<double> SweepClock::tick(uint64_t ability_id, int hit_key, Clock::time_point now) {
    auto& last = last_[{ability_id, hit_key}];
    std::optional<double> since;
    if (last.time_since_epoch().count()) since = std::chrono::duration<double>(now - last).count();
    last = now;
    return since;
}

void SweepClock::restart(uint64_t ability_id) {
    last_.erase(last_.lower_bound({ability_id, std::numeric_limits<int>::min()}),
                last_.upper_bound({ability_id, std::numeric_limits<int>::max()}));
}

bool RefusalOnce::say(uint64_t ability_id, Refusal why) {
    if (reason && ability == ability_id && *reason == why) return false;
    ability = ability_id;
    reason = why;
    return true;
}

}  // namespace aoc::abilities
