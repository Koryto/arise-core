#pragma once
// Server-authoritative runtime for Firebrand's retail Blueprint ability scripts (docs/world-bosses.md,
// ABLScript_ElderDragon_Fire_FlameBarrage, ABLScript_Elderdragon_Fire_FlamePillarSummon,
// ABLScript_ElderDragon_Fire_RainofFire, ElderDragon_Fire_RainofFire_FireBallDrop,
// ABLScript_Elderdragon_Fire_FlameAbsorption, and AirMobileStraightBreath flight).
//
// Isolated behind `IFirebrandSink` so every mechanic runs deterministically over a lightweight fake sink in
// `test_firebrand_encounter` with zero `GameServer` link dependency; `GameServer` relays through a thin sink.
#include "features/world_bosses/data/firebrand_kit.h"
#include "world/npc_aggro.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace aoc::world_bosses {

/// Constructor-injected retail CDO parameters for Firebrand's encounter scripts. Defaults match the shipped
/// client Pak CDOs (`ABLScript_ElderDragon_Fire_*`, `ElderDragon_Fire_RainofFire_FireBallDrop`,
/// `ElderDragon_Fire_FlameMinion`) and `design/{effect-records,lingering-zones,ability-gates}.json`.
struct FirebrandEncounterConfig {
    // Retail design record IDs:
    uint64_t flame_barrage_ability_id     = 0x5429e6339ff60082ULL;  // Elderdragon_Fire_FlameBarrage
    uint64_t rain_of_fire_ability_id      = 0x5429e659a6d50001ULL;  // Elderdragon_Fire_RainofFire
    uint64_t flame_absorption_ability_id  = 0x5429e63cd79e0001ULL;  // Elderdragon_Fire_FlameAbsorption
    uint64_t flame_barrage_display_hit_id = 0x5429e650cf40054aULL;  // ElderDragon_Fire_FlameBarrage_FXPDisplay_Hit
    uint64_t living_bomb_effect_id        = 0x5429e5c4e7fc0377ULL;  // ElderDragon_Fire_LivingBomb_Effect
    uint64_t flame_patch_zone_id          = 0x5429e5c4b5f90000ULL;  // ElderDragon_Fire_FlamePatch_LingeringEffect
    uint64_t fireball_drop_zone_id        = 0x5429e65866100001ULL;  // ElderDragon_Fire_RainofFire_FireBallDrop
    uint64_t absorption_mark_hit_id       = 0x5429e66b134a1460ULL;  // ElderDragon_Fire_FlameAbsorption_Hit
    uint64_t minion_absorbed_hit_id       = 0x5429e66b0059015fULL;  // ElderDragon_Fire_FlameMinion_Absorbed_Hit
    uint64_t absorption_buff_hit_id       = 0x5429e66b011b0160ULL;  // ElderDragon_Fire_FlameAbsorption_Buff_Hit (+1 Enrage_Buff)
    uint64_t kill_minion_hit_id           = 0x5429e8c83a1600ffULL;  // ElderDragon_Fire_KillMinion_Hit
    uint64_t under_absorption_effect_id   = 0x5429e66b10e51382ULL;  // ElderDragon_Fire_FlameMinion_UnderAbsorption (NS_FlameAbsorption_Beam)
    std::string flame_minion_class =
        "/Game/DesignAssets/Population/NPC/Beast/ElderDragon/ElderDragon_Flame/ElderDragon_Fire_FlameMinion.ElderDragon_Fire_FlameMinion_C";
    int32_t flame_minion_level      = 27;
    int32_t flame_minion_elite_rank = 2;   // ElderDragon_Fire_FlameMinion.json EliteLevelRanks: Rank 2

    // ABLScript_ElderDragon_Fire_FlameBarrage CDO:
    double barrage_notify_s  = 3.0333;
    double barrage_range_cm  = 5500.0;
    int barrage_min_targets  = 12;
    int barrage_max_targets  = 24;
    double barrage_portion   = 0.3;
    double barrage_stagger_s = 0.2;

    // ABLScript_Elderdragon_Fire_FlamePillarSummon CDO:
    double minion_summon_notify_s = 1.4178;
    double minion_summon_range_cm = 4500.0;

    // ABLScript_ElderDragon_Fire_RainofFire CDO + ElderDragon_Fire_RainofFire_FireBallDrop CDO:
    double rain_notify_s               = 1.9282;
    double rain_pillar_summon_notify_s = 13.7952;
    double rain_grid_gap_cm            = 225.0;
    double rain_min_range_cm           = 750.0;
    double rain_max_range_cm           = 4050.0;
    double rain_denial_radius_cm       = 950.0;
    int rain_max_meteors               = 24;
    int rain_wave_count                = 8;
    double rain_wave_interval_s        = 1.0;
    double fireball_drop_lifetime_s    = 2.5;

    // ABLScript_Elderdragon_Fire_FlameAbsorption CDO:
    double absorption_mark_notify_s = 1.25;
    double absorption_end_notify_s  = 15.625;
    double absorption_range_cm      = 5000.0;

    // Flight / Elderdragon_Fire_AirMobileStraightBreath montage notifies:
    // sweep runs 2.2333..4.0 s (clamped to Release start before 4.214 s AoCLockMovementRotation),
    // and Release lands at 5.6108 s inside the 8.0 s montage.
    double air_breath_travel_start_s    = 2.2333;
    double air_breath_travel_end_s      = 4.0;
    double air_breath_land_s            = 5.6108;
    double air_breath_speed_cm_s        = 1800.0;
    double air_breath_max_travel_cm     = 3960.0;
    double return_to_takeoff_arrival_cm = 50.0;
};

struct BossTransform {
    double x = 0.0, y = 0.0, z = 0.0;
    double yaw_deg = 0.0;
    bool valid = false;
};

struct HatedPlayer {
    std::string key;
    double x = 0.0, y = 0.0, z = 0.0;
    bool has_living_bomb = false;
};

struct OwnedFlamePatch {
    uint64_t zone_handle = 0;   // runtime lingering zone instance ID
    double x = 0.0, y = 0.0, z = 0.0;
};

class IFirebrandSink {
public:
    virtual ~IFirebrandSink() = default;

    /// Current world transform of `boss_actor` (`valid=false` if gone or dead).
    virtual BossTransform boss_transform(uint64_t boss_actor) const = 0;
    /// Living hated players of `boss_actor` with position and Living Bomb presence.
    virtual std::vector<HatedPlayer> hated_players(uint64_t boss_actor) const = 0;
    /// Currently active `ElderDragon_Fire_FlamePatch_LingeringEffect` zones owned by `boss_actor`.
    virtual std::vector<OwnedFlamePatch> owned_flame_patches(uint64_t boss_actor) const = 0;

    /// Land an ability hit record (`hit_id`, attributed to `ability_id`) from `boss_actor` onto player connection
    /// `player_key`.
    virtual void land_hit_on_player(uint64_t boss_actor, const std::string& player_key, uint64_t ability_id,
                                    uint64_t hit_id) = 0;
    /// Land an ability hit record (`hit_id`, attributed to `ability_id`) from `boss_actor` onto NPC `target_actor`
    /// (self or owned Flame Minion).
    virtual void land_hit_on_npc(uint64_t boss_actor, uint64_t target_actor, uint64_t ability_id,
                                 uint64_t hit_id) = 0;

    /// Spawn a lingering zone (`record_id`, attributed to `source_ability_id`) owned by `boss_actor` at `(x, y, z)`,
    /// optionally paused. Returns runtime zone handle (0 on failure).
    virtual uint64_t spawn_zone(uint64_t boss_actor, uint64_t source_ability_id, uint64_t record_id,
                                double x, double y, double z, bool paused) = 0;
    /// Pause or unpause a lingering zone's lifetime expiry.
    virtual void set_zone_paused(uint64_t zone_handle, bool paused) = 0;
    /// Immediately fade/expire a lingering zone.
    virtual void fade_zone(uint64_t zone_handle) = 0;

    /// Spawn a Flame Minion (`class_path`, `level`, `elite_rank`, inheriting `world_boss_tuned`) at `(x, y, z)`
    /// facing `yaw_deg`. Returns minted minion actor GUID (0 on failure).
    virtual uint64_t spawn_minion(uint64_t boss_actor, const std::string& class_path, int32_t level,
                                  int32_t elite_rank, double x, double y, double z, double yaw_deg) = 0;
    /// Whether `npc_actor` is alive on the combat board.
    virtual bool npc_alive(uint64_t npc_actor) const = 0;

    /// Update `boss_actor`'s `invulnerable` and `not_targetable` flags, broadcast `CombatInfoCodec::creature_targetability`,
    /// and toggle nameplate visibility (`CharacterInfoCodec::hide_nameplate_and_targeted`).
    virtual void set_boss_targetability(uint64_t boss_actor, bool invulnerable, bool not_targetable) = 0;
    /// Move `boss_actor` to `(x, y, z, yaw_deg)` with explicit velocity `(vx, vy, vz)` cm/s and broadcast its
    /// movement update (`airborne=true` emits `MOVE_Flying | 8` + `CurrentMovementInput = 0`; `airborne=false`
    /// restores `MOVE_NavWalking | 8`).
    virtual void move_boss(uint64_t boss_actor, double x, double y, double z, double yaw_deg,
                           double vx, double vy, double vz, bool moving, bool airborne = false) = 0;
    /// Start a normal ground walk for `boss_actor` back to `(x, y, z)` stopping within `arrival_cm`
    /// (`ST_ElderDragon_Fire #146 Move to Location`).
    virtual void walk_boss_to(uint64_t boss_actor, double x, double y, double z, double arrival_cm) = 0;
    /// Remove a standing effect (`effect_id`) applied by `boss_actor` from `target_actor` (e.g. clearing
    /// `ElderDragon_Fire_FlameMinion_UnderAbsorption` if Flame Absorption aborts while minions survive).
    virtual void clear_npc_effect(uint64_t boss_actor, uint64_t target_actor, uint64_t effect_id) = 0;
};

class FirebrandEncounterService {
public:
    using Clock = world::NpcFight::Clock;

    explicit FirebrandEncounterService(IFirebrandSink& sink, FirebrandEncounterConfig config = {}, uint32_t seed = 0);

    /// Retail Flame Barrage target count formula: `min(max(min_targets, trunc(n * portion)), n, max_targets)`.
    static int compute_barrage_target_count(int hated_in_range, int min_targets, int max_targets, double portion);

    /// Notify the encounter runtime that `boss_actor` began casting `role` at `now` (optionally aimed at `aim_key`).
    void on_ability_started(uint64_t boss_actor, FirebrandRole role, Clock::time_point now,
                            world::NpcDragonState& dragon, const std::string& aim_key = {});

    /// Notify the encounter runtime that `boss_actor`'s `role` swing finished or was interrupted: restores
    /// targetability, nameplate, and `MOVE_NavWalking` when `RainOfFire` or `AirBreath` ends (preserving saved
    /// takeoff coordinates for `#146`), and clears `UnderAbsorption` on surviving minions if `FlameAbsorption` aborts.
    void on_ability_ended(uint64_t boss_actor, FirebrandRole role, world::NpcDragonState& dragon);

    /// Advance all due script notifies, staggered barrage hits, Rain of Fire waves, FireBallDrop expiries,
    /// Flame Absorption marks/absorbs, flight sweeps, and return-to-takeoff landings for `boss_actor` at `now`.
    void tick(uint64_t boss_actor, Clock::time_point now, world::NpcDragonState& dragon);

    /// Return `boss_actor` to its saved takeoff coordinates, clear flight state, and restore targetability.
    void land_at_takeoff(uint64_t boss_actor, world::NpcDragonState& dragon);

    /// Notify that a Flame Minion died: fades its linked Flame Patch and cleans up tracking maps.
    void on_minion_died(uint64_t minion_actor);

    /// Boss death or leash reset: kills all living owned minions (`KillMinion_Hit`), fades all owned Flame Patches
    /// and active `FireBallDrop` zones, restores targetability, and clears encounter timers.
    void on_boss_reset(uint64_t boss_actor, world::NpcDragonState* dragon = nullptr);

    /// Inspection helpers for server queries and unit tests.
    bool is_owned_minion(uint64_t npc_actor) const;
    std::optional<uint64_t> owner_of_minion(uint64_t minion_actor) const;
    std::optional<uint64_t> patch_of_minion(uint64_t minion_actor) const;
    size_t live_minion_count(uint64_t boss_actor) const;
    bool has_encounter(uint64_t boss_actor) const;
    bool is_air_sweeping(uint64_t boss_actor) const;
    const FirebrandEncounterConfig& config() const noexcept { return config_; }

private:
    struct Point3 {
        double x = 0.0, y = 0.0, z = 0.0;
    };
    struct StaggeredBarrageHit {
        Clock::time_point due_at{};
        std::string player_key;
    };
    struct ScheduledRainWave {
        Clock::time_point due_at{};
        std::vector<Point3> points;
    };
    struct PendingFireballDrop {
        Clock::time_point expires_at{};
        uint64_t drop_zone_handle = 0;
        Point3 pos;
    };
    struct ActiveAirSweep {
        Clock::time_point start_at{};
        Clock::time_point end_at{};
        Clock::time_point last_tick{};
        Clock::time_point next_move_at{};
        double dir_x = 1.0, dir_y = 0.0;
        double yaw_deg = 0.0;
        double traveled_cm = 0.0;
    };
    struct EncounterState {
        std::vector<Clock::time_point> barrage_notifies;
        std::vector<StaggeredBarrageHit> barrage_staggers;
        std::vector<Clock::time_point> minion_summon_notifies;
        std::vector<Clock::time_point> rain_notifies;
        std::vector<ScheduledRainWave> rain_waves;
        std::vector<PendingFireballDrop> pending_drops;
        std::vector<Clock::time_point> absorption_mark_notifies;
        std::vector<Clock::time_point> absorption_end_notifies;
        std::vector<uint64_t> absorbing_minions;
        std::map<uint64_t, Point3> owned_minions;     // minion_actor -> spawn pos
        std::map<uint64_t, uint64_t> minion_to_patch; // minion_actor -> FlamePatch zone handle
        std::map<uint64_t, uint64_t> patch_to_minion; // FlamePatch zone handle -> minion_actor
        std::optional<ActiveAirSweep> air_sweep;
        std::optional<Clock::time_point> air_land_mode_at;
    };

    void ensure_airborne(uint64_t boss_actor, world::NpcDragonState& dragon);
    void run_flame_barrage_notify(uint64_t boss_actor, EncounterState& state, Clock::time_point notify_at);
    void run_minion_summon_notify(uint64_t boss_actor, EncounterState& state);
    void run_rain_of_fire_notify(uint64_t boss_actor, EncounterState& state, Clock::time_point notify_at);
    void run_absorption_mark_notify(uint64_t boss_actor, EncounterState& state);
    void run_absorption_end_notify(uint64_t boss_actor, EncounterState& state);
    void spawn_linked_minion_on_patch(uint64_t boss_actor, EncounterState& state, uint64_t patch_handle,
                                      double px, double py, double pz, double boss_x, double boss_y);
    void tick_air_sweep(uint64_t boss_actor, EncounterState& state, Clock::time_point now);

    IFirebrandSink& sink_;
    FirebrandEncounterConfig config_;
    std::mt19937 rng_;
    std::map<uint64_t, EncounterState> encounters_;
    std::map<uint64_t, uint64_t> minion_owners_;  // reverse map: minion_actor -> boss_actor
};

}  // namespace aoc::world_bosses
