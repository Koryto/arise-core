#include "features/combat/net/active_hit_windows.h"

#include <algorithm>

namespace aoc::net {

void ActiveHitWindows::start(const std::string& owner, uint64_t ability, int32_t instance, int32_t animation,
                             const std::vector<ActiveHitWindow>& windows, Clock::time_point began) {
    cancel(owner, ability);
    const auto after = [began](double seconds) {
        return began + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    };
    for (const auto& window : windows) {
        if (!(window.ends_after > window.starts_after)) continue;
        const ActiveHitSample sample{++next_token_, ability, instance, animation,
                                      window.key, window.targeting, window.montage, 0};
        entries_.push_back({owner, sample, began, after(window.starts_after), after(window.ends_after), {}});
    }
}

std::vector<ActiveHitSample> ActiveHitWindows::sample(const std::string& owner, Clock::time_point now) {
    std::erase_if(entries_, [&](const Entry& entry) { return entry.owner == owner && now >= entry.ends; });
    std::vector<ActiveHitSample> out;
    for (const auto& entry : entries_) {
        if (entry.owner != owner || now < entry.starts) continue;
        auto sample = entry.sample;
        sample.elapsed = std::chrono::duration<double>(now - entry.began).count();
        out.push_back(sample);
    }
    return out;
}

bool ActiveHitWindows::eligible(uint64_t token, uint64_t target, Clock::time_point now) const {
    if (!target) return false;
    const auto entry = std::find_if(entries_.begin(), entries_.end(),
        [&](const Entry& entry) { return entry.sample.token == token; });
    return entry != entries_.end() && now >= entry->starts && now < entry->ends
        && !entry->targets.contains(target);
}

bool ActiveHitWindows::claim(uint64_t token, uint64_t target, Clock::time_point now) {
    if (!eligible(token, target, now)) return false;
    const auto entry = std::find_if(entries_.begin(), entries_.end(),
        [&](const Entry& entry) { return entry.sample.token == token; });
    return entry->targets.insert(target).second;
}

void ActiveHitWindows::cancel(const std::string& owner, uint64_t ability, int32_t instance) {
    std::erase_if(entries_, [&](const Entry& entry) {
        return entry.owner == owner && (!ability || entry.sample.ability == ability)
            && (!instance || entry.sample.instance == instance);
    });
}

bool ActiveHitWindows::holds(const std::string& owner) const {
    return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& entry) { return entry.owner == owner; });
}

}  // namespace aoc::net
