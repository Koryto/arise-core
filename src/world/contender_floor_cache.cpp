#include "world/contender_floor_cache.h"

namespace aoc::world {

ContenderFloorCache::ContenderFloorCache(double epsilon_cm) noexcept
    : epsilon_sq_(epsilon_cm > 0.0 ? epsilon_cm * epsilon_cm : 0.0) {}

bool ContenderFloorCache::find_cached(const std::string& key, double x, double y,
                                      std::optional<double>& out) noexcept {
    const auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    const double dx = x - it->second.x;
    const double dy = y - it->second.y;
    if (dx * dx + dy * dy <= epsilon_sq_) {
        ++hits_;
        out = it->second.z;
        return true;
    }
    return false;
}

void ContenderFloorCache::store(const std::string& key, double x, double y, std::optional<double> z) {
    ++misses_;
    entries_[key] = Entry{x, y, z};
}

void ContenderFloorCache::forget(const std::string& key) {
    entries_.erase(key);
}

void ContenderFloorCache::clear() noexcept {
    entries_.clear();
}

}  // namespace aoc::world
