// Holds the bodies moved out of player_death.h.
// The header's own file comment explains the thing.
#include "net/character/player_death.h"

namespace aoc::net {

bool revive_due(bool dead, std::chrono::steady_clock::time_point died_at,
                std::chrono::steady_clock::time_point now, double after_seconds) {
    if (!dead) return false;
    // A timer that cannot be switched off: a nonsense setting falls back to
    // the default rather than to never.
    if (!(after_seconds > 0) || !(after_seconds < 1e7)) after_seconds = kDefaultPlayerReviveSeconds;
    return std::chrono::duration<double>(now - died_at).count() >= after_seconds;
}

PlayerDeathReconciler::Step PlayerDeathReconciler::next(bool dead, Clock::time_point died_at, Clock::time_point now) const {
        if (dead && !shown_dead_ && now - died_at >= kSettle) return Step::Die;
        if (!dead && shown_dead_) return Step::Revive;
        return Step::None;
}

PlayerDeathReconciler::Pass PlayerDeathReconciler::plan(bool dead, Clock::time_point died_at, Clock::time_point now,
                                                       bool ready, double revive_after_seconds, bool mounted, bool timer_held) const {
        Pass pass;
        if (!timer_held && revive_due(dead, died_at, now, revive_after_seconds)) {
            pass.actions.insert(pass.actions.end(), {DeathAction::Revive, DeathAction::ResetForRevive});
            dead = false;
        }
        // A client with no pawn yet is told nothing; the reconciler was reset
        // when its pawn opened and asks again once it is ready.
        if (!ready) return pass;
        pass.step = next(dead, died_at, now);
        if (pass.step == Step::Die) {
            if (mounted) pass.actions.push_back(DeathAction::PutMountAway);
            pass.actions.insert(pass.actions.end(), {DeathAction::SendLocation, DeathAction::SendDead,
                                                     DeathAction::ResetForDeath});
        } else if (pass.step == Step::Revive) {
            // Revived some other way -- a request, `!revive`, the inbox --
            // the reset is owed here; the timer's is already in the pass.
            if (pass.actions.empty()) pass.actions.push_back(DeathAction::ResetForRevive);
            pass.actions.insert(pass.actions.end(), {DeathAction::ReplicateStats, DeathAction::SendAlive});
        }
        return pass;
}

bool PlayerDeathReconciler::first_refusal(Clock::time_point died_at) {
        if (refused_for_ == died_at) return false;
        refused_for_ = died_at;
        return true;
}

}  // namespace aoc::net
