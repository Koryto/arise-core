#pragma once
// ============================================================================
//  world/death_crate_ledger.h
//
//  When a death's crate is looked at (world/death_crate_drop.h, the user's
//  rule of 2026-10-04: a player who dies with a crate on their back has it
//  laid on the ground where they died). Kept apart from the rest of that
//  header so ClientState (net/connection/crate_drop_views.h) can hold one
//  without the crate and settings headers. Pure: no clock of its own.
// ============================================================================
#include <chrono>
#include <cstdint>
#include <optional>

namespace aoc::world {

/// A death's crate comes off no sooner than one combat tick after the death
/// (net/character/player_death.h, PlayerDeathReconciler::kSettle): the frame
/// the death is shown in at the earliest, never the killing blow's.
inline constexpr std::chrono::milliseconds kDeathCrateSettle{16};
/// A drop that could not be made -- the inventory unread, nowhere known to
/// put it, no NetGUID block, the store refusing -- is tried again this much
/// later while the carrier is still dead. The crate stays on the back
/// meanwhile, so nothing is lost by waiting.
inline constexpr std::chrono::seconds kDeathCrateRetry{1};

/// Where a death is, as far as its crate is concerned.
enum class DeathCrateStep {
    Alive,    // not dead: nothing to do
    Settled,  // this death's crate was settled already: laid down, none there, or the switch off
    Wait,     // too soon after the death, or a failed drop's retry not due yet
    Look,     // read the back now
};

/// One connection's account of the deaths whose crate it has settled, so a
/// death lays its crate down once: every keepalive asks while the character
/// is dead, and a revive asks once more. Keyed by the character's own
/// `died_at`, which a new death replaces and a pawn reopened does not. The
/// stored inventory is the backstop: a crate that left the back is not
/// there to be laid down twice.
struct DeathCrateLedger {
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> settled_for;  // the death whose crate is settled
    std::optional<Clock::time_point> failing_for;  // the death whose drop failed, and so...
    Clock::time_point retry_at{};                   // ...when it is tried again
    uint32_t failures = 0;                          // ...and how often it has failed

    /// What to do for a character `dead` since `died_at`, at `now`.
    /// `reviving`: the character is about to be stood up in place
    /// (`revive_player`), the last chance this death has -- neither the
    /// settle nor a pending retry holds it back then.
    DeathCrateStep step(bool dead, Clock::time_point died_at, Clock::time_point now, bool reviving = false) const {
        if (!dead) return DeathCrateStep::Alive;
        if (settled_for && *settled_for == died_at) return DeathCrateStep::Settled;
        if (!reviving) {
            if (now - died_at < kDeathCrateSettle) return DeathCrateStep::Wait;
            if (failing_for && *failing_for == died_at && now < retry_at) return DeathCrateStep::Wait;
        }
        return DeathCrateStep::Look;
    }
    /// The death's crate is settled: never looked at again.
    void settled(Clock::time_point died_at) {
        settled_for = died_at;
        failing_for.reset();
        failures = 0;
    }
    /// The drop failed: tried again `kDeathCrateRetry` from `now`. Returns
    /// how many times this death's drop has failed, 1 the first time (the
    /// one worth a warning).
    uint32_t failed(Clock::time_point died_at, Clock::time_point now) {
        if (!failing_for || *failing_for != died_at) {
            failing_for = died_at;
            failures = 0;
        }
        retry_at = now + kDeathCrateRetry;
        return ++failures;
    }
};

}  // namespace aoc::world
