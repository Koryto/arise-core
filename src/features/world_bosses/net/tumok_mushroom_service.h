#pragma once
// Server-authoritative runtime for Tumok the Wretched's TreePhase mushroom-eating mechanic
// (`CyclopsShaman_MushroomGrab`, 0x5429e62bac580000, AbilityName "Grab", docs/world-bosses.md).
//
// `ST_GiantCyclops` dropped `TreePhase/StompMushroom/GrabMushroomAbility` during StateTree export
// because it is reached by a transition from `MoveToMushroomTarget`. This service tracks mature
// mushrooms spawned by Tumok's planted Totem Tree (20.0 s matching `CyclopsShamanMushroom_Grow_Buff`),
// guides Tumok to the nearest living mature mushroom within 300 cm, announces `CyclopsShaman_MushroomGrab`
// (cast_end = 1.3245 s, anim_end = 2.6547 s), kills the mushroom with `StompedByCyclops = 1` at 0.6687 s
// (suppressing the player `DeathHeal` pool), and heals Tumok by 20% MaxHealth at 1.3317 s with
// `CyclopsShaman_MushroomGrabHeal_Hit` (0x5429e64341fb0835) VFX confirmation.
//
// Isolated behind `ITumokMushroomSink` so the full state machine runs deterministically in
// `test_tumok_mushroom_service` with zero `GameServer` link dependency.
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

namespace aoc::world_bosses {

/// Tumok's Blueprint class path (`CyclopsShaman_C`).
inline constexpr const char* kTumokClass =
    "/Game/DesignAssets/Population/NPC/Humanoid/GiantCyclops/CyclopsShaman.CyclopsShaman_C";

/// Tumok's Totem Tree mushroom add Blueprint class path (`CyclopsShaman_TotemTreeMushroom_C`).
inline constexpr const char* kTumokMushroomClass =
    "/Game/DesignAssets/Population/NPC/Monster/Plantoid/Mycellion/CyclopsShaman_TotemTreeMushroom.CyclopsShaman_TotemTreeMushroom_C";

/// Constructor-injected retail design parameters for Tumok's Mushroom Grab mechanic.
/// Defaults match `design/ability-gates.json` (`CyclopsShaman_MushroomGrab`) and
/// `design/effect-records.json` (`CyclopsShamanMushroom_Grow_Buff`, `CyclopsShaman_MushroomGrab_Hit`,
/// `CyclopsShaman_MushroomGrabHeal_Hit`, `CyclopsShaman_MushroomDeathCyclops_Heal`).
struct TumokMushroomConfig {
    uint64_t grab_ability_id = 0x5429e62bac580000ULL;     // CyclopsShaman_MushroomGrab ("Grab")
    std::string grab_ability_name = "CyclopsShaman_MushroomGrab";
    std::string grab_montage = "Montage_CyclopsShaman_MushroomGrab";
    uint64_t grab_stomp_hit_id = 0x5429e3d7d2eb0007ULL;   // CyclopsShaman_MushroomGrab_Hit
    uint64_t grab_heal_hit_id = 0x5429e64341fb0835ULL;    // CyclopsShaman_MushroomGrabHeal_Hit
    uint64_t grab_heal_mag_id = 0x5429e422fef90005ULL;    // CyclopsShaman_MushroomDeathCyclops_Heal
    uint64_t grow_buff_effect_id = 0x5429e3d79f9d0003ULL; // CyclopsShamanMushroom_Grow_Buff
    double maturity_s = 20.0;        // CyclopsShamanMushroom_Grow_Buff EffectDuration
    double arrival_cm = 300.0;       // MoveToMushroomTarget arrival threshold
    double cast_duration_s = 1.3245; // design/ability-gates.json cast_end
    double stomp_hit_s = 0.6687;     // Hit 0: kills mushroom with StompedByCyclops = 1
    double heal_hit_s = 1.3317;      // Hit 1: +20% MaxHealth heal + VFX confirmation
    double anim_end_s = 2.6547;      // design/ability-gates.json anim_end
    double heal_fraction = 0.20;     // 20% MaxHealth
};

/// Minimal world snapshot of an NPC actor read by `TumokMushroomService`.
struct TumokActorSpot {
    double x = 0.0, y = 0.0, z = 0.0;
    bool alive = false;
};

class ITumokMushroomSink {
public:
    virtual ~ITumokMushroomSink() = default;

    /// Current world coordinates and liveness of `actor` (`alive=false` if absent or dead).
    virtual TumokActorSpot actor_spot(uint64_t actor) const = 0;

    /// Stop any active movement walker on `boss_actor`.
    virtual void stop_boss_walk(uint64_t boss_actor) = 0;

    /// Guide `boss_actor` toward `mushroom_actor` at `(x, y, z)`, stopping within `arrival_cm`.
    virtual void move_boss_toward(uint64_t boss_actor, uint64_t mushroom_actor,
                                  double x, double y, double z, double arrival_cm) = 0;

    /// Turn `boss_actor` toward `(x, y)` before announcing the grab cast.
    virtual void face_point(uint64_t boss_actor, double x, double y,
                            std::chrono::steady_clock::time_point now) = 0;

    /// Announce `CyclopsShaman_MushroomGrab` cast bar and montage toward `mushroom_actor` at `(x, y, z)`.
    /// Returns true when at least one watching client received the announcement.
    virtual bool announce_grab(uint64_t boss_actor, uint64_t mushroom_actor,
                               double x, double y, double z, const TumokMushroomConfig& config) = 0;

    /// End the active `CyclopsShaman_MushroomGrab` cast on `boss_actor`.
    virtual void end_grab(uint64_t boss_actor, bool interrupted, const TumokMushroomConfig& config) = 0;

    /// Mark `mushroom_actor` with `StompedByCyclops = 1`, kill it, replicate its death, and suppress
    /// `CyclopsShamanMushroom_DeathHeal`. Returns true when the living mushroom was killed.
    virtual bool stomp_mushroom(uint64_t boss_actor, uint64_t mushroom_actor,
                                const TumokMushroomConfig& config) = 0;

    /// Heal `boss_actor` by `config.heal_fraction` of `max_health`, replicate NPC health, and emit
    /// `HitConfirmation` for `config.grab_heal_hit_id` so `NS_Cyclops_MushroomHeal_Cyclops` plays.
    virtual void heal_boss(uint64_t boss_actor, const TumokMushroomConfig& config) = 0;
};

class TumokMushroomService {
public:
    using Clock = std::chrono::steady_clock;

    explicit TumokMushroomService(ITumokMushroomSink& sink, TumokMushroomConfig config = {});

    /// Record a newly spawned Totem Tree mushroom belonging to `owner_actor` at `now`.
    void on_mushroom_spawned(uint64_t owner_actor, uint64_t mushroom_actor, Clock::time_point now);

    /// Remove a dead or despawned mushroom from tracking.
    void on_mushroom_gone(uint64_t mushroom_actor);

    /// Cancel any active grab when Tumok leaves `TreePhase` (`TreePickup` or planted tree death).
    void on_tree_phase_ended(uint64_t owner_actor);

    /// Clear active grab and all tracked mushrooms on Tumok death or leash reset.
    void on_owner_reset(uint64_t owner_actor);

    /// Advance an active `CyclopsShaman_MushroomGrab` cast (0.6687 s stomp, 1.3317 s heal, 2.6547 s end).
    /// Returns true while the grab owned this tick (so normal swing/chase logic yields).
    bool tick_active_grab(uint64_t owner_actor, Clock::time_point now);

    /// Evaluate mature mushroom priority during Tumok's `TreePhase` (below `EnragedRoar` / `TreePickup`,
    /// above normal melee/fixate): walks to the nearest living mature mushroom and casts `MushroomGrab`
    /// once within `arrival_cm`. Returns true when this service took Tumok's action for this tick.
    bool step_tree_phase(uint64_t owner_actor, Clock::time_point now, bool movement_locked);

    /// Whether `owner_actor` is currently mid-`CyclopsShaman_MushroomGrab`.
    bool has_active_grab(uint64_t owner_actor) const;
    /// Number of tracked mushrooms currently registered under `owner_actor`.
    size_t tracked_mushroom_count(uint64_t owner_actor) const;
    /// Number of tracked mushrooms under `owner_actor` that have reached maturity at `now`.
    size_t mature_mushroom_count(uint64_t owner_actor, Clock::time_point now) const;
    /// Whether `mushroom_actor` is currently tracked by this service.
    bool is_tracked_mushroom(uint64_t mushroom_actor) const;
    const TumokMushroomConfig& config() const noexcept { return config_; }

private:
    struct ActiveGrab {
        uint64_t mushroom_actor = 0;
        Clock::time_point started_at{};
        bool stomp_checked = false;
        bool stomped = false;
        bool heal_checked = false;
    };

    void untrack_mushroom(uint64_t mushroom_actor);

    ITumokMushroomSink& sink_;
    TumokMushroomConfig config_;
    std::map<uint64_t, std::map<uint64_t, Clock::time_point>> owner_mushrooms_;
    std::map<uint64_t, uint64_t> mushroom_owners_;
    std::map<uint64_t, ActiveGrab> active_grabs_;
};

}  // namespace aoc::world_bosses
