#pragma once
// What a monster decides to do about the players near it.
//
// Three states, the ones every retail mob visibly has:
//
//   Idle    standing at its spawn point. A player who comes within its
//           AggroRadius -- capped at 5 m, where the Blueprints say 20 --
//           and never for a creature whose radius is zero -- or who hits
//           it, becomes its target.
//   Chase   running at its target until it is close enough to strike.
//   Return  running home again, healed, taking no new target on the way:
//           when the target is gone, dead or hidden, has pulled it more than
//           40 m from home (or its LeashDistance, if that is shorter), or has
//           kept out of reach for eight seconds without hitting it.
//
// ## Where it can walk
//
// The server has no terrain and no navmesh, and a simulated proxy is placed
// where the server says -- a mob sent a metre above the grass hangs there.
// What the server does have is every position the target has reported, and
// each of those stands on walkable ground. So the chase follows the player's
// own trail: the target's position is appended whenever it has moved a
// metre, and the mob runs from point to point. Its height on each point is
// the player's, less the player's half height and plus its own, which puts
// its capsule on the same ground. It cuts straight across only on its last
// step in -- a straight line anywhere else is where nobody walked, and that is
// how a mob ends up through a wall. Going home it walks back along its own
// footsteps.
//
// Everything here is pure: `tick` takes the players it may see and hands back
// what changed. The server owns the clock, the network and the damage.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

struct NpcPoint {
    double x = 0, y = 0, z = 0;
};

inline double npc_distance(const NpcPoint& a, const NpcPoint& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}
inline double npc_flat_distance(const NpcPoint& a, const NpcPoint& b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

// A player as a monster sees one.
struct NpcSighting {
    NpcPoint at;          // the actor origin the client reported
    bool alive = true;
    bool hidden = false;  // in stealth, or otherwise not to be noticed
};

enum class NpcMind { Idle, Chase, Return };

inline const char* npc_mind_name(NpcMind mind) {
    switch (mind) {
        case NpcMind::Idle: return "idle";
        case NpcMind::Chase: return "chase";
        case NpcMind::Return: return "return";
    }
    return "?";
}

struct NpcBrainConfig {
    double aggro_radius_cm = 2000;
    double leash_distance_cm = 14000;
    double run_speed_cm_s = 600;
    double half_height_cm = 88;
    double body_radius_cm = 34;
    // Retail runs a leashing mob home faster than it chased.
    double return_speed_factor = 1.5;
    // How far above or below it still notices someone: SightVerticalTolerance.
    double vertical_tolerance_cm = 650;
    // How close a player has to come before it notices them unprovoked. The
    // Blueprints say 20 m for nearly everything and up to 100 m for some; the
    // smaller of the two wins, so a creature whose radius is zero still never
    // notices anyone.
    //
    // This was five metres, which is barely more than the two a mob needs to
    // swing. Every aggro in a twenty-minute session fired between 275 and
    // 500 cm, and from the player's seat nothing ever came for them (live,
    // 2026-09-23). Fifteen metres is far enough to read as a charge and near
    // enough not to pull a whole camp across a clearing, which is what the
    // cap is here for.
    double aggro_limit_cm = 1500;
    // How far from home it will actually run. The Blueprints' LeashDistance
    // is 140 m for nearly everything, and a mob that runs as fast as the
    // player followed them the whole way; this is the reset range players
    // expect, and the smaller of the two wins. It has to stay well clear of
    // the aggro radius, or a mob that noticed someone at the edge of its
    // sight leashes before it can arrive.
    double pursuit_limit_cm = 6000;
    // A chase that neither reaches its target nor is fed by a hit for this
    // long is given up.
    //
    // Eight seconds was tuned when a chase started five metres out. A mob
    // that notices someone at fifteen takes about eleven to get there --
    // measured live, 2026-09-23: one Bandit_Raider gave up 2458 cm from home
    // without arriving, went home, noticed the same player again and that
    // time landed a blow eleven seconds after starting. Most chases were
    // being cut off just short of contact.
    double give_up_seconds = 20;
    // Inside this it stops retracing its target's footsteps and heads
    // straight at them. See `NpcBrain::direct_cm`.
    double direct_limit_cm = 1000;
    // A swing every this many seconds while in reach, the first one after a
    // short wind-up so a mob arriving at a run does not strike on arrival.
    double attack_interval_seconds = 2.0;
    double attack_windup_seconds = 0.6;
    // How far out a ranged attacker stops and shoots: its StateTree's own
    // engage distance (world/npc_behaviour_catalog.h), 20 m for the
    // Highwayman healer. Zero for one that swings, which runs in to arm's
    // length -- as the archer did too, until it loosed its bow point-blank.
    double attack_range_cm = 0;
};

// What one tick did, for the server to act on.
struct NpcBrainStep {
    bool moved = false;          // position or velocity changed: send an update
    bool started = false;        // it was standing and now walks (gait 1)
    bool stopped = false;        // it was walking and now stands (gait 0)
    bool aggro = false;          // it took a target this tick
    bool leashed = false;        // it gave up and turned for home this tick
    bool home = false;           // it reached home this tick
    bool in_reach = false;       // close enough to its target to strike
    bool attack = false;         // it swings at its target this tick
};

class NpcBrain {
public:
    // A player's capsule: 96 cm half height, read live (docs/re/actor-capsules.json).
    static constexpr double kPlayerHalfHeightCm = 96;
    // A new trail point once the target has moved this far.
    static constexpr double kTrailSpacingCm = 100;
    // The steepest step it will take, as a rise over its own run: UE's own
    // walkable floor angle of 44.765 degrees, whose tangent is a shade under
    // one. See `move_toward`.
    static constexpr double kWalkableSlope = 0.99;
    // Inside this it abandons the trail and heads straight at its target.
    //
    // This used to be arm's length, on the reasoning that a straight line is
    // where the player did not walk and that is how a mob ends up through a
    // rock -- the server has no walls to test. True, and it also meant a mob
    // retraced fifteen metres of the player's own footsteps to reach them: it
    // chased where they HAD been, so a player who kept moving was never
    // caught and nothing ever arrived (live, 2026-09-23).
    //
    // Ten metres is the compromise. Beyond it a creature still follows the
    // trail, which is the only thing standing in for a path; inside it, it
    // comes at you. Until the server has ground to test, closing the distance
    // and going through a rock on the way is the better of the two failures.
    double direct_cm() const {
        return std::max(melee_reach_cm() + kTrailSpacingCm, config_.direct_limit_cm);
    }
    static constexpr size_t kTrailLimit = 400;
    // Metres a second gained per second: 600 in a third of a second.
    static constexpr double kAccelerationCm_s2 = 2000;

    NpcBrain() = default;
    NpcBrain(NpcPoint home, double home_yaw_deg, NpcBrainConfig config)
        : config_(config), home_(home), at_(home), yaw_deg_(home_yaw_deg), home_yaw_deg_(home_yaw_deg) {}

    NpcMind mind() const { return mind_; }
    const std::string& target() const { return target_; }
    const NpcPoint& at() const { return at_; }
    const NpcPoint& home() const { return home_; }
    const NpcPoint& velocity() const { return velocity_; }
    double yaw_deg() const { return yaw_deg_; }
    bool moving() const { return speed_ > 0; }
    const NpcBrainConfig& config() const { return config_; }
    // How close counts as close enough to strike: the two bodies touching,
    // and a metre and a half of reach beyond -- or, for one that shoots, its
    // range.
    double melee_reach_cm() const { return config_.body_radius_cm + 34 + 150; }
    double reach_cm() const { return std::max(melee_reach_cm(), config_.attack_range_cm); }
    // Closer than this and the two bodies overlap: it backs off to
    // `stand_off_cm`, which is still inside its reach. A player's capsule
    // radius is 22 cm (docs/re/actor-capsules.json).
    double personal_space_cm() const { return config_.body_radius_cm + 22 + 40; }
    double stand_off_cm() const { return config_.body_radius_cm + 22 + 110; }

    // Hit by someone: they become the target unless it is already busy with
    // one or on its way home. A hit from the target it is already chasing
    // keeps its interest up. True only when it took a new target.
    bool provoke(const std::string& who) {
        if (who.empty()) return false;
        if (mind_ == NpcMind::Chase && who == target_) quiet_seconds_ = 0;
        if (mind_ != NpcMind::Idle) return false;
        begin_chase(who);
        return true;
    }
    double leash_cm() const { return std::min(config_.leash_distance_cm, config_.pursuit_limit_cm); }
    double aggro_cm() const { return std::min(config_.aggro_radius_cm, config_.aggro_limit_cm); }

    // Dead where it stands: no target, no motion, and no thought until it is
    // `reset` -- a corpse that went on looking would chase from the ground.
    void stand_down() {
        mind_ = NpcMind::Idle;
        target_.clear();
        path_.clear();
        footsteps_.clear();
        halt();
    }

    // Back to where it stood, at once: a respawn, a reroll.
    void reset() {
        mind_ = NpcMind::Idle;
        target_.clear();
        path_.clear();
        footsteps_.clear();
        at_ = home_;
        yaw_deg_ = home_yaw_deg_;
        speed_ = 0;
        velocity_ = {};
    }

    /// A walkable way from where it stands to a goal (both origins): the
    /// corners still ahead, at origin height. Nothing where there is no
    /// navmesh to ask (the trail, as before); none at all where the navmesh
    /// has no way there (it stands). The server's (world/nav_course.h).
    using Pather = std::function<std::optional<std::vector<NpcPoint>>(const NpcPoint& from, const NpcPoint& to)>;

    NpcBrainStep tick(double seconds, const std::map<std::string, NpcSighting>& players,
                      const Pather& pather = {}) {
        NpcBrainStep step;
        if (!(seconds > 0)) return step;
        pather_ = pather ? &pather : nullptr;
        struct Done {
            const Pather*& p;
            ~Done() { p = nullptr; }
        } done{pather_};
        const bool was_moving = moving();
        if (mind_ == NpcMind::Idle) look(players, step);
        if (mind_ == NpcMind::Chase) chase(seconds, players, step);
        if (mind_ == NpcMind::Return) go_home(seconds, step);
        if (mind_ == NpcMind::Idle && speed_ > 0) halt();
        step.started = !was_moving && moving();
        step.stopped = was_moving && !moving();
        step.moved = step.moved || step.started || step.stopped;
        return step;
    }

private:
    void begin_chase(const std::string& who) {
        mind_ = NpcMind::Chase;
        target_ = who;
        quiet_seconds_ = 0;
        swing_in_ = config_.attack_windup_seconds;
        path_.clear();
        footsteps_.clear();
        footsteps_.push_back(at_);
    }

    void look(const std::map<std::string, NpcSighting>& players, NpcBrainStep& step) {
        if (!(aggro_cm() > 0)) return;
        const std::string* nearest = nullptr;
        double best = aggro_cm();
        for (const auto& [who, seen] : players) {
            if (!seen.alive || seen.hidden) continue;
            if (std::abs(seen.at.z - at_.z) > config_.vertical_tolerance_cm) continue;
            const double d = npc_flat_distance(seen.at, at_);
            if (d <= best) { best = d; nearest = &who; }
        }
        if (!nearest) return;
        begin_chase(*nearest);
        step.aggro = true;
    }

    // Where its own origin goes when it stands where the player stands.
    NpcPoint ground_for(const NpcPoint& player) const {
        return {player.x, player.y, player.z - kPlayerHalfHeightCm + config_.half_height_cm};
    }

    void leash(NpcBrainStep& step) {
        mind_ = NpcMind::Return;
        target_.clear();
        path_.clear();
        step.leashed = true;
    }

    void chase(double seconds, const std::map<std::string, NpcSighting>& players, NpcBrainStep& step) {
        const auto seen = players.find(target_);
        quiet_seconds_ += seconds;
        swing_in_ -= seconds;
        if (seen == players.end() || !seen->second.alive || seen->second.hidden ||
            npc_flat_distance(at_, home_) > leash_cm() || quiet_seconds_ > config_.give_up_seconds) {
            leash(step);
            return;
        }
        const auto goal = ground_for(seen->second.at);
        // Face it whatever happens next.
        const double facing = yaw_deg_;
        if (npc_flat_distance(goal, at_) > 1) face(goal);
        const double gap = npc_flat_distance(goal, at_);
        if (gap <= reach_cm() && gap < personal_space_cm()) {
            // The player has walked into it. It steps back to arm's length,
            // still facing them: a mob standing inside a player is what left
            // Double Strike answering "Error" -- the client could not tell
            // which way the target lay.
            step.in_reach = true;
            quiet_seconds_ = 0;
            NpcPoint away{at_.x - goal.x, at_.y - goal.y, 0};
            const double length = std::hypot(away.x, away.y);
            if (length > 1) { away.x /= length; away.y /= length; }
            else {
                const double yaw = yaw_deg_ * 3.14159265358979323846 / 180.0;
                away = {-std::cos(yaw), -std::sin(yaw), 0};
            }
            path_.assign({NpcPoint{goal.x + away.x * stand_off_cm(), goal.y + away.y * stand_off_cm(), goal.z}});
            advance(seconds, config_.run_speed_cm_s * 0.5, 0, step);
            face(goal);
            step.moved = true;
            if (swing_in_ <= 0) {
                step.attack = true;
                swing_in_ = config_.attack_interval_seconds;
            }
            return;
        }
        if (gap <= reach_cm()) {
            step.in_reach = true;
            quiet_seconds_ = 0;
            path_.clear();
            // Standing its ground says something only when it stops or turns
            // by at least one step of the byte the client reads its yaw from.
            const double turned = std::abs(std::remainder(yaw_deg_ - facing, 360.0));
            if (speed_ > 0 || turned >= 360.0 / 256.0) step.moved = true;
            else yaw_deg_ = facing;
            // Arriving at a run starts the wind-up over, however long the
            // chase took.
            if (speed_ > 0) swing_in_ = std::max(swing_in_, config_.attack_windup_seconds);
            if (speed_ > 0) halt();
            if (swing_in_ <= 0) {
                step.attack = true;
                swing_in_ = config_.attack_interval_seconds;
            }
            return;
        }
        // Where the navmesh knows the ground: its corners, round whatever
        // stands between, and no trail. Where it has no way: it stands.
        if (pather_) {
            if (auto way = (*pather_)(at_, goal)) {
                path_.assign(way->begin(), way->end());
                if (path_.empty()) {
                    if (speed_ > 0) {
                        halt();
                        step.moved = true;
                    }
                    return;
                }
                advance(seconds, config_.run_speed_cm_s, reach_cm(), step);
                if (footsteps_.empty() || npc_distance(footsteps_.back(), at_) >= kTrailSpacingCm)
                    footsteps_.push_back(at_);
                return;
            }
        }
        if (path_.empty() || npc_distance(path_.back(), goal) >= kTrailSpacingCm) path_.push_back(goal);
        while (path_.size() > kTrailLimit) path_.pop_front();
        // On its last step: straight at it. The trail behind is no longer needed.
        if (npc_flat_distance(goal, at_) <= direct_cm()) {
            path_.clear();
            path_.push_back(goal);
        }
        advance(seconds, config_.run_speed_cm_s, reach_cm(), step);
        if (footsteps_.empty() || npc_distance(footsteps_.back(), at_) >= kTrailSpacingCm)
            footsteps_.push_back(at_);
    }

    void go_home(double seconds, NpcBrainStep& step) {
        if (path_.empty()) {
            // Its own footsteps, newest first, then the spawn point itself.
            path_.assign(footsteps_.rbegin(), footsteps_.rend());
            path_.push_back(home_);
            footsteps_.clear();
        }
        advance(seconds, config_.run_speed_cm_s * config_.return_speed_factor, 0, step);
        if (path_.empty()) {
            mind_ = NpcMind::Idle;
            at_ = home_;
            yaw_deg_ = home_yaw_deg_;
            halt();
            step.home = true;
            step.moved = true;
        }
    }

    // Along the path at up to `top` cm/s, stopping `short_of` before its last
    // point. Points it reaches are dropped.
    void advance(double seconds, double top, double short_of, NpcBrainStep& step) {
        // Held by a root, a freeze or a stun: it goes nowhere, and one caught
        // at a run stops where it is. Every caller faces its goal before it
        // gets here, so a rooted mob still turns to watch its target, and
        // `chase` still swings at anyone in reach -- a root is not a stun.
        if (held_) {
            if (speed_ > 0) {
                halt();
                step.moved = true;
            }
            return;
        }
        top *= speed_scale_;
        speed_ = std::min(top, speed_ + kAccelerationCm_s2 * seconds);
        double budget = speed_ * seconds;
        NpcPoint direction{};
        while (budget > 0 && !path_.empty()) {
            const auto& next = path_.front();
            const bool last = path_.size() == 1;
            const double gap = npc_distance(at_, next) - (last ? short_of : 0);
            if (gap <= budget) {
                if (gap > 0) move_toward(next, gap, direction);
                budget -= std::max(0.0, gap);
                if (last && short_of > 0) { budget = 0; break; }
                path_.pop_front();
                continue;
            }
            move_toward(next, budget, direction);
            budget = 0;
        }
        const double length = std::sqrt(direction.x * direction.x + direction.y * direction.y +
                                        direction.z * direction.z);
        if (length > 0) {
            // Flat, whatever the ground did. Retail replicates a purely
            // horizontal velocity for a walking creature on every update
            // decoded out of the captures -- climbing or descending, its Z is
            // 0.0, because the height comes from the floor its own movement
            // component found and not from the vector. A replicated vertical
            // velocity pushes the client's proxy off the ground between
            // updates, which is half of what reads as sliding.
            velocity_ = {direction.x / length * speed_, direction.y / length * speed_, 0.0};
            yaw_deg_ = std::atan2(direction.y, direction.x) * 180.0 / 3.14159265358979323846;
            step.moved = true;
        } else if (speed_ > 0) {
            // Arrived, or already as close as it means to get.
            halt();
            step.moved = true;
        }
    }

    // A step toward `to`, no steeper than something could walk.
    //
    // The server has no ground (see the note at the top of this file), so a
    // creature's height is whatever its target's was: a player on a ledge,
    // a rock or a bridge pulls the creature's own origin up to that height
    // as it crosses the gap, and the creature rises through the cliff face
    // instead of going round. Clamping the climb to a walkable grade does
    // not give it a floor, but it turns a vertical rise into a ramp, and it
    // is what makes a wider aggro radius survivable -- the further away a
    // creature starts, the more terrain it has to cross.
    //
    void move_toward(const NpcPoint& to, double distance, NpcPoint& direction) {
        const double total = npc_distance(at_, to);
        if (total <= 0) return;
        const double f = std::min(1.0, distance / total);
        NpcPoint delta{(to.x - at_.x) * f, (to.y - at_.y) * f, (to.z - at_.z) * f};
        const double flat = std::sqrt(delta.x * delta.x + delta.y * delta.y);
        const double climb = kWalkableSlope * flat;
        delta.z = std::clamp(delta.z, -climb, climb);
        at_.x += delta.x; at_.y += delta.y; at_.z += delta.z;
        direction.x += delta.x; direction.y += delta.y; direction.z += delta.z;
    }

    void face(const NpcPoint& toward) {
        yaw_deg_ = std::atan2(toward.y - at_.y, toward.x - at_.x) * 180.0 / 3.14159265358979323846;
    }

    void halt() {
        speed_ = 0;
        velocity_ = {};
    }

public:
    /// What the effects standing on it allow, set before each tick: `held`
    /// by a root, a freeze or a stun, and every speed it moves at scaled by
    /// what its MoveSpeedMult has been moved to -- a snare's -0.25 is three
    /// quarters of a run. Nothing restrains it until this is called.
    void restrain(bool held, double scale) {
        held_ = held;
        speed_scale_ = std::max(0.0, scale);
    }
    bool held() const { return held_; }

private:
    bool held_ = false;
    double speed_scale_ = 1.0;
    const Pather* pather_ = nullptr;   // only during `tick`

    NpcBrainConfig config_{};
    NpcPoint home_{}, at_{}, velocity_{};
    double yaw_deg_ = 0, home_yaw_deg_ = 0, speed_ = 0;
    double quiet_seconds_ = 0;   // chasing without reaching or being hit
    double swing_in_ = 0;        // until its next swing
    NpcMind mind_ = NpcMind::Idle;
    std::string target_;
    std::deque<NpcPoint> path_;
    std::vector<NpcPoint> footsteps_;
};

} // namespace aoc::world
