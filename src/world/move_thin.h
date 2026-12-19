#pragma once
// A fight's walk leaving out moving updates that say nothing new (config/combat.json `move_thin`, `!ai thin`;
// docs/monster-ai-cost-results.md). Off unless switched on: it spares the client nothing unless the client carries a
// creature on along the velocity it was sent between two updates, which is not known -- docs/replicated-movement.md,
// "A stream of positions, not a velocity", finds an actor moved only by the positions it is sent. So it is a switch
// for a test round to look at, not a default. Pure.

namespace aoc::world {

/// What a fight's walk last sent its watchers.
struct MoveSent {
    double x = 0, y = 0, vx = 0, vy = 0;
    double at_s = 0;
    bool any = false;
};

/// Chosen, not read: a moving update is sent at least this often, the velocity may drift this share of the speed and
/// the place the client has carried it to this far from the server's before one is due.
inline constexpr double kThinKeepSeconds = 0.25;
inline constexpr double kThinTurnShare = 0.05;
inline constexpr double kThinDriftCm = 30.0;

/// Whether a moving update is needed: one that says the same velocity as the last, while the walk goes on along one
/// line (not round a corner, not slowed) and where the last update carried on at its velocity is within
/// `kThinDriftCm` of where the server has the creature, is left out -- at most `kThinKeepSeconds` of them in a row.
/// A clock that went back sends.
bool move_update_needed(const MoveSent& sent, double x, double y, double vx, double vy, double now_s);

}  // namespace aoc::world
