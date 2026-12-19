#include "world/boats/ship_combat_policy.h"

#include <algorithm>
#include <cmath>

namespace aoc::world::boats {

void ShipCombatState::stamp(Clock::time_point now, double lock_seconds) {
    if (!(lock_seconds > 0.0)) return;
    const auto duration = std::chrono::milliseconds(static_cast<int64_t>(std::llround(lock_seconds * 1000.0)));
    const auto until = now + duration;
    if (combat_until == Clock::time_point{} || until > combat_until) combat_until = until;
}

bool ShipCombatState::active(Clock::time_point now) const {
    return combat_until != Clock::time_point{} && now < combat_until;
}

uint32_t ShipCombatState::remaining_seconds(Clock::time_point now) const {
    if (!active(now)) return 0;
    const auto remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(combat_until - now).count();
    if (remaining_ms <= 0) return 0;
    return static_cast<uint32_t>((remaining_ms + 999) / 1000);
}

void ShipCombatState::clear() {
    combat_until = {};
    combat_sent = false;
}

const char* ship_action_name(ShipAction action) {
    switch (action) {
        case ShipAction::Dock: return "dock";
        case ShipAction::TurnIn: return "turn in";
        case ShipAction::RecoverPreview: return "recover";
        case ShipAction::RecoverPlace: return "recover";
        case ShipAction::ResetShips: return "reset ships";
        case ShipAction::RowboatDesummon: return "desummon";
    }
    return "recall";
}

namespace {

std::string combat_callout(ShipAction action, uint32_t remaining_s) {
    std::string base;
    switch (action) {
        case ShipAction::Dock: base = "Cannot dock while in combat"; break;
        case ShipAction::TurnIn: base = "Cannot turn in vessel while in combat"; break;
        case ShipAction::RecoverPreview:
        case ShipAction::RecoverPlace: base = "Cannot recover vessel while in combat"; break;
        case ShipAction::ResetShips: base = "Cannot reset ships while in combat"; break;
        case ShipAction::RowboatDesummon: base = "Cannot desummon vessel while in combat"; break;
    }
    if (remaining_s > 0) return base + " (" + std::to_string(remaining_s) + "s remaining).";
    return base + ".";
}

}  // namespace

ShipActionDecision evaluate_ship_action(const ShipActionContext& ctx) {
    if (ctx.ship_in_combat || ctx.player_in_combat || ctx.player_in_pvp_combat || ctx.gunner_in_combat) {
        std::string reason;
        const auto add = [&](const std::string& part) {
            if (!reason.empty()) reason += ", ";
            reason += part;
        };
        if (ctx.ship_in_combat) {
            add(ctx.ship_combat_remaining_s > 0
                    ? "ship in combat (" + std::to_string(ctx.ship_combat_remaining_s) + "s left)"
                    : "ship in combat");
        }
        if (ctx.player_in_pvp_combat) add("player in PvP combat");
        else if (ctx.player_in_combat) add("player in combat");
        if (ctx.gunner_in_combat) add("gunner in combat");
        return {false, combat_callout(ctx.action, ctx.ship_in_combat ? ctx.ship_combat_remaining_s : 0), reason};
    }

    if (ctx.action == ShipAction::RecoverPlace && ctx.max_recovery_range_cm > 0.0 && ctx.recovery_distance_cm &&
        *ctx.recovery_distance_cm > ctx.max_recovery_range_cm) {
        const auto dist_m = static_cast<int64_t>(std::llround(*ctx.recovery_distance_cm / 100.0));
        const auto max_m = static_cast<int64_t>(std::llround(ctx.max_recovery_range_cm / 100.0));
        return {false,
                "Target location is out of vessel recovery range.",
                "recovery placement " + std::to_string(dist_m) + "m exceeds limit " + std::to_string(max_m) + "m"};
    }

    return {true, {}, {}};
}

}  // namespace aoc::world::boats
