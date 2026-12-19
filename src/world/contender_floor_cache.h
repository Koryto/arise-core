#pragma once
// Per-character landscape height cache for `GameServer::contender_floor`.
//
// `tick_npc_attacks` queries `visible_landscape(x, y)` for every online contender at 62.5 Hz
// (~8,000+ landscape + node-platform lookups/s at 129 players), even while players stand still
// fighting or casting. `ContenderFloorCache` caches the last `{x, y, landscape_z}` per key
// and reuses `landscape_z` while horizontal movement stays within `kDefaultEpsilonCm` (1 cm).

#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>

namespace aoc::world {

/// Per-key horizontal-position cache for `visible_landscape(x, y)` lookups.
class ContenderFloorCache final {
public:
    /// Horizontal movement below 1 cm reuses the cached landscape height.
    static constexpr double kDefaultEpsilonCm = 1.0;

    explicit ContenderFloorCache(double epsilon_cm = kDefaultEpsilonCm) noexcept;

    /// Returns cached `visible_landscape(x, y)` for `key` if `(x, y)` is within `epsilon_cm`
    /// of the last lookup; otherwise evaluates `resolver(x, y)` and caches the result.
    template <typename Resolver>
    std::optional<double> lookup(const std::string& key, double x, double y, Resolver&& resolver) {
        if (!std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
        std::optional<double> cached;
        if (find_cached(key, x, y, cached)) return cached;
        const auto resolved = resolver(x, y);
        store(key, x, y, resolved);
        return resolved;
    }

    bool find_cached(const std::string& key, double x, double y, std::optional<double>& out) noexcept;
    void store(const std::string& key, double x, double y, std::optional<double> z);
    void forget(const std::string& key);
    void clear() noexcept;

    size_t size() const noexcept { return entries_.size(); }
    size_t hits() const noexcept { return hits_; }
    size_t misses() const noexcept { return misses_; }

private:
    struct Entry {
        double x = 0.0;
        double y = 0.0;
        std::optional<double> z;
    };

    double epsilon_sq_ = kDefaultEpsilonCm * kDefaultEpsilonCm;
    std::unordered_map<std::string, Entry> entries_;
    size_t hits_ = 0;
    size_t misses_ = 0;
};

}  // namespace aoc::world
