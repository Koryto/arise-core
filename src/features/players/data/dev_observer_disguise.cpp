#include "features/players/data/dev_observer_disguise.h"

#include <algorithm>
#include <cmath>

namespace aoc::players {

bool DevObserverDisguise::active(bool has_dev_privilege, bool dev_tag_active, bool enabled) {
    return enabled && has_dev_privilege && !dev_tag_active;
}

std::vector<aoc::world::AppearanceEntry> DevObserverDisguise::disguise_appearance(
    const std::vector<aoc::world::AppearanceEntry>& entries) {
    auto out = entries;
    for (auto& entry : out) entry.enchantment_level = 0;
    return out;
}

std::vector<aoc::world::HeldItemEntry> DevObserverDisguise::disguise_held_items(
    const std::vector<aoc::world::HeldItemEntry>& entries) {
    auto out = entries;
    for (auto& entry : out) entry.enchantment_level = 0;
    return out;
}

DevObserverDisguise::ObserverVitals DevObserverDisguise::disguise_vital(
    double real_current, double real_maximum, double common_maximum, bool keep_min_one_when_positive) {
    const int32_t floor_max = keep_min_one_when_positive ? 1 : 0;
    const double safe_real_max = std::isfinite(real_maximum) ? real_maximum : 0.0;
    const double safe_real_cur = std::isfinite(real_current) ? real_current : 0.0;
    const int32_t real_max_i = std::max<int32_t>(floor_max, static_cast<int32_t>(std::lround(safe_real_max)));
    int32_t observer_max = real_max_i;
    if (std::isfinite(common_maximum) && common_maximum > 0.0) {
        const int32_t common_max_i = std::max<int32_t>(floor_max, static_cast<int32_t>(std::lround(common_maximum)));
        observer_max = std::min<int32_t>(real_max_i, common_max_i);
    }
    if (safe_real_cur <= 0.0 || safe_real_max <= 0.0 || observer_max <= 0) {
        return {0, observer_max};
    }
    const double ratio = std::clamp(safe_real_cur / safe_real_max, 0.0, 1.0);
    const int32_t scaled = static_cast<int32_t>(std::lround(static_cast<double>(observer_max) * ratio));
    const int32_t floor_cur = keep_min_one_when_positive ? 1 : 0;
    return {std::clamp<int32_t>(scaled, floor_cur, observer_max), observer_max};
}

}  // namespace aoc::players
