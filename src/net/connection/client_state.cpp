// The bodies of ClientState's members that are longer than a line or two
// (docs/code-conventions.md, "Shape of the code"). The rest of the struct
// is still in client_state.h, and each member's comment there explains it.
#include "net/connection/client_state.h"

#include <cstdint>
#include <map>

void ClientState::PendingHit::inherit_hit_launch(const PendingHit& parent, bool force_at_launch) {
    projectile_flight_seconds = planned;
    planned += parent.planned;
    montage = parent.montage;
    charge = parent.charge;
    animation = parent.animation;
    instance = parent.instance;
    pvp_force = force_at_launch;
    pvp_attack_intent = parent.pvp_attack_intent;
}

bool ClientState::seed_leveling_baseline(uint32_t level, const std::map<uint64_t, int64_t>& experience) {
    if (leveling_baseline_set) return false;
    leveling_baseline_set = true;
    skills_granted_at_level = level;
    leveling_seen = experience;
    return true;
}

bool ClientState::node_layout_unacknowledged() const {
    for (const auto& entry : node_layout_views) {
        const auto channel = population_channels.channel_of(static_cast<uint64_t>(entry.first));
        if (channel && reliable_resend.pending_on(channel) != 0) return true;
    }
    return false;
}

const aoc::protocol::emit::FIntrepidNetworkGUID& ClientState::help_target() const {
    if (trigger_target_override && trigger_target_override->is_valid())
        return *trigger_target_override;
    // The client's own Defensive call decides, not the saved setting: a client whose
    // Targeting.bEnableDefensiveTarget reads off still moves a friend into the Defensive slot (#959).
    // Switching Dual Mode off empties the slot (handle_account_combat_settings).
    return defensive_target.is_valid() ? defensive_target : active_target;
}

const aoc::protocol::emit::FIntrepidNetworkGUID& ClientState::harm_target() const {
    if (trigger_target_override && trigger_target_override->is_valid())
        return *trigger_target_override;
    return active_target.is_valid() ? active_target : defensive_target;
}
