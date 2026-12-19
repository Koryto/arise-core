#pragma once
// Effect state notifies own their effects for a bounded part of a montage.
// Closing or branching out of that window removes the effect even when its
// design record is infinite (Reflect's one-second reflect, three-second block).
#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

struct MontageEffectWindow {
    uint64_t effect = 0;
    double starts_after = 0;
    double ends_after = 0;
};

struct MontageEffectChange {
    uint64_t ability = 0;
    uint64_t effect = 0;
    bool apply = false;
    double seconds_left = 0;
};

struct MontageEffectPoint {
    uint64_t effect = 0;
    double starts_after = 0;
};

// Server thread only; no persistence. A replacement use or disconnect cancels
// pending windows and releases any effects already applied for that owner.
class MontageEffectWindows {
public:
    using Clock = std::chrono::steady_clock;
    void start(const std::string& owner, uint64_t ability, const std::vector<MontageEffectWindow>& windows,
               Clock::time_point now);
    // A point notify applies once; the effect's record owns its duration.
    void start_points(const std::string& owner, uint64_t ability,
                      const std::vector<MontageEffectPoint>& points, Clock::time_point now);
    std::vector<MontageEffectChange> due(const std::string& owner, Clock::time_point now);
    std::vector<MontageEffectChange> cancel(const std::string& owner, uint64_t ability = 0);
    bool holds(const std::string& owner, uint64_t ability) const;
    // Native conditional notify dispatch removes its registration before
    // executing the branch, including while incoming-hit reactions recurse.
    bool consume_branch(const std::string& owner, uint64_t ability);

private:
    struct Entry {
        std::string owner;
        uint64_t ability = 0;
        uint64_t effect = 0;
        Clock::time_point starts{}, ends{};
        bool applied = false;
    };
    std::vector<Entry> entries_;
    struct Point {
        std::string owner;
        uint64_t ability = 0, effect = 0;
        Clock::time_point at;
    };
    std::vector<Point> points_;
    std::set<std::pair<std::string, uint64_t>> consumed_branches_;
};

}  // namespace aoc::net
