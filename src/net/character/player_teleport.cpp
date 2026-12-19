// Member function bodies for PlayerTeleport.
// See net/character/player_teleport.h for the class declaration and what a
// teleport is on the wire (docs/moving-a-player.md).

#include "net/character/player_teleport.h"

#include <cstddef>

namespace aoc::net {

TeleportAnswer PlayerTeleport::answer(const CharacterPosition& reported, uint8_t mode, bool may_release,
                                      Clock::time_point level_visibility_at, Clock::time_point now,
                                      bool world_ready, bool flying) {
    const uint8_t release_mode = flying ? kMoveFlying : kMoveFalling;
    if (world_ready) { if (!ready_since_) ready_since_ = now; }
    else ready_since_.reset();
    switch (stage_) {
    case Stage::Displaced:
        // A launch: corrected once in place with its velocity, then the
        // client's own flight, every move of it taken, until it is over.
        if (airborne_) {
            if (!may_release) {
                enter(Stage::Abandoned, now);
                return {};
            }
            if (!stage_corrections_) return correct(kMoveFalling, now, false);
            if (now - stage_since_ >= *airborne_ + kRetry) {
                enter(Stage::Done, now);
                return {};
            }
            return {false, false, kMoveFalling, true};
        }
        // Combat endpoint approximation, not a streaming teleport. A stale
        // pre-correction move cannot undo the authoritative destination.
        if (!may_release || now - stage_since_ >= kRetry) {
            enter(Stage::Abandoned, now);
            return {};
        }
        if (stage_corrections_ && distance_squared(reported, to_) <= kArrivalToleranceCm*kArrivalToleranceCm) {
            enter(Stage::Done, now);
            return {};
        }
        if (!stage_corrections_) return correct(kMoveFalling, now, false);
        return {false, false, kMoveFalling, false};
    case Stage::Place:
        if (arrived(reported, mode, !may_release || respawn_)) {
            // Taken. A client not in MOVE_None there was already free
            // (a teleport to where it stood corrects nothing); one in it
            // is held, whether or not it may yet be released.
            enter(mode == kMoveNone ? Stage::Hold : Stage::Done, now);
            return {};
        }
        if (now - stage_since_ >= kGiveUp) {
            enter(Stage::Abandoned, now);
            return {};
        }
        // If the client already took the placing once, was only pulled back to
        // Place by an out-of-order move ahead of 77, and has since sent 77
        // (`phase_in_ready_`), let it continue into Guard instead of slamming it
        // back up into MOVE_None.
        if (taken_ && !rehold_ && !login_ && phase_in_ready_ && may_release
            && stage_corrections_ > 0 && mode != kMoveNone && reports_new_place(reported)) {
            enter(Stage::Guard, now);
            if (!first_release_) first_release_ = now;
            return guard(reported, mode, now, flying);
        }
        // The new place, out of MOVE_None, after a placing has gone out: the
        // client took it and has been stood up since -- a revive does that
        // at once (the top of player_teleport.h). Placed again now, not after
        // the retry's second, which it would spend falling. A stale move
        // that merely passed the midpoint of a short hop gets the same
        // answer, which only places it sooner.
        if (stage_corrections_ > 0 && mode != kMoveNone && reports_new_place(reported))
            return place_again(now);
        if (stage_corrections_ == 0 || now - last_correction_ >= kRetry)
            return correct(kMoveNone, now, false);
        return {false, false, 0, false};
    case Stage::Hold: {
        // The client sent ServerClientIsReadyToPhaseIn (77) and already exited
        // MOVE_None into MOVE_Falling (or MOVE_Walking) on its own before the
        // server sent a Release correction. Hand it directly to Guard rather than
        // slamming it back up into MOVE_None at the arrival point.
        if (phase_in_ready_ && may_release && !login_ && !rehold_ && mode != kMoveNone) {
            enter(Stage::Guard, now);
            if (!first_release_) first_release_ = now;
            return guard(reported, mode, now, flying);
        }
        // Out of MOVE_None before it is let fall: stood up while held by a
        // revive -- of a player who died while held, or a respawn's that
        // landed after the placing was taken -- not a client ready to move
        // (a phased-out respawn stays in MOVE_None until its 77, and with
        // `respawn_phase_out` off nobody is phased out). Back to placing, with a stage's reliable first
        // correction, and held again once it reports MOVE_None there.
        if (mode != kMoveNone) {
            enter(Stage::Place, now);
            return place_again(now);
        }
        // Dead now -- newly, or a respawn placement not yet stood up --
        // stays here rather than being let fall: keep `stage_since_` at
        // now, so the hold and quiet clock below starts counting from
        // the revive, not from whenever death began.
        if (!may_release) {
            stage_since_ = now;
            return {};
        }
        const auto held = now - stage_since_;
        bool release;
        if (rehold_)
            release = held >= kRehold;   // placed again after a fall: a short hold, with no layout or level request to wait for
        else if (login_)
            release = held >= kLoginHoldMax
                || (ready_since_ && now - *ready_since_ >= kLoginLayoutSettle);
        else if (flying)
            release = phase_in_ready_ || held >= kMinimumHold;   // MOVE_Flying has no gravity and cannot fall through unloaded ground
        else
            release = phase_in_ready_   // the client said it is ready (77): retail lets it fall at once (tank 4483 -> 4486)
                || (held >= kMinimumHold
                    && ((now - level_visibility_at >= kStreamingQuiet && world_ready) || held >= kMaximumHold));
        if (release) {
            enter(Stage::Release, now);
            return correct(release_mode, now, true);
        }
        return {};
    }
    case Stage::Release:
        if (mode != kMoveNone) {
            // Let fall, and out of MOVE_None: not over yet, for any teleport -- the pawn is watched until it stands (`guard`).
            enter(Stage::Guard, now);
            if (!first_release_) first_release_ = now;
            return guard(reported, mode, now, flying);
        }
        if (now - stage_since_ >= kGiveUp) {
            enter(Stage::Abandoned, now);
            return {};
        }
        // The form Place uses above: no correction sent yet is owed one, whatever `last_correction_` says -- it is the clock's origin until the first
        // goes out. A teleport enters Release together with its first correction (Hold, above), so for one this is the check it always was.
        if (stage_corrections_ == 0 || now - last_correction_ >= kRetry) return correct(release_mode, now, true);
        return {};
    case Stage::Guard:
        return guard(reported, mode, now, flying);
    case Stage::Done:
    case Stage::Abandoned:
        break;
    }
    return {};
}

PlayerTeleport PlayerTeleport::displaced(const CharacterPosition& from, const CharacterPosition& to,
                                         double yaw_deg, Clock::time_point now) {
    PlayerTeleport moved(from, to, yaw_deg, now);
    moved.stage_ = Stage::Displaced;
    return moved;
}

PlayerTeleport PlayerTeleport::launched(const CharacterPosition& at, const std::array<double, 3>& velocity,
                                        double yaw_deg, Clock::duration airborne, Clock::time_point now) {
    PlayerTeleport launch(at, at, yaw_deg, now);
    launch.stage_ = Stage::Displaced;
    launch.velocity_ = velocity;
    launch.airborne_ = airborne;
    return launch;
}

PlayerTeleport PlayerTeleport::let_fall(const CharacterPosition& at, Clock::time_point now) {
    PlayerTeleport release(at, at, std::nullopt, now);
    release.stage_ = Stage::Release;
    return release;
}

// After any teleport let the pawn fall: a move far below the held spot -- 500 m
// for a teleport that is no login's, 300 cm for a login's -- is a fall out of
// the world, through ground that is not there yet, so it is placed again and
// held briefly (the Hold stage's `rehold_` rule); a Walking move not that far
// below, or running out the guard's window or total (a login's own, shorter ones
// for a login), ends it. A move below the tolerance is a fall whatever mode it
// reports: a Walking one is a pawn that landed on ground the held floor was to
// be above -- a town's floor not yet loaded, the terrain under it -- which is
// not where it was sent.
TeleportAnswer PlayerTeleport::guard(const CharacterPosition& reported, uint8_t mode, Clock::time_point now, bool flying) {
    if (flying && mode == kMoveFlying) {
        enter(Stage::Done, now);
        return {};
    }
    if (now - stage_since_ >= fall_window() || now - *first_release_ >= guard_total()) {
        enter(Stage::Done, now);
        return {};
    }
    if (reported[2] < to_[2] - fall_tolerance()) {
        // A login restores a place the character stood on, so a fall below it is always a floor that has not loaded, and only its total ends the placing again. Any
        // other destination may have no ground under it at all: after `kGuardReplacings` placings the pawn is let fall for good, believed from here on.
        if (!login_ && replacings_ >= kGuardReplacings) {
            guard_spent_ = true;
            enter(Stage::Done, now);
            return {};
        }
        ++replacings_;
        rehold_ = true;
        enter(Stage::Place, now);
        auto out = place_again(now);
        out.stood_up = false;
        out.fell = true;
        return out;
    }
    if (mode == kMoveWalking) enter(Stage::Done, now);
    return {};
}

const char* PlayerTeleport::name(Stage stage) {
    switch (stage) {
    case Stage::Place: return "placing";
    case Stage::Displaced: return "displaced";
    case Stage::Hold: return "held";
    case Stage::Release: return "let fall";
    case Stage::Guard: return "guarded against a fall";
    case Stage::Done: return "done";
    case Stage::Abandoned: return "abandoned";
    }
    return "?";
}

bool PlayerTeleport::reports_new_place(const CharacterPosition& reported) const {
    return distance_squared(reported, to_) <= distance_squared(reported, from_);
}

bool PlayerTeleport::arrived(const CharacterPosition& reported, uint8_t mode, bool guarded) const {
    if (stage_corrections_ == 0) {
        if (guarded) return false;
        return reports_new_place(reported);
    }
    if (mode != kMoveNone) return false;
    if (distance_squared(reported, to_) <= kArrivalToleranceCm * kArrivalToleranceCm) return true;
    return reports_new_place(reported);
}

double PlayerTeleport::distance_squared(const CharacterPosition& a, const CharacterPosition& b) {
    double sum = 0;
    for (size_t axis = 0; axis < 3; ++axis) sum += (a[axis] - b[axis]) * (a[axis] - b[axis]);
    return sum;
}

void PlayerTeleport::enter(Stage stage, Clock::time_point now) {
    if (stage == Stage::Hold) taken_ = true;
    stage_ = stage;
    stage_since_ = now;
    stage_corrections_ = 0;
}

TeleportAnswer PlayerTeleport::correct(uint8_t mode, Clock::time_point now, bool trusted) {
    const bool first = stage_corrections_ == 0;
    ++stage_corrections_;
    last_correction_ = now;
    return {true, first, mode, trusted};
}

TeleportAnswer PlayerTeleport::place_again(Clock::time_point now) {
    auto out = correct(kMoveNone, now, false);
    out.stood_up = true;
    return out;
}

}  // namespace aoc::net
