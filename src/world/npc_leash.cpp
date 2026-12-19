#include "world/npc_leash.h"

#include "world/creature_ai_records.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {
namespace {
double distance_cm(double x1, double y1, double z1, double x2, double y2, double z2) {
    const double dx = x2 - x1, dy = y2 - y1, dz = z2 - z1;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
}  // namespace

NpcLeashRule leash_rule(double leash_distance_cm, const NpcPlanLeash* plan, bool tree_delay) {
    NpcLeashRule rule;
    rule.leash_distance_cm = leash_distance_cm;
    rule.delay_seconds = tree_delay && plan ? std::max(0.0, plan->delay_s) : kLegacyLeashDelaySeconds;
    return rule;
}

std::optional<double> resolve_spawn_leash_radius_cm(std::optional<double> override_cm,
                                                    bool spawn_override,
                                                    double min_spawn_override_cm) {
    if (!spawn_override || !override_cm || !std::isfinite(*override_cm)) return std::nullopt;
    if (min_spawn_override_cm > 0.0 && *override_cm < min_spawn_override_cm) return std::nullopt;
    return override_cm;
}

void NpcLeash::begin_fight(uint64_t actor, double x_cm, double y_cm, double z_cm) {
    entries_.try_emplace(actor, Entry{{x_cm, y_cm, z_cm}, false, false, Clock::time_point{}});
}

bool NpcLeash::tick(uint64_t actor, const NpcLeashRule& rule, double npc_x, double npc_y, double npc_z,
                    const NpcLeashPoint* target, Clock::time_point now, bool nav_abuse) {
    const auto it = entries_.find(actor);
    if (it == entries_.end()) return false;
    auto& entry = it->second;
    if (entry.leashing) return true;
    // Straight-line, not on the ground, the same reading `NpcAggro` gave a
    // leash before this file (its own file comment said why: a leash is how
    // far away something has got, ledges included).
    const bool past_point = rule.leash_distance_cm > 0 &&
        distance_cm(npc_x, npc_y, npc_z, entry.point.x_cm, entry.point.y_cm, entry.point.z_cm) >=
            rule.leash_distance_cm;
    const bool past_target = target != nullptr && rule.leash_distance_cm > 0 &&
        distance_cm(npc_x, npc_y, npc_z, target->x_cm, target->y_cm, target->z_cm) > rule.leash_distance_cm;
    const bool no_target = target == nullptr;
    if (!(past_point || past_target || no_target || nav_abuse)) {
        entry.triggered = false;
        return false;
    }
    if (!entry.triggered) {
        entry.triggered = true;
        entry.triggered_since = now;
    }
    const auto delay = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(rule.delay_seconds));
    if (now - entry.triggered_since < delay) return false;
    entry.leashing = true;
    entry.cause = past_point ? LeashCause::PastPoint
                : past_target ? LeashCause::PastTarget
                : no_target  ? LeashCause::NoTarget
                             : LeashCause::NavAbuse;
    return true;
}

LeashCause NpcLeash::cause(uint64_t actor) const {
    const auto it = entries_.find(actor);
    return it != entries_.end() && it->second.leashing ? it->second.cause : LeashCause::None;
}

bool NpcLeash::leashing(uint64_t actor) const {
    const auto it = entries_.find(actor);
    return it != entries_.end() && it->second.leashing;
}

const NpcLeashPoint* NpcLeash::point(uint64_t actor) const {
    const auto it = entries_.find(actor);
    return it == entries_.end() ? nullptr : &it->second.point;
}

void NpcLeash::forget(uint64_t actor) { entries_.erase(actor); }

}  // namespace aoc::world
