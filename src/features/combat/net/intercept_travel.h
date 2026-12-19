#pragma once
// Intercept's native VelocityToLocation runs on the autonomous client. The
// server observes its current movement and keeps the montage tail behind
// that travel, instead of landing the ally shield at a fixed press offset.
#include "abilities/ability_catalog.h"
#include "abilities/timing_catalog.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace aoc::net {

struct InterceptTravelPlan {
    double starts_after = 0, resume_after = 0;
    double arrived_dist = 0, max_time = 0;
    float resume_montage = 0;
    std::string resume_section;
};

std::optional<InterceptTravelPlan> intercept_travel_plan(const abilities::AbilityDefinition* ability,
    const abilities::AbilityTiming& timing, double play_rate);

struct InterceptTravelObservation {
    uint64_t target = 0, generation = 0;
    bool caster_alive = true, target_alive = true;
    std::optional<double> distance_xy, capsule_radii;
};

struct InterceptTravelRelease {
    enum class Reason { Arrived, TimedOut, Cancelled } reason = Reason::Cancelled;
    uint64_t ability = 0, target = 0, generation = 0;
    int32_t instance = 0, animation = 0;
    float resume_montage = 0;
    std::string resume_section;
    // Add this to original tail deadlines, including negative shifts when
    // a nearby ally is reached before the authored loop's normal end.
    std::chrono::steady_clock::duration shift{};
};

class InterceptTravel {
public:
    using Clock = std::chrono::steady_clock;
    bool start(const std::string& owner, uint64_t ability, int32_t instance, int32_t animation,
        uint64_t target, uint64_t generation, const InterceptTravelPlan& plan, Clock::time_point began);
    std::optional<InterceptTravelRelease> update(const std::string& owner,
        const InterceptTravelObservation& observation, Clock::time_point now);
    bool holds(const std::string& owner, uint64_t ability, int32_t instance, float montage) const;
    bool active(const std::string& owner) const;
    void cancel(const std::string& owner, uint64_t ability = 0, int32_t instance = 0);

private:
    struct Entry {
        InterceptTravelRelease release;
        InterceptTravelPlan plan;
        Clock::time_point starts, deadline, original_resume;
    };
    std::map<std::string, Entry> entries_;
};

}  // namespace aoc::net
