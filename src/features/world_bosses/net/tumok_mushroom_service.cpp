#include "features/world_bosses/net/tumok_mushroom_service.h"

#include <spdlog/spdlog.h>

#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace aoc::world_bosses {

TumokMushroomService::TumokMushroomService(ITumokMushroomSink& sink, TumokMushroomConfig config)
    : sink_(sink), config_(std::move(config)) {}

void TumokMushroomService::on_mushroom_spawned(uint64_t owner_actor, uint64_t mushroom_actor, Clock::time_point now) {
    if (!owner_actor || !mushroom_actor) return;
    untrack_mushroom(mushroom_actor);
    owner_mushrooms_[owner_actor][mushroom_actor] = now;
    mushroom_owners_[mushroom_actor] = owner_actor;
}

void TumokMushroomService::on_mushroom_gone(uint64_t mushroom_actor) {
    untrack_mushroom(mushroom_actor);
}

void TumokMushroomService::on_tree_phase_ended(uint64_t owner_actor) {
    const auto it = active_grabs_.find(owner_actor);
    if (it == active_grabs_.end()) return;
    if (sink_.actor_spot(owner_actor).alive) {
        sink_.end_grab(owner_actor, /*interrupted=*/true, config_);
    }
    active_grabs_.erase(it);
}

void TumokMushroomService::on_owner_reset(uint64_t owner_actor) {
    on_tree_phase_ended(owner_actor);
    const auto it = owner_mushrooms_.find(owner_actor);
    if (it == owner_mushrooms_.end()) return;
    for (const auto& [mushroom, _] : it->second) {
        mushroom_owners_.erase(mushroom);
    }
    owner_mushrooms_.erase(it);
}

bool TumokMushroomService::tick_active_grab(uint64_t owner_actor, Clock::time_point now) {
    const auto it = active_grabs_.find(owner_actor);
    if (it == active_grabs_.end()) return false;
    if (!sink_.actor_spot(owner_actor).alive) {
        active_grabs_.erase(it);
        return false;
    }
    auto& grab = it->second;
    const double elapsed_s = std::chrono::duration<double>(now - grab.started_at).count();

    if (!grab.stomp_checked && elapsed_s >= config_.stomp_hit_s) {
        grab.stomp_checked = true;
        if (sink_.actor_spot(grab.mushroom_actor).alive) {
            grab.stomped = sink_.stomp_mushroom(owner_actor, grab.mushroom_actor, config_);
            untrack_mushroom(grab.mushroom_actor);
        }
    }

    if (!grab.heal_checked && elapsed_s >= config_.heal_hit_s) {
        grab.heal_checked = true;
        if (grab.stomped && sink_.actor_spot(owner_actor).alive) {
            sink_.heal_boss(owner_actor, config_);
        }
    }

    if (elapsed_s >= config_.anim_end_s) {
        sink_.end_grab(owner_actor, /*interrupted=*/false, config_);
        active_grabs_.erase(it);
    }
    return true;
}

bool TumokMushroomService::step_tree_phase(uint64_t owner_actor, Clock::time_point now, bool movement_locked) {
    if (active_grabs_.count(owner_actor) > 0) return true;
    const auto boss = sink_.actor_spot(owner_actor);
    if (!boss.alive) return false;
    const auto owned = owner_mushrooms_.find(owner_actor);
    if (owned == owner_mushrooms_.end() || owned->second.empty()) return false;

    uint64_t best_mushroom = 0;
    TumokActorSpot best_spot{};
    double best_dist = std::numeric_limits<double>::infinity();
    std::vector<uint64_t> stale;

    for (const auto& [mushroom, spawned_at] : owned->second) {
        const auto spot = sink_.actor_spot(mushroom);
        if (!spot.alive) {
            stale.push_back(mushroom);
            continue;
        }
        const double age_s = std::chrono::duration<double>(now - spawned_at).count();
        if (age_s < config_.maturity_s) continue;
        const double dist = std::hypot(spot.x - boss.x, spot.y - boss.y);
        if (dist < best_dist) {
            best_dist = dist;
            best_mushroom = mushroom;
            best_spot = spot;
        }
    }

    for (const auto dead_mushroom : stale) {
        untrack_mushroom(dead_mushroom);
    }
    if (!best_mushroom) return false;

    if (best_dist <= config_.arrival_cm) {
        sink_.stop_boss_walk(owner_actor);
        sink_.face_point(owner_actor, best_spot.x, best_spot.y, now);
        if (!sink_.announce_grab(owner_actor, best_mushroom, best_spot.x, best_spot.y, best_spot.z, config_)) {
            return false;
        }
        active_grabs_.emplace(owner_actor, ActiveGrab{best_mushroom, now, false, false, false});
        spdlog::info("[WorldBoss] Tumok {:#x} begins {} on mature mushroom {:#x} ({:.0f} cm away)",
                     owner_actor, config_.grab_ability_name, best_mushroom, best_dist);
        return true;
    }

    if (movement_locked) return false;
    sink_.move_boss_toward(owner_actor, best_mushroom, best_spot.x, best_spot.y, best_spot.z, config_.arrival_cm);
    return true;
}

bool TumokMushroomService::has_active_grab(uint64_t owner_actor) const {
    return active_grabs_.count(owner_actor) > 0;
}

size_t TumokMushroomService::tracked_mushroom_count(uint64_t owner_actor) const {
    const auto it = owner_mushrooms_.find(owner_actor);
    return it == owner_mushrooms_.end() ? 0 : it->second.size();
}

size_t TumokMushroomService::mature_mushroom_count(uint64_t owner_actor, Clock::time_point now) const {
    const auto it = owner_mushrooms_.find(owner_actor);
    if (it == owner_mushrooms_.end()) return 0;
    size_t count = 0;
    for (const auto& [mushroom, spawned_at] : it->second) {
        if (std::chrono::duration<double>(now - spawned_at).count() >= config_.maturity_s &&
            sink_.actor_spot(mushroom).alive) {
            ++count;
        }
    }
    return count;
}

bool TumokMushroomService::is_tracked_mushroom(uint64_t mushroom_actor) const {
    return mushroom_owners_.count(mushroom_actor) > 0;
}

void TumokMushroomService::untrack_mushroom(uint64_t mushroom_actor) {
    const auto it = mushroom_owners_.find(mushroom_actor);
    if (it == mushroom_owners_.end()) return;
    const uint64_t owner = it->second;
    mushroom_owners_.erase(it);
    if (const auto owned = owner_mushrooms_.find(owner); owned != owner_mushrooms_.end()) {
        owned->second.erase(mushroom_actor);
        if (owned->second.empty()) owner_mushrooms_.erase(owned);
    }
}

}  // namespace aoc::world_bosses
