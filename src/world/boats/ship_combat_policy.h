#pragma once
// Ship combat state and recall/dock/recovery policy (ABaseNavalVehicle::bMayDockInCombat,
// CombatInfo::bInCombat, VehicleRecoveryRange).
//
// A naval vessel carries its own combat timer alongside its owner's player_in_combat /
// pvp_combat timers: taking hull damage or firing its potion launcher at players or enemy
// hulls stamps the ship in combat for `combat_lock_seconds` (config/boats.json, default
// 15 s -- longer than PotionLauncher_Explosive's 6 s cooldown + up to 5 s flight time so a
// ship cannot be docked or recovered between consecutive volleys).
//
// Lawless-zone Combatant status alone does NOT block docking; only active combat does.
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::world::boats {

/// Per-vessel combat lock state kept on ActiveBoat (persists across actor rebuilds/parking
/// while combat_sent resets whenever a fresh ship actor opens).
struct ShipCombatState {
    using Clock = std::chrono::steady_clock;

    Clock::time_point combat_until{};
    bool combat_sent = false;

    /// Extends the vessel's combat lock to at least `now + lock_seconds`.
    void stamp(Clock::time_point now, double lock_seconds);

    /// Whether the vessel is currently locked in combat at `now`.
    bool active(Clock::time_point now) const;

    /// Whole seconds remaining on the combat lock (rounded up), or 0 when inactive.
    uint32_t remaining_seconds(Clock::time_point now) const;

    /// Clears both the timer and the replicated flag.
    void clear();
};

enum class ShipAction : uint8_t {
    Dock,
    TurnIn,
    RecoverPreview,
    RecoverPlace,
    ResetShips,
    RowboatDesummon,
};

const char* ship_action_name(ShipAction action);

struct ShipActionContext {
    ShipAction action = ShipAction::Dock;
    bool ship_in_combat = false;
    uint32_t ship_combat_remaining_s = 0;
    bool player_in_combat = false;
    bool player_in_pvp_combat = false;
    bool gunner_in_combat = false;
    std::optional<double> recovery_distance_cm;
    double max_recovery_range_cm = 0.0;
};

struct ShipActionDecision {
    bool allowed = true;
    std::string callout;
    std::string reason;
};

/// Evaluates whether a player may dock, turn in, recover, reset, or desummon a vessel.
ShipActionDecision evaluate_ship_action(const ShipActionContext& ctx);

}  // namespace aoc::world::boats
