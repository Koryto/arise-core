#pragma once
// Hot-path tick planner and lazy participant cache for `GameServer::tick_lingering_zones`
// (`TickPart::Abilities`, 62.5 Hz combat loop).
//
// Avoids unnecessary O(clients) WorldState locks and heap allocations when no standing
// zone needs PvP-force capture, owner following, expire_if evaluation, or crossing checks,
// and defers `zone_players()` / `zone_companions()` snapshots until a crossing watcher or
// a due/ending zone tick actually consumes them.

#include "world/lingering_zones.h"

#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::combat {

/// Summary of which optional per-tick passes actually have active work among the
/// currently standing lingering zones.
struct ZoneTickPlan {
    bool evaluate_expire_if = false;
    bool follow_owners = false;
    bool check_crossings = false;
};

/// Inspects `world::LingeringZones` to decide which 62.5 Hz passes must run.
class ZoneTickPlanner final {
public:
    /// Computes the active-pass plan for `zones` in a single linear pass over the
    /// small active-zone vector (typically 0-20 zones).
    static ZoneTickPlan plan(const world::LingeringZones& zones, world::ZoneClock::time_point now);

    /// Returns true only when `capture_pvp_force` must lock `WorldState` to read
    /// the connection's owner ID: either the connection has an uncaptured ready
    /// projectile in flight, or at least one visible standing player zone
    /// (owned by `owner_hint` when supplied) still lacks a captured PvP force flag.
    static bool needs_pvp_force_capture(bool has_uncaptured_projectile,
                                        const world::LingeringZones& zones,
                                        world::ZoneClock::time_point now,
                                        std::string_view owner_hint = {});
};

/// On-demand cache for `(players, pets)` snapshots inside `tick_lingering_zones`.
///
/// On the majority of 62.5 Hz ticks no zone watches crossings and `advance(now)`
/// returns zero due ticks; deferring both loaders eliminates thousands of
/// `WorldState::mutex_` locks and vector allocations per second.
template <class PlayerT, class PetT, class PlayersLoader, class PetsLoader>
class LazyZoneParticipants final {
public:
    LazyZoneParticipants(PlayersLoader players_loader, PetsLoader pets_loader)
        : players_loader_(std::move(players_loader)), pets_loader_(std::move(pets_loader)) {}

    const std::vector<PlayerT>& players() {
        if (!players_) players_ = players_loader_();
        return *players_;
    }

    const std::vector<PetT>& pets() {
        if (!pets_) pets_ = pets_loader_();
        return *pets_;
    }

    bool players_loaded() const { return players_.has_value(); }
    bool pets_loaded() const { return pets_.has_value(); }

private:
    PlayersLoader players_loader_;
    PetsLoader pets_loader_;
    std::optional<std::vector<PlayerT>> players_;
    std::optional<std::vector<PetT>> pets_;
};

}  // namespace aoc::combat
