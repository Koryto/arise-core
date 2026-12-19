#pragma once
// Where a player has stood on the ground, in the order they stood there: the
// one record of walkable ground this server has where there is no navmesh,
// no collision and -- on a machine without terrain/verra-heights.bin, or
// anywhere off the landscape it covers -- no heights either
// (docs/creature-ai.md, "The player's grounded trail").
//
// Fed every move the player's own client sends on its pawn channel
// (net/game_server/game_server_receive.inl, `feed_ground_trail`): a move in
// MOVE_Walking or MOVE_NavWalking is on a floor, and the floor is its z less
// a player's standing height (`kPlayerStandingHeightCm`, 98 cm: the middle
// of the capsule over the feet). A move in any other mode -- falling,
// swimming, flying, a custom mode -- is in the air, and adds nothing.
//
// The trail is cut into segments wherever the walked ground does not join:
// a landing more than `break_drop_cm` above or below where the jump took
// off (onto a ledge, off a roof), a jump across more than `break_gap_cm`
// (a teleport), or a floor that changed between two grounded moves by more
// than anybody walks (`walk_grade` per cm, plus `break_drop_cm`) even when
// the move in the air between them was never seen. A creature follows one
// segment; it does not step from one to the next (world/npc_ground_chase.h).
//
// Header-only and std-only, so a test feeds it moves with no server at all.
#include "world/monster_definition.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

namespace aoc::world {

/// The trail's own numbers (config/creature-ai.json, "trail_chase").
struct GroundTrailRule {
    double spacing_cm = 50;       // a point at least every this far, flat
    double rise_cm = 20;          // ... or every this much floor change
    double walk_grade = 1.0;      // floor change per flat cm somebody walks
    double break_drop_cm = 50;    // more than this, landed or stepped, cuts
    double break_gap_cm = 1500;   // a flat jump farther than this cuts
    std::size_t limit = 512;      // points kept; the oldest go first
};

/// One point of the trail: where a player stood, and the floor under them.
/// `seq` counts every point the trail ever kept, so a point's index in
/// `GroundTrail::points()` is `seq - points().front().seq`.
struct TrailPoint {
    double x_cm = 0, y_cm = 0, floor_cm = 0;
    uint64_t seq = 0;
    uint32_t segment = 0;
};

class GroundTrail {
public:
    /// One move of the player's own. `actor_z_cm` is the move's z (the middle
    /// of the capsule); `grounded` its movement mode on a floor; `t_s` a
    /// monotonic clock in seconds.
    void observe(double x_cm, double y_cm, double actor_z_cm, bool grounded, double t_s,
                 const GroundTrailRule& rule) {
        if (!std::isfinite(x_cm) || !std::isfinite(y_cm) || !std::isfinite(actor_z_cm) || !std::isfinite(t_s))
            return;
        if (!grounded) {
            if (!airborne_) {
                airborne_ = true;
                airborne_since_ = t_s;
                takeoff_floor_ = last_ ? std::optional<double>(last_->floor_cm) : std::nullopt;
            }
            return;
        }
        const double floor = actor_z_cm - kPlayerStandingHeightCm;
        bool cut = cut_pending_;
        if (last_) {
            const double flat = std::hypot(x_cm - last_->x_cm, y_cm - last_->y_cm);
            if (airborne_ && takeoff_floor_ && std::abs(floor - *takeoff_floor_) > rule.break_drop_cm) cut = true;
            if (flat > rule.break_gap_cm) cut = true;
            if (std::abs(floor - last_->floor_cm) > rule.break_drop_cm + rule.walk_grade * flat) cut = true;
        }
        airborne_ = false;
        takeoff_floor_.reset();
        cut_pending_ = false;
        if (cut && segment_has_point_) {
            ++segment_;
            segment_has_point_ = false;
        }
        bool append = !segment_has_point_;
        if (!append) {
            const auto& head = points_.back();
            append = std::hypot(x_cm - head.x_cm, y_cm - head.y_cm) >= rule.spacing_cm ||
                     std::abs(floor - head.floor_cm) >= rule.rise_cm;
        }
        if (append) {
            points_.push_back({x_cm, y_cm, floor, next_seq_++, segment_});
            segment_has_point_ = true;
            while (points_.size() > rule.limit && !points_.empty()) points_.pop_front();
        }
        last_ = Grounded{x_cm, y_cm, floor, t_s};
    }

    /// The next grounded move starts a new segment, and until it comes the
    /// floor is not known (`standing_floor_cm`): a mount, a dismount, a
    /// teleport.
    void cut() {
        cut_pending_ = true;
        airborne_ = false;
        takeoff_floor_.reset();
    }

    const std::deque<TrailPoint>& points() const { return points_; }
    const TrailPoint* head() const { return points_.empty() ? nullptr : &points_.back(); }
    bool airborne() const { return airborne_; }
    double airborne_since() const { return airborne_since_; }
    /// Whether `cut` has run since the last grounded move.
    bool cut_pending() const { return cut_pending_; }
    /// Whether any grounded move was ever seen.
    bool ever_grounded() const { return last_.has_value(); }

    /// The floor the player stands on now, or nothing when it is not known:
    /// in the air longer than `airborne_grace_s` (a jump shorter than that
    /// keeps the floor it left), never grounded, cut since (a mount, a
    /// teleport), or -- grounded -- standing more than `match_cm` flat from
    /// where the last grounded move put them (it moved some other way).
    std::optional<double> standing_floor_cm(double live_x_cm, double live_y_cm, double now_s,
                                            double airborne_grace_s, double match_cm) const {
        if (!last_ || cut_pending_) return std::nullopt;
        if (airborne_) {
            if (now_s - airborne_since_ > airborne_grace_s) return std::nullopt;
            return last_->floor_cm;
        }
        if (std::hypot(live_x_cm - last_->x_cm, live_y_cm - last_->y_cm) > match_cm) return std::nullopt;
        return last_->floor_cm;
    }

private:
    struct Grounded {
        double x_cm, y_cm, floor_cm, t_s;
    };
    std::deque<TrailPoint> points_;
    uint64_t next_seq_ = 0;
    uint32_t segment_ = 0;
    bool segment_has_point_ = false;
    bool cut_pending_ = false;
    std::optional<Grounded> last_;
    bool airborne_ = false;
    double airborne_since_ = 0;
    std::optional<double> takeoff_floor_;
};

}  // namespace aoc::world
