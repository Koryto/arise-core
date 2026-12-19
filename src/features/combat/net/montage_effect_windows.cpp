#include "features/combat/net/montage_effect_windows.h"

#include <algorithm>

namespace aoc::net {

void MontageEffectWindows::start(const std::string& owner, uint64_t ability,
                                  const std::vector<MontageEffectWindow>& windows, Clock::time_point now) {
    consumed_branches_.erase({owner, ability});
    for (const auto& window : windows) {
        if (!window.effect || !(window.ends_after > window.starts_after)) continue;
        const auto after = [now](double seconds) {
            return now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
        };
        entries_.push_back({owner, ability, window.effect, after(window.starts_after), after(window.ends_after), false});
    }
}

void MontageEffectWindows::start_points(const std::string& owner, uint64_t ability,
    const std::vector<MontageEffectPoint>& points, Clock::time_point now) {
    for (const auto& point : points)
        if (point.effect)
            points_.push_back({owner, ability, point.effect,
                now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(point.starts_after))});
}

std::vector<MontageEffectChange> MontageEffectWindows::due(const std::string& owner, Clock::time_point now) {
    std::vector<MontageEffectChange> out;
    for (auto& entry : entries_) {
        if (entry.owner != owner) continue;
        if (now >= entry.ends) {
            if (entry.applied) out.push_back({entry.ability, entry.effect, false, 0});
        } else if (!entry.applied && now >= entry.starts) {
            entry.applied = true;
            out.push_back({entry.ability, entry.effect, true,
                           std::chrono::duration<double>(entry.ends - now).count()});
        }
    }
    std::erase_if(entries_, [&](const Entry& entry) { return entry.owner == owner && now >= entry.ends; });
    for (const auto& point : points_)
        if (point.owner == owner && now >= point.at)
            out.push_back({point.ability, point.effect, true, 0});
    std::erase_if(points_, [&](const Point& point) { return point.owner == owner && now >= point.at; });
    return out;
}

std::vector<MontageEffectChange> MontageEffectWindows::cancel(const std::string& owner, uint64_t ability) {
    std::vector<MontageEffectChange> out;
    const auto matches = [&](const Entry& entry) {
        return entry.owner == owner && (!ability || entry.ability == ability);
    };
    for (const auto& entry : entries_)
        if (matches(entry) && entry.applied) out.push_back({entry.ability, entry.effect, false, 0});
    std::erase_if(entries_, matches);
    std::erase_if(points_, [&](const Point& point) {
        return point.owner == owner && (!ability || point.ability == ability);
    });
    std::erase_if(consumed_branches_, [&](const auto& entry) {
        return entry.first == owner && (!ability || entry.second == ability);
    });
    return out;
}

bool MontageEffectWindows::holds(const std::string& owner, uint64_t ability) const {
    return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& entry) {
        return entry.owner == owner && (!ability || entry.ability == ability);
    }) || std::any_of(points_.begin(), points_.end(), [&](const Point& point) {
        return point.owner == owner && (!ability || point.ability == ability);
    });
}

bool MontageEffectWindows::consume_branch(const std::string& owner, uint64_t ability) {
    return holds(owner, ability) && consumed_branches_.emplace(owner, ability).second;
}

}  // namespace aoc::net
