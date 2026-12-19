// ============================================================================
//  world/leash_return_policy.h
//
//  Pure policy rules governing NPC leash and walk-home completion and walker
//  preemption.
//
//  When a leashing or returning creature's walk ends (`step.stopped`) without
//  actually reaching its destination -- because its walk duration budget
//  expired while stuck on a cliff wall before `stuck_home_seconds` elapsed,
//  because collision blocked its final stride, or because it stopped on the
//  wrong elevation tier vertically beneath its leash point -- the server must
//  snap it onto its destination before running `arrive_at_leash_point` or
//  `arrive_home`. Otherwise the creature clears its leash state while still
//  stranded away from its spawn/leash point.
//
//  Similarly, when combat commits to a leash or walk-home, any combat or
//  ambient walker (chase, step-back, ambient, lunge, push) must yield to the
//  return walk; only an already-running leash, walk-home, or GM `!walk` is
//  preserved.
//
//  LAYER: world / ai-movement
// ============================================================================
#pragma once

namespace aoc { namespace world {

/// Pure policy evaluator for NPC leash and walk-home termination and
/// preemption decisions.
class LeashReturnPolicy {
public:
    /// Extra horizontal slack beyond the walk's own arrival distance before a
    /// finished return walk is treated as having stopped short of its goal.
    static constexpr double kHorizontalToleranceCm = 150.0;

    /// Maximum vertical offset allowed between a creature's finished return
    /// position and its goal Z before it is treated as stranded on a different
    /// elevation tier (e.g., at the base of a cliff below its leash summit).
    static constexpr double kVerticalToleranceCm = 250.0;

    /// Inputs describing a return walk at the moment `step_walk_path` reports
    /// `step.stopped == true`.
    struct ReturnStopCheck {
        bool is_return_walk = false;  ///< True for `walker.leash || walker.home`.
        bool step_arrived = false;    ///< `step.arrived` from `step_walk_path`.
        bool ground_stuck = false;    ///< `walker.ground_stuck` from collision stepping.
        double x_cm = 0.0;            ///< Creature's current X position in cm.
        double y_cm = 0.0;            ///< Creature's current Y position in cm.
        double z_cm = 0.0;            ///< Creature's current Z position in cm.
        double goal_x_cm = 0.0;       ///< Final destination X in cm.
        double goal_y_cm = 0.0;       ///< Final destination Y in cm.
        double goal_z_cm = 0.0;       ///< Final destination Z in cm.
        double arrival_cm = 0.0;      ///< Walk's configured stop-short / arrival radius in cm.
    };

    /// Result of evaluating whether a stopped return walk must snap to its
    /// destination before completing arrival.
    struct SnapDecision {
        bool snap = false;
        const char* reason = "";
    };

    /// Subset of active `NpcWalker` role flags relevant to preemption when a
    /// leash or walk-home starts.
    struct ActiveWalkFlags {
        bool leash = false;
        bool home = false;
        bool gm_walk = false;
    };

    /// Evaluates whether a stopped leash/walk-home walk ended off-destination
    /// and therefore needs an authoritative snap before running arrival reset.
    static SnapDecision needs_destination_snap(const ReturnStopCheck& check) noexcept;

    /// Returns true if an existing walker with `flags` may be replaced by a
    /// newly committed leash or walk-home walk.
    static bool may_preempt_for_return(const ActiveWalkFlags& flags) noexcept;
};

}}  // namespace aoc::world
