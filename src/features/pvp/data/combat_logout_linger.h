#pragma once
// Combat-logout linger (#1907): keeps a disconnecting character standing in the
// world when they close their client or drop their connection while Corrupted
// (Red PK), Combatant-flagged, or actively in PvP combat, so they cannot dodge
// death and loot loss by logging out mid-fight (docs/pvp-corruption.md).
//
// Pure clock/policy logic with no server or socket dependencies so it is unit
// testable alongside `connection_teardown.h`.
#include <algorithm>
#include <chrono>
#include <optional>
#include <string_view>

namespace aoc::pvp {

/// Server-side linger durations (configured via dev-settings:
/// `AOC_COMBAT_LOGOUT_LINGER_OFF`, `AOC_PVP_LOGOUT_LINGER_SECONDS`,
/// `AOC_CORRUPTED_LOGOUT_LINGER_SECONDS`).
struct CombatLogoutLingerPolicy {
    bool enabled = true;
    /// How long a player in active PvP combat or Combatant-flagged lingers after disconnecting.
    std::chrono::seconds pvp_linger{30};
    /// How long a Corrupted (Red PK) player lingers after disconnecting (retail wiki: 60 s).
    std::chrono::seconds corrupted_linger{60};
    /// Hard upper bound from the initial disconnect so repeated pokes can never leak a ghost session forever.
    std::chrono::seconds max_linger{120};
    /// Brief grace after a lingering player dies and death settlement finishes, so nearby attackers see the
    /// fall-over animation (`RemotePlayers::dead_changed`) before the ghost connection is reaped.
    std::chrono::seconds dead_grace{2};
};

/// Facts about a departing character at the moment they disconnect.
struct CombatLogoutTrigger {
    bool in_pvp_combat = false;
    bool combatant = false;
    bool corrupted = false;
    bool dead = false;
};

/// Per-connection linger state held on `ClientState`.
class CombatLogoutLinger {
public:
    using Clock = std::chrono::steady_clock;

    /// Arms or raises the linger deadline for a departing character. Returns the armed duration
    /// (`0s` when the policy is disabled, the character is already dead, or none of the combat/PvP/corrupted
    /// triggers apply). Never shortens an already active linger window.
    std::chrono::seconds begin(Clock::time_point now, const CombatLogoutTrigger& trigger,
                               const CombatLogoutLingerPolicy& policy) {
        if (!policy.enabled || trigger.dead) return std::chrono::seconds{0};
        std::chrono::seconds duration{0};
        if (trigger.corrupted) {
            duration = (std::max)(policy.corrupted_linger, policy.pvp_linger);
            reason_ = "Corrupted";
        } else if (trigger.in_pvp_combat) {
            duration = policy.pvp_linger;
            reason_ = "in PvP combat";
        } else if (trigger.combatant) {
            duration = policy.pvp_linger;
            reason_ = "Combatant";
        }
        if (duration <= std::chrono::seconds{0}) {
            if (!active()) reason_ = {};
            return std::chrono::seconds{0};
        }
        if (!started_at_) started_at_ = now;
        const auto cap = *started_at_ + effective_max(policy);
        const auto wanted = (std::min)(cap, now + duration);
        if (!expires_at_ || wanted > *expires_at_) expires_at_ = wanted;
        return std::chrono::duration_cast<std::chrono::seconds>(*expires_at_ - now);
    }

    /// Extends an active linger when the lingering body takes further PvP damage, up to `started_at + max_linger`.
    /// Returns true if the deadline moved forward.
    bool extend_on_pvp_damage(Clock::time_point now, const CombatLogoutLingerPolicy& policy) {
        if (!active() || !policy.enabled || policy.pvp_linger <= std::chrono::seconds{0}) return false;
        const auto cap = *started_at_ + effective_max(policy);
        const auto wanted = (std::min)(cap, now + policy.pvp_linger);
        if (wanted > *expires_at_) {
            expires_at_ = wanted;
            return true;
        }
        return false;
    }

    /// Shortens an active linger once the lingering character has died and death settlement has run,
    /// leaving only `policy.dead_grace` so observers see the death before the connection is reaped.
    void shorten_on_death(Clock::time_point now, const CombatLogoutLingerPolicy& policy) {
        if (!active()) return;
        const auto grace = policy.dead_grace > std::chrono::seconds{0} ? policy.dead_grace : std::chrono::seconds{0};
        const auto wanted = now + grace;
        if (wanted < *expires_at_) expires_at_ = wanted;
    }

    bool active() const { return expires_at_.has_value(); }
    bool lingering(Clock::time_point now) const { return expires_at_ && now < *expires_at_; }

    std::chrono::seconds remaining(Clock::time_point now) const {
        if (!lingering(now)) return std::chrono::seconds{0};
        return std::chrono::duration_cast<std::chrono::seconds>(*expires_at_ - now);
    }

    std::string_view reason() const { return reason_; }

    void clear() {
        started_at_.reset();
        expires_at_.reset();
        reason_ = {};
    }

private:
    static std::chrono::seconds effective_max(const CombatLogoutLingerPolicy& policy) {
        const auto base = (std::max)(policy.corrupted_linger, policy.pvp_linger);
        return (std::max)(policy.max_linger, base);
    }

    std::optional<Clock::time_point> started_at_;
    std::optional<Clock::time_point> expires_at_;
    std::string_view reason_;
};

}  // namespace aoc::pvp
