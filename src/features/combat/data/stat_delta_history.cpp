#include "features/combat/data/stat_delta_history.h"

#include <cmath>

namespace aoc::world {

void StatDeltaHistory::record(float delta, Clock::time_point now) {
    while (!changes_.empty()
           && std::chrono::duration<double>(now - changes_.front().at).count() > kRetainedSeconds)
        changes_.pop_front();
    if (std::isfinite(delta) && delta != 0.0f) changes_.push_back({now, delta});
}

std::optional<float> StatDeltaHistory::delta_over(double seconds, Clock::time_point now) const {
    if (!std::isfinite(seconds) || seconds < 0.0 || seconds > kRetainedSeconds) return std::nullopt;
    // Native protocol-ref converts each float Value to double before adding.
    // Round only when returning through the expression context's float API.
    double total = 0.0;
    for (const auto& change : changes_) {
        const double age = std::chrono::duration<double>(now - change.at).count();
        if (age >= 0.0 && age <= seconds) total += change.delta;
    }
    return static_cast<float>(total);
}

}  // namespace aoc::world
