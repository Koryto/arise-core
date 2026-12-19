#pragma once
// A nonrepeating AbilityHit state keeps accepting new contacts until its
// NotifyEnd. Charge's key 1 and key 3 each stay open for about 1.73 seconds;
// sampling the opening alone misses targets reached later in the charge.
#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace aoc::net {

struct ActiveHitWindow {
    int key = 0, targeting = 0;
    float montage = 0;
    double starts_after = 0, ends_after = 0;
};

struct ActiveHitSample {
    uint64_t token = 0, ability = 0;
    int32_t instance = 0, animation = 0;
    int key = 0, targeting = 0;
    float montage = 0;
    double elapsed = 0;
};

// Server thread only. The existing authoritative updates supply samples;
// this component adds no interval or second geometry implementation. The
// caller checks current position, permission, requirements and native caps
// before claiming a target that this notify has actually reached.
class ActiveHitWindows {
public:
    using Clock = std::chrono::steady_clock;
    void start(const std::string& owner, uint64_t ability, int32_t instance, int32_t animation,
               const std::vector<ActiveHitWindow>& windows, Clock::time_point began);
    std::vector<ActiveHitSample> sample(const std::string& owner, Clock::time_point now);
    bool eligible(uint64_t token, uint64_t target, Clock::time_point now) const;
    bool claim(uint64_t token, uint64_t target, Clock::time_point now);
    void cancel(const std::string& owner, uint64_t ability = 0, int32_t instance = 0);
    bool holds(const std::string& owner) const;

private:
    struct Entry {
        std::string owner;
        ActiveHitSample sample;
        Clock::time_point began, starts, ends;
        std::unordered_set<uint64_t> targets;
    };
    std::vector<Entry> entries_;
    uint64_t next_token_ = 0;
};

}  // namespace aoc::net
