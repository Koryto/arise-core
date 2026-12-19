#pragma once
// A fall, followed from the owner's own moves the way retail's server follows it from its movement component
// (docs/fall-damage.md). Header-only and std-only, beside MoveStream, so a test drives it with no server.
//
// Retail prices a fall in ABaseCharacter's own tick (protocol-ref in game client CL439850): every
// tick in MOVE_Falling it keeps the movement component's Velocity as FallingVelocity; the first such tick with
// Vz < 0 starts the fall at the root's Z (the apex of a jump, the edge of a walk-off); every tick with
// |Vz| >= the physics volume's TerminalVelocity adds its DeltaTime to TimeAtTerminal. A tick in MOVE_Swimming (4) or
// MOVE_Flying (5) drops the fall with nothing dealt -- a jump into water is free. Any other mode is the landing:
// ApplyFallDamage(|FallStartZ - Z|) (protocol-ref), which evaluates GameStatProfile's FallDamageFormula with the
// distance, FallingVelocity and TimeAtTerminal as its context (world/fall_damage.h).
//
// This server has no movement component: it has the client's ServerMovePacked moves, which carry the client's own
// position, timestamp and movement mode. So the tick's three numbers are rebuilt from neighbouring moves:
//   - the start: the first falling move lower than the move before it; the higher of the two is the start (a jump's
//     apex lies within half a move's drop of its highest sample). At a walk-off the walk's last move is the start,
//     but never more than one move's free-fall drop above the first falling move (a walk down a slope to the edge).
//   - the impact velocity: retail's FallingVelocity is the movement component's velocity on the LAST tick that was
//     still in MOVE_Falling -- the tick writes +0x1380/+0x1390 only in its falling branch (protocol-ref, protocol-ref)
//     and the landing branch (protocol-ref-protocol-ref) prices what it holds, so the body's speed in the last stretch
//     to the ground is never read. Here that is the velocity at the last falling move: the last falling pair's mean
//     (the velocity at its middle) carried to its end under the acceleration the pairs measured (2450 cm/s^2 when
//     they measured none), never past terminal velocity. Retail's own tick comes no later than that move (a server
//     tick may see an earlier one), so this is the most retail reads. A 20 m walk-off sampled every 60 ms reads
//     30.9 m/s here, a speed check of 19.4 m (31.5 % of MaxHealth), where the speed at the ground itself, 31.3 m/s,
//     would be the full 20 m (33.3 %).
//   - the time at terminal: a pair whose mean speed is within kTerminalTolerance of terminal counts whole; the pair
//     that reaches terminal counts the part after it reached it (under constant acceleration a, a pair of length dt
//     whose mean is v reached terminal TV after sqrt(2 dt (TV - v) / a)); the landing pair adds the time to the
//     ground at terminal speed when the last pair was at it.
// The formula takes the smaller of the measured height and the one the impact speed implies, so an under-read speed
// or terminal time can only lower the damage; the speed is read no later than retail's own tick reads it.
//
// The caller resets it wherever something other than the character's own fall moved the pawn (a teleport, a
// placement, a ride, a death: game_server_receive.inl `feed_fall`), and the tracker resets itself on a step no body
// falls (over kMaxStepCm faster than kMaxSpeedCmS) or a gap over kMaxGapSeconds.
#include "protocol/wire/packed_character_move.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>

namespace aoc::players {

/// One fall that ended on a floor: what ApplyFallDamage is called with and what its expression context carries.
struct FallLanding {
    /// |start - end|, cm: ApplyFallDamage's distance, the context's FallDistanceAmount (28), GetFallDistance().
    double distance_cm = 0;
    /// The velocity at impact, cm/s, Z negative falling: the context's FallingVelocity (29), GetFallVelocity().
    std::array<double, 3> velocity_cm_s{};
    /// Seconds spent at terminal velocity: FallTimeAtTerminalVelocity (30), GetFallTimeAtTerminalVelocity().
    double terminal_seconds = 0;
    /// Where the fall began and where it ended, cm.
    double start_z = 0, end_z = 0;
};

class FallTracker {
public:
    /// [/Script/Engine.PhysicsSettings] DefaultTerminalVelocity=4000 (AOC/Config/DefaultEngine.ini:631-633): the
    /// default physics volume's TerminalVelocity, which the fall tick compares |Vz| against. Every world is assumed
    /// to keep the default volume (docs/fall-damage.md, A2).
    static constexpr double kTerminalVelocityCmS = 4000.0;
    /// DefaultGravityZ=-980 (DefaultEngine.ini) times the pawn's gravity scale 2.5 (APOC_PAWN_GRAVITY_SCALE,
    /// GameConstants[11]; the FallDamage equation's own "9.8 * 2.5"): what a fall accelerates at before the pairs
    /// have measured it.
    static constexpr double kGravityCmS2 = 980.0 * 2.5;
    /// How close to terminal velocity a pair's mean speed must come to count as at terminal. Ours: a speed derived
    /// from two rounded positions and two float timestamps jitters around the client's exact clamp, and a terminal
    /// second missed is the costliest error there is -- it caps the formula's speed check at 32.65 m (75.5 %).
    static constexpr double kTerminalTolerance = 0.02;
    /// A step longer than this between two moves, at a speed over kMaxSpeedCmS, is no fall: a teleport, a Blink, a
    /// placement the caller did not name. MoveStream::kMaxStepCm, the client's NoSmoothUpdateDistance.
    static constexpr double kMaxStepCm = 1000.0;
    /// MoveStream::kMaxSpeedCmS: the fastest a body is taken to move, cm/s. A fall's own speed is at most 4000.
    static constexpr double kMaxSpeedCmS = 5000.0;
    /// Two moves further apart than this are not one fall: the client stalled. Ours; a falling client sends a move
    /// every 41-97 ms (MoveStream).
    static constexpr double kMaxGapSeconds = 1.0;
    /// MoveStream::kMinSpanSeconds: a shorter gap between two moves gives no rate (a duplicate, or the client's
    /// periodic reset of its move clock, which runs the timestamp backwards).
    static constexpr double kMinSpanSeconds = 0.008;
    /// The most acceleration a measurement is believed at, cm/s^2: four times the pawn's gravity. Ours, a bound on
    /// noise; the formula itself assumes 2450.
    static constexpr double kMaxAccelerationCmS2 = 4.0 * kGravityCmS2;

    /// One of the owner's own moves, in order. A landing comes back once, on the move that ends the fall.
    std::optional<FallLanding> observe(const aoc::wire::PackedCharacterMove& move) {
        float stamp = 0;
        std::memcpy(&stamp, &move.timestamp_bits, sizeof(stamp));
        const double t = stamp;
        const auto& at = move.location;
        const Phase phase = phase_of(move.movement_mode);
        std::optional<FallLanding> landing;
        if (has_last_) {
            const double dt = t - last_t_;
            const double dx = at[0] - last_[0], dy = at[1] - last_[1], dz = at[2] - last_[2];
            const double step = std::sqrt(dx * dx + dy * dy + dz * dz);
            const bool leapt = step > kMaxStepCm && (dt < kMinSpanSeconds || step / dt > kMaxSpeedCmS);
            if (leapt || dt > kMaxGapSeconds) reset();
        }
        if (has_last_) {
            const double dt = t - last_t_;
            const bool timed = dt >= kMinSpanSeconds;
            switch (phase) {
            case Phase::Fall:
                if (!falling_ && at[2] < last_[2]) {
                    // Retail's first falling tick with Vz < 0.
                    falling_ = true;
                    start_z_ = last_[2];
                    if (!last_falling_) start_z_ = timed ? std::min(last_[2], at[2] + 0.5 * kGravityCmS2 * dt * dt)
                                                         : at[2];
                }
                if (last_falling_) fell(at, dt, timed);
                break;
            case Phase::Drop:
                end_spell();
                break;
            case Phase::Land:
                if (falling_) landing = land(at, dt, timed);
                end_spell();
                break;
            }
        }
        last_ = at;
        last_t_ = t;
        last_falling_ = phase == Phase::Fall;
        has_last_ = true;
        return landing;
    }

    /// Forgets everything, the last move too: the next move starts afresh. For whatever put the pawn somewhere.
    void reset() {
        end_spell();
        has_last_ = false;
        last_falling_ = false;
    }

    /// A fall is under way (it has begun to descend and not landed).
    bool falling() const { return falling_; }
    /// Where it began, cm; meaningful while `falling()`.
    double start_z() const { return start_z_; }

private:
    enum class Phase { Fall, Drop, Land };
    /// The packed movement mode (UE's PackNetworkMovementMode, as world/contender_ground.h reads it): below 16 the
    /// mode is the low three bits; 16 and over is a custom mode. MOVE_Falling (3) falls. MOVE_Swimming (4) and
    /// MOVE_Flying (5) end a fall with nothing, as retail's tick does. MOVE_None (0) does too, which is ours: only a
    /// server placement puts a client there (net/character/player_teleport.h), and retail would land it. Walking,
    /// NavWalking and every custom mode land.
    static Phase phase_of(uint8_t packed) {
        if (packed >= 16) return Phase::Land;
        switch (packed & 7) {
        case 3: return Phase::Fall;
        case 0: case 4: case 5: return Phase::Drop;
        default: return Phase::Land;
        }
    }

    double acceleration() const { return has_acceleration_ ? acceleration_ : kGravityCmS2; }
    double terminal_floor() const { return kTerminalVelocityCmS * (1.0 - kTerminalTolerance); }

    /// A pair of falling moves: its mean velocity, the acceleration since the pair before it, and its time at
    /// terminal once the fall has begun.
    void fell(const std::array<double, 3>& at, double dt, bool timed) {
        if (!timed) {
            // No rate across it. At terminal the distance is the time; anything else is lost, which errs low.
            if (falling_ && last_terminal_) terminal_s_ += std::abs(at[2] - last_[2]) / kTerminalVelocityCmS;
            adjacent_ = false;
            return;
        }
        const double down = (last_[2] - at[2]) / dt;   // cm/s, positive falling
        if (falling_) {
            double at_terminal = 0;
            if (down >= terminal_floor()) {
                at_terminal = dt;
            } else if (const double a = acceleration(); a > 0 && down < kTerminalVelocityCmS) {
                const double reached = std::sqrt(2.0 * dt * (kTerminalVelocityCmS - down) / a);
                if (reached < dt) at_terminal = dt - reached;
            }
            terminal_s_ += at_terminal;
            last_terminal_ = at_terminal > 0;
        }
        if (has_sample_ && adjacent_ && sample_down_ < terminal_floor() && down < terminal_floor()) {
            const double a = (down - sample_down_) / ((dt + sample_dt_) / 2.0);
            if (a >= 0 && a <= kMaxAccelerationCmS2) {
                acceleration_ = a;
                has_acceleration_ = true;
            }
        }
        sample_down_ = down;
        sample_dt_ = dt;
        sample_xy_ = {(at[0] - last_[0]) / dt, (at[1] - last_[1]) / dt};
        has_sample_ = true;
        adjacent_ = true;
    }

    FallLanding land(const std::array<double, 3>& at, double dt, bool timed) {
        FallLanding out;
        out.start_z = start_z_;
        out.end_z = at[2];
        out.distance_cm = std::abs(start_z_ - at[2]);
        // FallingVelocity: the velocity at the last falling move, the last tick retail's fall tick saw in MOVE_Falling;
        // the stretch from there to the ground is not read (the landing branch prices what the tick held).
        double down;
        if (has_sample_ && sample_down_ >= terminal_floor()) {
            down = kTerminalVelocityCmS;
        } else if (has_sample_) {
            // The last pair's mean is its middle's; its end is half a pair later.
            down = sample_down_ + acceleration() * sample_dt_ / 2.0;
        } else {
            // No pair of falling moves to measure (one falling move, then the ground): a body let go at the start,
            // as far down as that one move.
            down = std::sqrt(2.0 * kGravityCmS2 * std::max(0.0, start_z_ - last_[2]));
        }
        down = std::min(down, kTerminalVelocityCmS);
        out.velocity_cm_s = {has_sample_ ? sample_xy_[0] : 0.0, has_sample_ ? sample_xy_[1] : 0.0, -down};
        if (last_terminal_) {
            // Retail adds the landing tick's DeltaTime when the last falling tick was at terminal; the time this
            // pair spent falling at terminal speed is that much here.
            double to_ground = std::max(0.0, last_[2] - at[2]) / kTerminalVelocityCmS;
            if (timed) to_ground = std::min(to_ground, dt);
            terminal_s_ += to_ground;
        }
        out.terminal_seconds = terminal_s_;
        return out;
    }

    /// The airborne spell is over (landed, dropped or reset): the next fall measures afresh.
    void end_spell() {
        falling_ = false;
        start_z_ = 0;
        terminal_s_ = 0;
        last_terminal_ = false;
        has_sample_ = false;
        adjacent_ = false;
        has_acceleration_ = false;
    }

    // The newest move.
    bool has_last_ = false;
    bool last_falling_ = false;
    double last_t_ = 0;
    std::array<double, 3> last_{};
    // The fall: begun, from where, its time at terminal so far, and whether the last pair was at terminal.
    bool falling_ = false;
    double start_z_ = 0;
    double terminal_s_ = 0;
    bool last_terminal_ = false;
    // The newest pair of falling moves: its mean downward speed, length and horizontal velocity; `adjacent_` while
    // the pair before the next one is this one (no unusable timestamp between).
    bool has_sample_ = false;
    bool adjacent_ = false;
    double sample_down_ = 0, sample_dt_ = 0;
    std::array<double, 2> sample_xy_{};
    // The fall's acceleration as the pairs measured it.
    bool has_acceleration_ = false;
    double acceleration_ = 0;
};

}  // namespace aoc::players
