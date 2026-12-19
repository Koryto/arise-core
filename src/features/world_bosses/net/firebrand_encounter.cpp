#include "features/world_bosses/net/firebrand_encounter.h"
#include "util/random_hex.h"
#include "world/npc_walk.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::world_bosses {
namespace {

using Clock = FirebrandEncounterService::Clock;

constexpr double kPi = 3.14159265358979323846;

Clock::duration to_duration(double seconds) {
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
}

double dist2d_sq(double x1, double y1, double x2, double y2) {
    const double dx = x1 - x2;
    const double dy = y1 - y2;
    return dx * dx + dy * dy;
}

double yaw_toward(double from_x, double from_y, double to_x, double to_y) {
    return std::atan2(to_y - from_y, to_x - from_x) * (180.0 / kPi);
}

}  // namespace

FirebrandEncounterService::FirebrandEncounterService(IFirebrandSink& sink, FirebrandEncounterConfig config,
                                                     uint32_t seed)
    : sink_(sink),
      config_(std::move(config)),
      rng_(seed ? seed : static_cast<uint32_t>(aoc::util::random_seed64())) {}

int FirebrandEncounterService::compute_barrage_target_count(int hated_in_range, int min_targets, int max_targets,
                                                            double portion) {
    if (hated_in_range <= 0 || max_targets <= 0) return 0;
    const int scaled = static_cast<int>(std::trunc(static_cast<double>(hated_in_range) * portion));
    const int desired = std::max(min_targets, scaled);
    return std::min({desired, hated_in_range, max_targets});
}

void FirebrandEncounterService::ensure_airborne(uint64_t boss_actor, world::NpcDragonState& dragon) {
    const auto transform = sink_.boss_transform(boss_actor);
    if (!transform.valid) return;
    if (!dragon.has_takeoff) {
        dragon.takeoff_x = transform.x;
        dragon.takeoff_y = transform.y;
        dragon.takeoff_z = transform.z;
        dragon.has_takeoff = true;
    }
    if (dragon.in_flight) return;
    dragon.in_flight = true;
    dragon.return_to_takeoff_owed = false;
    sink_.set_boss_targetability(boss_actor, /*invulnerable=*/true, /*not_targetable=*/true);
    sink_.move_boss(boss_actor, transform.x, transform.y, transform.z, transform.yaw_deg,
                    0.0, 0.0, 0.0, /*moving=*/false, /*airborne=*/true);
}

void FirebrandEncounterService::on_ability_ended(uint64_t boss_actor, FirebrandRole role,
                                                 world::NpcDragonState& dragon) {
    auto enc_it = encounters_.find(boss_actor);
    if (role == FirebrandRole::RainOfFire || role == FirebrandRole::AirBreath) {
        if (enc_it != encounters_.end()) {
            enc_it->second.air_sweep.reset();
            enc_it->second.air_land_mode_at.reset();
        }
        dragon.in_flight = false;
        sink_.set_boss_targetability(boss_actor, /*invulnerable=*/false, /*not_targetable=*/false);
        if (const auto transform = sink_.boss_transform(boss_actor); transform.valid) {
            sink_.move_boss(boss_actor, transform.x, transform.y, transform.z, transform.yaw_deg,
                            0.0, 0.0, 0.0, /*moving=*/false, /*airborne=*/false);
        }
        return;
    }
    if (role == FirebrandRole::FlameAbsorption && enc_it != encounters_.end()) {
        auto& state = enc_it->second;
        state.absorption_mark_notifies.clear();
        state.absorption_end_notifies.clear();
        const auto marked = std::exchange(state.absorbing_minions, {});
        for (const uint64_t minion : marked) {
            if (sink_.npc_alive(minion)) {
                sink_.clear_npc_effect(boss_actor, minion, config_.under_absorption_effect_id);
            }
        }
    }
}

void FirebrandEncounterService::land_at_takeoff(uint64_t boss_actor, world::NpcDragonState& dragon) {
    const auto transform = sink_.boss_transform(boss_actor);
    const bool was_in_flight = dragon.in_flight;
    dragon.in_flight = false;
    dragon.return_to_takeoff_owed = false;
    if (auto it = encounters_.find(boss_actor); it != encounters_.end()) {
        it->second.air_sweep.reset();
        it->second.air_land_mode_at.reset();
    }
    if (was_in_flight) {
        sink_.set_boss_targetability(boss_actor, /*invulnerable=*/false, /*not_targetable=*/false);
        if (transform.valid) {
            sink_.move_boss(boss_actor, transform.x, transform.y, transform.z, transform.yaw_deg,
                            0.0, 0.0, 0.0, /*moving=*/false, /*airborne=*/false);
        }
    }
    if (dragon.has_takeoff && transform.valid) {
        sink_.walk_boss_to(boss_actor, dragon.takeoff_x, dragon.takeoff_y, dragon.takeoff_z,
                           config_.return_to_takeoff_arrival_cm);
    }
    dragon.has_takeoff = false;
}

void FirebrandEncounterService::on_ability_started(uint64_t boss_actor, FirebrandRole role, Clock::time_point now,
                                                   world::NpcDragonState& dragon, const std::string& aim_key) {
    auto& state = encounters_[boss_actor];
    switch (role) {
    case FirebrandRole::FlameBarrage:
        state.barrage_notifies.push_back(now + to_duration(config_.barrage_notify_s));
        break;
    case FirebrandRole::MinionSummon:
        state.minion_summon_notifies.push_back(now + to_duration(config_.minion_summon_notify_s));
        break;
    case FirebrandRole::RainOfFire:
        ensure_airborne(boss_actor, dragon);
        state.rain_notifies.push_back(now + to_duration(config_.rain_notify_s));
        state.minion_summon_notifies.push_back(now + to_duration(config_.rain_pillar_summon_notify_s));
        break;
    case FirebrandRole::AirBreath: {
        ensure_airborne(boss_actor, dragon);
        const auto transform = sink_.boss_transform(boss_actor);
        if (!transform.valid) break;
        double dir_x = std::cos(transform.yaw_deg * (kPi / 180.0));
        double dir_y = std::sin(transform.yaw_deg * (kPi / 180.0));
        double yaw = transform.yaw_deg;
        if (!aim_key.empty()) {
            for (const auto& player : sink_.hated_players(boss_actor)) {
                if (player.key != aim_key) continue;
                const double dx = player.x - transform.x;
                const double dy = player.y - transform.y;
                const double len = std::hypot(dx, dy);
                if (len > 1.0) {
                    dir_x = dx / len;
                    dir_y = dy / len;
                    yaw = std::atan2(dy, dx) * (180.0 / kPi);
                }
                break;
            }
        }
        ActiveAirSweep sweep;
        sweep.start_at = now + to_duration(config_.air_breath_travel_start_s);
        sweep.end_at = now + to_duration(config_.air_breath_travel_end_s);
        sweep.last_tick = sweep.start_at;
        sweep.next_move_at = sweep.start_at;
        sweep.dir_x = dir_x;
        sweep.dir_y = dir_y;
        sweep.yaw_deg = yaw;
        sweep.traveled_cm = 0.0;
        state.air_sweep = sweep;
        state.air_land_mode_at = now + to_duration(config_.air_breath_land_s);
        break;
    }
    case FirebrandRole::FlameAbsorption:
        if (dragon.in_flight) on_ability_ended(boss_actor, FirebrandRole::AirBreath, dragon);
        state.absorption_mark_notifies.push_back(now + to_duration(config_.absorption_mark_notify_s));
        state.absorption_end_notifies.push_back(now + to_duration(config_.absorption_end_notify_s));
        break;
    default:
        break;
    }
}

void FirebrandEncounterService::run_flame_barrage_notify(uint64_t boss_actor, EncounterState& state,
                                                         Clock::time_point notify_at) {
    const auto transform = sink_.boss_transform(boss_actor);
    if (!transform.valid) return;
    const double max_sq = config_.barrage_range_cm * config_.barrage_range_cm;
    std::vector<std::string> without_bomb;
    std::vector<std::string> with_bomb;
    for (const auto& player : sink_.hated_players(boss_actor)) {
        if (dist2d_sq(player.x, player.y, transform.x, transform.y) > max_sq) continue;
        if (player.has_living_bomb) with_bomb.push_back(player.key);
        else without_bomb.push_back(player.key);
    }
    const int n = static_cast<int>(without_bomb.size() + with_bomb.size());
    const int count =
        compute_barrage_target_count(n, config_.barrage_min_targets, config_.barrage_max_targets, config_.barrage_portion);
    if (count <= 0) return;

    std::shuffle(without_bomb.begin(), without_bomb.end(), rng_);
    std::shuffle(with_bomb.begin(), with_bomb.end(), rng_);
    std::vector<std::string> picked;
    picked.reserve(static_cast<size_t>(count));
    for (const auto& key : without_bomb) {
        if (static_cast<int>(picked.size()) >= count) break;
        picked.push_back(key);
    }
    for (const auto& key : with_bomb) {
        if (static_cast<int>(picked.size()) >= count) break;
        picked.push_back(key);
    }
    for (size_t i = 0; i < picked.size(); ++i) {
        const auto due = notify_at + to_duration(static_cast<double>(i) * config_.barrage_stagger_s);
        state.barrage_staggers.push_back({due, std::move(picked[i])});
    }
}

void FirebrandEncounterService::spawn_linked_minion_on_patch(uint64_t boss_actor, EncounterState& state,
                                                             uint64_t patch_handle, double px, double py, double pz,
                                                             double boss_x, double boss_y) {
    const double yaw = yaw_toward(px, py, boss_x, boss_y);
    const uint64_t minion = sink_.spawn_minion(boss_actor, config_.flame_minion_class, config_.flame_minion_level,
                                               config_.flame_minion_elite_rank, px, py, pz, yaw);
    if (!minion) {
        if (patch_handle) sink_.set_zone_paused(patch_handle, false);
        return;
    }
    state.owned_minions[minion] = Point3{px, py, pz};
    minion_owners_[minion] = boss_actor;
    if (patch_handle) {
        state.minion_to_patch[minion] = patch_handle;
        state.patch_to_minion[patch_handle] = minion;
        sink_.set_zone_paused(patch_handle, true);
    }
}

void FirebrandEncounterService::run_minion_summon_notify(uint64_t boss_actor, EncounterState& state) {
    const auto transform = sink_.boss_transform(boss_actor);
    if (!transform.valid) return;
    const double max_sq = config_.minion_summon_range_cm * config_.minion_summon_range_cm;
    for (const auto& patch : sink_.owned_flame_patches(boss_actor)) {
        if (!patch.zone_handle) continue;
        if (dist2d_sq(patch.x, patch.y, transform.x, transform.y) > max_sq) continue;
        if (const auto linked = state.patch_to_minion.find(patch.zone_handle); linked != state.patch_to_minion.end()) {
            if (sink_.npc_alive(linked->second)) continue;
            // Stale dead minion reference: clean up before summoning a fresh one.
            state.minion_to_patch.erase(linked->second);
            state.owned_minions.erase(linked->second);
            minion_owners_.erase(linked->second);
            state.patch_to_minion.erase(linked);
        }
        spawn_linked_minion_on_patch(boss_actor, state, patch.zone_handle, patch.x, patch.y, patch.z, transform.x,
                                     transform.y);
    }
}

void FirebrandEncounterService::run_rain_of_fire_notify(uint64_t boss_actor, EncounterState& state,
                                                        Clock::time_point notify_at) {
    const auto transform = sink_.boss_transform(boss_actor);
    if (!transform.valid || !(config_.rain_grid_gap_cm > 0.0) || config_.rain_max_meteors <= 0 ||
        config_.rain_wave_count <= 0)
        return;

    const double min_sq = config_.rain_min_range_cm * config_.rain_min_range_cm;
    const double max_sq = config_.rain_max_range_cm * config_.rain_max_range_cm;
    const double denial_sq = config_.rain_denial_radius_cm * config_.rain_denial_radius_cm;
    const auto existing_patches = sink_.owned_flame_patches(boss_actor);

    const int half_steps = static_cast<int>(std::floor(config_.rain_max_range_cm / config_.rain_grid_gap_cm));
    std::vector<Point3> candidates;
    candidates.reserve(static_cast<size_t>((2 * half_steps + 1) * (2 * half_steps + 1)));
    for (int ix = -half_steps; ix <= half_steps; ++ix) {
        const double dx = static_cast<double>(ix) * config_.rain_grid_gap_cm;
        for (int iy = -half_steps; iy <= half_steps; ++iy) {
            const double dy = static_cast<double>(iy) * config_.rain_grid_gap_cm;
            const double d2 = dx * dx + dy * dy;
            if (d2 < min_sq || d2 > max_sq) continue;
            const double px = transform.x + dx;
            const double py = transform.y + dy;
            bool denied = false;
            for (const auto& patch : existing_patches) {
                if (dist2d_sq(px, py, patch.x, patch.y) < denial_sq) {
                    denied = true;
                    break;
                }
            }
            if (!denied) candidates.push_back(Point3{px, py, transform.z});
        }
    }

    // Retail ABLScript_ElderDragon_Fire_RainofFire::Pick Query Point: pick random valid grid points and invalidate
    // all remaining candidates within DenialRadius (950 cm) of each pick, up to MaxNumberofMeteor (24).
    std::vector<Point3> picked;
    picked.reserve(static_cast<size_t>(config_.rain_max_meteors));
    while (!candidates.empty() && static_cast<int>(picked.size()) < config_.rain_max_meteors) {
        std::uniform_int_distribution<size_t> pick_dist(0, candidates.size() - 1);
        const Point3 chosen = candidates[pick_dist(rng_)];
        picked.push_back(chosen);
        candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                        [&](const Point3& pt) {
                                            return dist2d_sq(pt.x, pt.y, chosen.x, chosen.y) < denial_sq;
                                        }),
                         candidates.end());
    }
    if (picked.empty()) return;

    const int waves = config_.rain_wave_count;
    const size_t total = picked.size();
    for (int w = 0; w < waves; ++w) {
        const size_t begin = (total * static_cast<size_t>(w)) / static_cast<size_t>(waves);
        const size_t end = (total * static_cast<size_t>(w + 1)) / static_cast<size_t>(waves);
        if (begin >= end) continue;
        ScheduledRainWave wave;
        wave.due_at = notify_at + to_duration(static_cast<double>(w) * config_.rain_wave_interval_s);
        wave.points.assign(picked.begin() + static_cast<std::ptrdiff_t>(begin),
                           picked.begin() + static_cast<std::ptrdiff_t>(end));
        state.rain_waves.push_back(std::move(wave));
    }
}

void FirebrandEncounterService::run_absorption_mark_notify(uint64_t boss_actor, EncounterState& state) {
    const auto transform = sink_.boss_transform(boss_actor);
    if (!transform.valid) return;
    const double max_sq = config_.absorption_range_cm * config_.absorption_range_cm;
    state.absorbing_minions.clear();
    for (auto it = state.owned_minions.begin(); it != state.owned_minions.end();) {
        const uint64_t minion = it->first;
        if (!sink_.npc_alive(minion)) {
            if (auto mp = state.minion_to_patch.find(minion); mp != state.minion_to_patch.end()) {
                state.patch_to_minion.erase(mp->second);
                state.minion_to_patch.erase(mp);
            }
            minion_owners_.erase(minion);
            it = state.owned_minions.erase(it);
            continue;
        }
        if (dist2d_sq(it->second.x, it->second.y, transform.x, transform.y) <= max_sq) {
            state.absorbing_minions.push_back(minion);
            sink_.land_hit_on_npc(boss_actor, minion, config_.flame_absorption_ability_id, config_.absorption_mark_hit_id);
        }
        ++it;
    }
}

void FirebrandEncounterService::run_absorption_end_notify(uint64_t boss_actor, EncounterState& state) {
    const auto marked = std::exchange(state.absorbing_minions, {});
    for (const uint64_t minion : marked) {
        if (!sink_.npc_alive(minion)) continue;
        if (const auto mp = state.minion_to_patch.find(minion); mp != state.minion_to_patch.end()) {
            const uint64_t patch = mp->second;
            state.patch_to_minion.erase(patch);
            state.minion_to_patch.erase(mp);
            sink_.fade_zone(patch);
        }
        state.owned_minions.erase(minion);
        minion_owners_.erase(minion);
        sink_.land_hit_on_npc(boss_actor, minion, config_.flame_absorption_ability_id, config_.minion_absorbed_hit_id);
        if (sink_.npc_alive(minion)) {
            sink_.clear_npc_effect(boss_actor, minion, config_.under_absorption_effect_id);
        }
        sink_.land_hit_on_npc(boss_actor, boss_actor, config_.flame_absorption_ability_id,
                              config_.absorption_buff_hit_id);
    }
}

void FirebrandEncounterService::tick_air_sweep(uint64_t boss_actor, EncounterState& state, Clock::time_point now) {
    if (!state.air_sweep) return;
    auto& sweep = *state.air_sweep;
    if (now < sweep.start_at) return;
    const auto transform = sink_.boss_transform(boss_actor);
    if (!transform.valid) {
        state.air_sweep.reset();
        return;
    }
    const auto clamped_now = std::min(now, sweep.end_at);
    const double dt = std::max(0.0, std::chrono::duration<double>(clamped_now - sweep.last_tick).count());
    const double remaining = std::max(0.0, config_.air_breath_max_travel_cm - sweep.traveled_cm);
    const double step = std::min(remaining, config_.air_breath_speed_cm_s * dt);
    const bool finished = now >= sweep.end_at || (sweep.traveled_cm + step) >= config_.air_breath_max_travel_cm;
    // Throttle moving updates to retail's 62.5 ms (16 Hz) movement cadence while sending the initial tick
    // (`next_move_at == start_at`) and final stop packet immediately without losing accumulated displacement.
    if (!finished && now < sweep.next_move_at) return;
    sweep.last_tick = clamped_now;
    sweep.traveled_cm += step;
    const double next_x = transform.x + sweep.dir_x * step;
    const double next_y = transform.y + sweep.dir_y * step;
    const double vx = finished ? 0.0 : sweep.dir_x * config_.air_breath_speed_cm_s;
    const double vy = finished ? 0.0 : sweep.dir_y * config_.air_breath_speed_cm_s;
    sink_.move_boss(boss_actor, next_x, next_y, transform.z, sweep.yaw_deg, vx, vy, 0.0,
                    /*moving=*/!finished, /*airborne=*/true);
    if (finished) {
        state.air_sweep.reset();
    } else {
        const auto period = to_duration(world::NpcWalk::kUpdatePeriod);
        sweep.next_move_at += period;
        if (sweep.next_move_at <= now) sweep.next_move_at = now + period;
    }
}

void FirebrandEncounterService::tick(uint64_t boss_actor, Clock::time_point now, world::NpcDragonState& dragon) {
    const auto it = encounters_.find(boss_actor);
    if (it == encounters_.end()) {
        if (dragon.return_to_takeoff_owed) land_at_takeoff(boss_actor, dragon);
        return;
    }
    auto& state = it->second;

    // 1. FlameBarrage notify -> enqueue staggered target hits.
    for (auto nit = state.barrage_notifies.begin(); nit != state.barrage_notifies.end();) {
        if (now < *nit) { ++nit; continue; }
        const auto due = *nit;
        nit = state.barrage_notifies.erase(nit);
        run_flame_barrage_notify(boss_actor, state, due);
    }

    // 2. Staggered FlameBarrage hits (0.2s apart) -> ElderDragon_Fire_FlameBarrage_FXPDisplay_Hit.
    if (!state.barrage_staggers.empty()) {
        std::set<std::string> live_hated;
        for (const auto& p : sink_.hated_players(boss_actor)) live_hated.insert(p.key);
        for (auto sit = state.barrage_staggers.begin(); sit != state.barrage_staggers.end();) {
            if (now < sit->due_at) { ++sit; continue; }
            const std::string key = std::move(sit->player_key);
            sit = state.barrage_staggers.erase(sit);
            if (live_hated.count(key))
                sink_.land_hit_on_player(boss_actor, key, config_.flame_barrage_ability_id,
                                         config_.flame_barrage_display_hit_id);
        }
    }

    // 3. RainofFire notify (1.9282s) -> generate 225 cm grid + schedule 8 waves.
    for (auto nit = state.rain_notifies.begin(); nit != state.rain_notifies.end();) {
        if (now < *nit) { ++nit; continue; }
        const auto due = *nit;
        nit = state.rain_notifies.erase(nit);
        run_rain_of_fire_notify(boss_actor, state, due);
    }

    // 4. RainofFire waves (1.0s apart) -> spawn FireBallDrop zones.
    for (auto wit = state.rain_waves.begin(); wit != state.rain_waves.end();) {
        if (now < wit->due_at) { ++wit; continue; }
        const auto due = wit->due_at;
        auto points = std::move(wit->points);
        wit = state.rain_waves.erase(wit);
        for (const auto& pt : points) {
            const uint64_t drop_handle =
                sink_.spawn_zone(boss_actor, config_.rain_of_fire_ability_id, config_.fireball_drop_zone_id,
                                 pt.x, pt.y, pt.z, /*paused=*/false);
            if (drop_handle) {
                state.pending_drops.push_back(
                    PendingFireballDrop{due + to_duration(config_.fireball_drop_lifetime_s), drop_handle, pt});
            }
        }
    }

    // 5. FireBallDrop 2.5s expiry -> spawn paused FlamePatch + linked FlameMinion.
    for (auto dit = state.pending_drops.begin(); dit != state.pending_drops.end();) {
        if (now < dit->expires_at) { ++dit; continue; }
        const auto pos = dit->pos;
        dit = state.pending_drops.erase(dit);
        const auto transform = sink_.boss_transform(boss_actor);
        if (!transform.valid) continue;
        const uint64_t patch_handle =
            sink_.spawn_zone(boss_actor, config_.rain_of_fire_ability_id, config_.flame_patch_zone_id,
                             pos.x, pos.y, pos.z, /*paused=*/true);
        if (patch_handle) {
            spawn_linked_minion_on_patch(boss_actor, state, patch_handle, pos.x, pos.y, pos.z, transform.x, transform.y);
        }
    }

    // 6. MinionSummon (1.4178s) and RainofFire tail FlamePillarSummon (13.7952s).
    for (auto nit = state.minion_summon_notifies.begin(); nit != state.minion_summon_notifies.end();) {
        if (now < *nit) { ++nit; continue; }
        nit = state.minion_summon_notifies.erase(nit);
        run_minion_summon_notify(boss_actor, state);
    }

    // 7. FlameAbsorption mark (1.25s) and absorb end (15.625s).
    for (auto nit = state.absorption_mark_notifies.begin(); nit != state.absorption_mark_notifies.end();) {
        if (now < *nit) { ++nit; continue; }
        nit = state.absorption_mark_notifies.erase(nit);
        run_absorption_mark_notify(boss_actor, state);
    }
    for (auto nit = state.absorption_end_notifies.begin(); nit != state.absorption_end_notifies.end();) {
        if (now < *nit) { ++nit; continue; }
        nit = state.absorption_end_notifies.erase(nit);
        run_absorption_end_notify(boss_actor, state);
    }

    // 8. Flight sweep, landing movement-mode restore (5.6108 s), and return-to-takeoff ground walk (#146).
    tick_air_sweep(boss_actor, state, now);
    if (state.air_land_mode_at && now >= *state.air_land_mode_at) {
        state.air_land_mode_at.reset();
        if (const auto transform = sink_.boss_transform(boss_actor); transform.valid) {
            sink_.move_boss(boss_actor, transform.x, transform.y, transform.z, transform.yaw_deg,
                            0.0, 0.0, 0.0, /*moving=*/false, /*airborne=*/false);
        }
    }
    if (!state.air_sweep && dragon.return_to_takeoff_owed) {
        land_at_takeoff(boss_actor, dragon);
    }
}

void FirebrandEncounterService::on_minion_died(uint64_t minion_actor) {
    const auto owner_it = minion_owners_.find(minion_actor);
    if (owner_it == minion_owners_.end()) return;
    const uint64_t boss_actor = owner_it->second;
    minion_owners_.erase(owner_it);
    const auto enc_it = encounters_.find(boss_actor);
    if (enc_it == encounters_.end()) return;
    auto& state = enc_it->second;
    state.owned_minions.erase(minion_actor);
    state.absorbing_minions.erase(
        std::remove(state.absorbing_minions.begin(), state.absorbing_minions.end(), minion_actor),
        state.absorbing_minions.end());
    if (const auto mp = state.minion_to_patch.find(minion_actor); mp != state.minion_to_patch.end()) {
        const uint64_t patch = mp->second;
        state.patch_to_minion.erase(patch);
        state.minion_to_patch.erase(mp);
        sink_.fade_zone(patch);
    }
}

void FirebrandEncounterService::on_boss_reset(uint64_t boss_actor, world::NpcDragonState* dragon) {
    std::set<uint64_t> patches_to_fade;
    for (const auto& patch : sink_.owned_flame_patches(boss_actor)) {
        if (patch.zone_handle) patches_to_fade.insert(patch.zone_handle);
    }
    if (const auto enc_it = encounters_.find(boss_actor); enc_it != encounters_.end()) {
        auto state = std::move(enc_it->second);
        encounters_.erase(enc_it);
        for (const uint64_t minion : state.absorbing_minions) {
            if (sink_.npc_alive(minion)) {
                sink_.clear_npc_effect(boss_actor, minion, config_.under_absorption_effect_id);
            }
        }
        for (const auto& [minion, _] : state.owned_minions) {
            minion_owners_.erase(minion);
            if (sink_.npc_alive(minion)) sink_.land_hit_on_npc(boss_actor, minion, 0, config_.kill_minion_hit_id);
        }
        for (const auto& [patch, _] : state.patch_to_minion) {
            if (patch) patches_to_fade.insert(patch);
        }
        for (const auto& drop : state.pending_drops) {
            if (drop.drop_zone_handle) sink_.fade_zone(drop.drop_zone_handle);
        }
    }
    for (const uint64_t patch : patches_to_fade) sink_.fade_zone(patch);
    if (dragon) {
        dragon->in_flight = false;
        dragon->has_takeoff = false;
        dragon->return_to_takeoff_owed = false;
    }
    sink_.set_boss_targetability(boss_actor, /*invulnerable=*/false, /*not_targetable=*/false);
    if (const auto transform = sink_.boss_transform(boss_actor); transform.valid) {
        sink_.move_boss(boss_actor, transform.x, transform.y, transform.z, transform.yaw_deg,
                        0.0, 0.0, 0.0, /*moving=*/false, /*airborne=*/false);
    }
}

bool FirebrandEncounterService::is_owned_minion(uint64_t npc_actor) const {
    return minion_owners_.count(npc_actor) > 0;
}

std::optional<uint64_t> FirebrandEncounterService::owner_of_minion(uint64_t minion_actor) const {
    const auto it = minion_owners_.find(minion_actor);
    if (it == minion_owners_.end()) return std::nullopt;
    return it->second;
}

std::optional<uint64_t> FirebrandEncounterService::patch_of_minion(uint64_t minion_actor) const {
    const auto owner_it = minion_owners_.find(minion_actor);
    if (owner_it == minion_owners_.end()) return std::nullopt;
    const auto enc_it = encounters_.find(owner_it->second);
    if (enc_it == encounters_.end()) return std::nullopt;
    const auto mp = enc_it->second.minion_to_patch.find(minion_actor);
    if (mp == enc_it->second.minion_to_patch.end()) return std::nullopt;
    return mp->second;
}

size_t FirebrandEncounterService::live_minion_count(uint64_t boss_actor) const {
    const auto enc_it = encounters_.find(boss_actor);
    if (enc_it == encounters_.end()) return 0;
    size_t count = 0;
    for (const auto& [minion, _] : enc_it->second.owned_minions)
        if (sink_.npc_alive(minion)) ++count;
    return count;
}

bool FirebrandEncounterService::has_encounter(uint64_t boss_actor) const {
    return encounters_.count(boss_actor) > 0;
}

bool FirebrandEncounterService::is_air_sweeping(uint64_t boss_actor) const {
    const auto it = encounters_.find(boss_actor);
    return it != encounters_.end() && it->second.air_sweep.has_value();
}

}  // namespace aoc::world_bosses
