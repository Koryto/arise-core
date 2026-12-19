#include "features/combat/net/intercept_travel.h"

#include <algorithm>
#include <cmath>

namespace aoc::net {
namespace {
std::chrono::steady_clock::duration seconds(double value) {
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(value));
}
bool valid(const InterceptTravelPlan& plan) {
    return std::isfinite(plan.starts_after) && plan.starts_after >= 0
        && std::isfinite(plan.resume_after) && plan.resume_after > plan.starts_after
        && std::isfinite(plan.arrived_dist) && plan.arrived_dist >= 0
        && std::isfinite(plan.max_time) && plan.max_time > 0
        && std::isfinite(plan.resume_montage) && plan.resume_montage > 0
        && !plan.resume_section.empty();
}
}

std::optional<InterceptTravelPlan> intercept_travel_plan(const abilities::AbilityDefinition* ability,
    const abilities::AbilityTiming& timing, double play_rate) {
    if (!ability || ability->name != "Tank_Intercept" || ability->class_name != "Tank"
        || !std::isfinite(play_rate) || play_rate <= 0 || timing.lunges.size() != 1
        || timing.sections.size() != timing.section_names.size()) return std::nullopt;
    const auto& lunge = timing.lunges.front();
    if (!lunge.looping || lunge.location_type != 2 || lunge.affected != 0
        || !lunge.arrived_dist || !lunge.max_time || lunge.loop_complete_section.empty()) return std::nullopt;
    const auto section = std::find(timing.section_names.begin(), timing.section_names.end(),
        lunge.loop_complete_section);
    if (section == timing.section_names.end()) return std::nullopt;
    const float resume = timing.sections[static_cast<size_t>(section - timing.section_names.begin())];
    InterceptTravelPlan plan{timing.wall_from(0, lunge.at, play_rate), timing.wall_from(0, resume, play_rate),
        *lunge.arrived_dist, *lunge.max_time, resume, lunge.loop_complete_section};
    return valid(plan) ? std::optional(plan) : std::nullopt;
}

bool InterceptTravel::start(const std::string& owner, uint64_t ability, int32_t instance, int32_t animation,
    uint64_t target, uint64_t generation, const InterceptTravelPlan& plan, Clock::time_point began) {
    if (owner.empty() || !ability || !target || !valid(plan)) return false;
    Entry entry;
    entry.release.ability = ability;
    entry.release.instance = instance;
    entry.release.animation = animation;
    entry.release.target = target;
    entry.release.generation = generation;
    entry.release.resume_montage = plan.resume_montage;
    entry.release.resume_section = plan.resume_section;
    entry.plan = plan;
    entry.starts = began + seconds(plan.starts_after);
    // NotifyBegin passes MaxTime as wall seconds (1460DE234..1460DE263),
    // independent of the montage play rate.
    entry.deadline = entry.starts + seconds(plan.max_time);
    entry.original_resume = began + seconds(plan.resume_after);
    entries_.insert_or_assign(owner, std::move(entry));
    return true;
}

std::optional<InterceptTravelRelease> InterceptTravel::update(const std::string& owner,
    const InterceptTravelObservation& observation, Clock::time_point now) {
    const auto found = entries_.find(owner);
    if (found == entries_.end()) return std::nullopt;
    const auto& entry = found->second;
    auto release = entry.release;
    if (!observation.caster_alive || !observation.target_alive
        || observation.target != release.target || observation.generation != release.generation) {
        release.reason = InterceptTravelRelease::Reason::Cancelled;
    } else {
        if (now < entry.starts) return std::nullopt;
        // 145ECF350: bArrived reads XY root distance, both scaled capsule
        // radii and authored ArrivedDist. Native looping Tick1460DFBB7
        // jumps when arrived or when the movement override has expired.
        const bool arrived = observation.distance_xy && observation.capsule_radii
            && std::isfinite(*observation.distance_xy) && *observation.distance_xy >= 0
            && std::isfinite(*observation.capsule_radii) && *observation.capsule_radii >= 0
            && *observation.distance_xy <= *observation.capsule_radii + entry.plan.arrived_dist;
        if (!arrived && now < entry.deadline) return std::nullopt;
        release.reason = arrived ? InterceptTravelRelease::Reason::Arrived : InterceptTravelRelease::Reason::TimedOut;
        release.shift = now - entry.original_resume;
    }
    entries_.erase(found);
    return release;
}

bool InterceptTravel::holds(const std::string& owner, uint64_t ability, int32_t instance, float montage) const {
    const auto found = entries_.find(owner);
    return found != entries_.end() && found->second.release.ability == ability
        && found->second.release.instance == instance && montage >= found->second.plan.resume_montage;
}

bool InterceptTravel::active(const std::string& owner) const { return entries_.contains(owner); }

void InterceptTravel::cancel(const std::string& owner, uint64_t ability, int32_t instance) {
    const auto found = entries_.find(owner);
    if (found != entries_.end() && (!ability || found->second.release.ability == ability)
        && (!instance || found->second.release.instance == instance)) entries_.erase(found);
}

}  // namespace aoc::net
