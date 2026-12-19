// A connection's confirmed uses and projectile launches (ability_history.h).
#include "abilities/ability_history.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace aoc::abilities {

void AbilityHistory::confirm(uint64_t ability, Clock::time_point start, Clock::time_point free_at,
                             const AbilityTiming* timing, int animation, double rate, double resume, bool held) {
    last_ = current_ = ability;
    start_ = start;
    end_ = free_at;
    held_ = held;
    if (!timing) return;
    // The same wall clock impacts and expire_active_ability run on; a launch
    // is its fire notify's moment, before any projectile travel or collision.
    if (timing->ends_at_length(animation))
        end_ = start + std::chrono::milliseconds(static_cast<int>(std::lround(
            timing->at_wall(timing->length, rate, resume) * 1000.0)));
    const auto step = timing->for_step(animation);
    for (const auto& fire : step.fires) {
        const auto at = step.at_wall(fire.at, rate, resume);
        launches_.push_back({ability, start + std::chrono::milliseconds(
            static_cast<int>(std::lround(at * 1000.0)))});
    }
}

void AbilityHistory::advance(Clock::time_point now) {
    std::erase_if(launches_, [&](const Launch& launch) {
        if (launch.at > now) return false;
        if (!fired_ || launch.at > last_fire_) last_fire_ = launch.at;
        fired_ = true;
        return true;
    });
}

void AbilityHistory::end(uint64_t ability, Clock::time_point now) {
    advance(now);
    if (current_ == ability) current_ = 0;
    std::erase_if(launches_, [ability](const Launch& launch) { return launch.ability == ability; });
}

void AbilityHistory::cancel() {
    current_ = 0;
    launches_.clear();
}

void AbilityHistory::shift(uint64_t ability, Clock::duration by, Clock::time_point now) {
    if (ability && current_ == ability) {
        start_ += by;
        end_ = std::max(end_ + by, now);
    }
    for (auto& launch : launches_)
        if (launch.ability == ability && launch.at > now) launch.at = std::max(launch.at + by, now);
}

uint64_t AbilityHistory::using_ability(Clock::time_point now) const {
    return now >= start_ && (held_ || now < end_) ? current_ : 0;
}

double AbilityHistory::seconds_since_projectile_fire(Clock::time_point now) const {
    if (!fired_) return std::numeric_limits<double>::infinity();
    return std::chrono::duration<double>(now - last_fire_).count();
}

}  // namespace aoc::abilities
