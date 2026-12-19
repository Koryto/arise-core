#pragma once
// A judge of the newest move of a player's own pawn: does the place it names follow from the place before it at a
// speed a body can have? It returns a Finding; what is done with it (a [Suspect] line, a correction) is MoveJudge's
// (move_judge.h, anticheat_tuning.h movement.enforce).
//
// The clocks are plain seconds the caller passes (wall time of arrival; the client's own move timestamp), so a test
// drives it without a clock. The distance budget refills by the CLIENT's move time between two moves, not the time they
// arrived: a datagram that is held up and then arrives with the ones behind it (bunching after a stall of the connection
// or of the server) carries moves whose client times are as far apart as the walk they describe, so an honest client is
// quiet whatever the arrival does. But the client's time alone is a number the client writes, so what one move may cover
// at once (the step allowance, the budget's ceiling) is bound by the smaller of the two clocks' gaps: a move that claims
// 4.5 s of walking after 33 ms of wall time is a Teleport. The wall clock is also the reference the client's clock is held
// to (Clock). Horizontal speed is judged on x/y only: a fall is vertical and ends in the pawn's own physics; a step
// (Teleport) is judged in 3D.
//
// What a cheat can still take, per cycle of idling: walk * slack * (the wall gap g it idled, at most kMaxIdleCreditS) in one move, plus
// step_cm -- that is 2400 cm/s * g + 1000, spread over the g seconds it took, i.e. no more than the 2x slack the walk is held to anyway.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace aoc::anticheat {

class MoveGate {
public:
    enum class Finding : uint8_t { None, Speed, Teleport, Clock, Flying };

    struct Config {
        double walk_cm_s = 600.0;     // a walk is 450-750 cm/s (docs/game/re/actor-control.md:78); the sprint is not recorded, hence slack
        double slack = 2.0;           // times walk_cm_s is the refill of the distance budget
        double burst_cm = 1500.0;     // the budget's ceiling: what a stall (a lag burst) may catch up in one go
        double step_cm = 1000.0;      // one move farther than this and than the time explains is a jump; = MoveStream::kMaxStepCm
        // OURS, not read from the client: UE's own check (MovementTimeDiscrepancy) is not in docs/protocol notes. The client's move clock may run
        // this much faster than the wall clock before its surplus counts, and the surplus may reach clock_margin_s before it is a finding:
        // with the credit below full, a 1.2x clock is found after (1.5 + 10) / 0.15 = 77 s at most, 1.3x after 46 s, 1.5x after 26 s, 2x after
        // 12 s; an honest one (1.00x, jitter, a stall of up to kClockCreditS) never.
        double clock_ratio = 1.05;
        double clock_margin_s = 1.5;
    };

    /// What the last finding measured, for the line that says it (the detection module's move_report.h): `cm` and `seconds` are the distance and time the finding rests on
    /// (Speed: the horizontal walk since the budget was last full; Teleport: the 3D step and the time that was allowed to explain it; Clock: unused),
    /// `ratio` the client clock's gain over the wall clock (Clock: the window since the surplus last stood at its lowest, with `seconds` its wall
    /// length), `from` and `to` the places the distance runs between (Clock and Flying: `to` is where the pawn is).
    struct Measure {
        double cm = 0, seconds = 0, ratio = 0;
        std::array<double, 3> from{}, to{};
    };

    /// EMovementMode MOVE_Walking / MOVE_Falling / MOVE_Swimming / MOVE_Flying (client type layout).
    static constexpr uint8_t kWalking = 1;
    static constexpr uint8_t kFalling = 3;
    static constexpr uint8_t kSwimming = 4;
    static constexpr uint8_t kFlying = 5;
    /// A client move clock that jumps by more than this between two moves was reset, not run (the client resets it
    /// periodically: MoveStream::kBackwardStepSeconds); the pair is not counted into the clock window.
    static constexpr double kClockResetS = 5.0;
    /// The moves after an anchor are not judged for this long: the first moves after a teleport, a lift or a dismount
    /// start from a place the client had already left.
    static constexpr double kGraceS = 1.0;
    /// The longest gap a pawn is credited with walking across: after a gap of g seconds without a move the budget may hold walk * slack *
    /// min(g, this), not only burst_cm. An honest client that stood still, or lost its packets, for 4 s and then moves the 2400 cm it has
    /// walked is owed all of it; a stall of a minute is owed no more than this.
    static constexpr double kMaxIdleCreditS = 10.0;
    /// OURS. How far BEHIND the wall clock the client's move clock may fall and be owed it back: a stall of the server or of the connection
    /// of up to this followed by the moves it held up (all arriving at once, their client times as they were) is not a fast clock. A gap
    /// of this or more banks the whole credit. A stall of OUR combat loop is not this: the caller feeds the datagrams' arrival times (GameServer::movement_wall).
    /// The price is that a cheater has it too, once, whenever the clock has run level for a while.
    static constexpr double kClockCreditS = kMaxIdleCreditS;

    /// What the finding of the last `feed` measured (meaningless after a `None`).
    const Measure& measured() const { return measured_; }

    /// The place the gate last accepted (or was anchored at), for the caller to compare with where the server believes the pawn is.
    const std::array<double, 3>* anchor() const { return anchored_ ? &last_ : nullptr; }

    /// Accept `location` as where the pawn is, whatever it was before; judging resumes from here after kGraceS.
    void reanchor(const std::array<double, 3>& location, double client_ts, double wall_s) {
        anchored_ = true;
        last_ = location;
        last_ts_ = client_ts;
        last_wall_ = wall_s;
        budget_ = -1;   // refilled to the ceiling by the next judged move
        exempt_until_ = wall_s + kGraceS;
        clock_ts_ = client_ts;
        clock_wall_ = wall_s;
        surplus_ = 0;
        trough_ = 0;
        window_client_ = window_wall_ = 0;
        run_from_ = location;
        run_cm_ = run_s_ = 0;
    }

    /// The move just fed was refused (MoveJudge, `correct`): the pawn is where it was and has the budget it had, and the next move is judged from
    /// there, over the time since. The clock is NOT rolled back -- the client's time and the wall's did pass, once -- so the surplus is not
    /// counted twice and a refused stall-burst does not refuse the moves behind it again.
    void refuse(const MoveGate& before) {
        last_ = before.last_;
        last_ts_ = before.last_ts_;
        last_wall_ = before.last_wall_;
        budget_ = before.budget_;
        run_from_ = before.run_from_;
        run_cm_ = before.run_cm_;
        run_s_ = before.run_s_;
    }

    /// `speed_scale` is the character's live movement multiplier (MoveSpeedMult: a sprint, a buff, a GM's !setspeed) over its base; it
    /// raises the speed the walk is held to and never lowers it (a slow that has just ended must not read as a surplus).
    Finding feed(const Config& config, const std::array<double, 3>& location, uint8_t mode, double client_ts, double wall_s,
                 double speed_scale = 1.0) {
        if (!anchored_) {
            reanchor(location, client_ts, wall_s);
            return Finding::None;
        }
        const double wall_dt = std::max(0.0, wall_s - last_wall_);
        const double client_dt = client_ts - last_ts_;
        const double clock_wall_dt = std::max(0.0, wall_s - clock_wall_);
        const double clock_dt = client_ts - clock_ts_;
        const double dx = location[0] - last_[0], dy = location[1] - last_[1], dz = location[2] - last_[2];
        const double horizontal = std::hypot(dx, dy);
        // Downward gravity in MOVE_Falling (2450 cm/s^2) and steep MOVE_Walking cliff descents routinely exceed
        // horizontal walk*slack; judge downward steps by horizontal distance while upward/horizontal jumps still trip (#1548).
        const double step = ((mode == kFalling || mode == kWalking) && dz < 0.0) ? horizontal : std::hypot(horizontal, dz);
        const std::array<double, 3> from = last_;
        last_ = location;
        last_ts_ = client_ts;
        last_wall_ = wall_s;
        clock_ts_ = client_ts;
        clock_wall_ = wall_s;
        if (budget_ < 0) budget_ = config.burst_cm;
        const bool graced = wall_s < exempt_until_;
        Finding finding = Finding::None;

        if (mode == kFlying && !graced) finding = Finding::Flying;

        // The time the pawn has had to walk: the client's own, when its timestamp runs forward by less than a reset; otherwise (a reset, a
        // backward step) the wall clock, as before the client's time was used. The budget refills by it. What one move may cover AT ONCE is
        // bound by the smaller of that and the wall gap (`real`): the client writes its own time, and a move that claims 4.5 s of walking 33 ms
        // after the last one is a jump, not a walk (the bunched moves of a stall are small steps, each inside step_cm).
        const double dt = client_dt >= 0 && client_dt < kClockResetS ? client_dt : wall_dt;
        const double real = std::min(dt, wall_dt);
        // The distance budget refills at walk * slack per second of that time up to its ceiling; a move spends what it covered. A step the
        // time does not explain is a Teleport and spends nothing (it is where the pawn is now).
        const double rate = config.walk_cm_s * config.slack * std::max(1.0, speed_scale);
        const double allowed = rate * real;
        const double ceiling = std::max(config.burst_cm, rate * std::min(real, kMaxIdleCreditS));
        budget_ = std::min(ceiling, budget_ + rate * dt);
        // What a Speed finding measures: the walk since the budget was last full (a pawn at its pace never drains it, so the window restarts every move).
        if (budget_ >= ceiling) {
            run_from_ = from;
            run_cm_ = run_s_ = 0;
        }
        run_s_ += dt;
        if (step > config.step_cm + allowed) {
            if (!graced && finding == Finding::None) {
                finding = Finding::Teleport;
                measured_ = {step, real, 0, from, location};
            }
            run_from_ = location;   // it is where the pawn is now
            run_cm_ = run_s_ = 0;
        } else {
            run_cm_ += horizontal;
            budget_ -= horizontal;
            if (budget_ < 0) {
                if (!graced && finding == Finding::None) {
                    finding = Finding::Speed;
                    measured_ = {run_cm_, run_s_, 0, run_from_, location};
                }
                budget_ = 0;   // one finding per overdraft, not one per move for the rest of the walk
                run_from_ = location;
                run_cm_ = run_s_ = 0;
            }
        }
        if (finding == Finding::Flying) measured_ = {0, 0, 0, from, location};

        // The client's move clock against the wall clock, summed: how far ahead of clock_ratio times the wall clock it has got. A client that
        // runs its clock fast moves fast in server time and passes the judge above; the surplus of its clock is what shows it. Credit up to
        // kClockCreditS is kept for the moves a stall held up. Kept apart from the position's reference (clock_ts_, clock_wall_), so that a
        // refused move (`refuse`) leaves it counted once.
        if (clock_dt > 0 && clock_dt < kClockResetS) {
            if (clock_wall_dt >= kMaxIdleCreditS) surplus_ = -kClockCreditS;
            else surplus_ = std::max(-kClockCreditS, surplus_ + clock_dt - config.clock_ratio * clock_wall_dt);
            // What a Clock finding measures: the client's clock over the wall's since the surplus last stood at its lowest (the gain that built it).
            if (surplus_ <= trough_) {
                trough_ = surplus_;
                window_client_ = window_wall_ = 0;
            } else {
                window_client_ += clock_dt;
                window_wall_ += clock_wall_dt;
            }
            if (surplus_ > config.clock_margin_s) {
                if (!graced && finding == Finding::None) {
                    finding = Finding::Clock;
                    measured_ = {0, window_wall_, window_client_ / std::max(window_wall_, 1e-3), from, location};
                }
                surplus_ = 0;   // one finding per overshoot, like the budget
                trough_ = 0;
                window_client_ = window_wall_ = 0;
            }
        }
        return finding;
    }

private:
    bool anchored_ = false;
    std::array<double, 3> last_{};
    double last_ts_ = 0;
    double last_wall_ = 0;
    double budget_ = -1;
    double exempt_until_ = 0;
    double clock_ts_ = 0, clock_wall_ = 0;   // the clock's own reference: the last move fed, refused or not
    Measure measured_;
    std::array<double, 3> run_from_{};   // where the budget was last full: the start of the walk a Speed finding measures
    double run_cm_ = 0, run_s_ = 0;      // the horizontal distance and client time since then
    double trough_ = 0;                  // the lowest surplus_ since the anchor or the last Clock finding; window_* sum the clock gap since then
    double window_client_ = 0, window_wall_ = 0;
    double surplus_ = 0;   // the client's clock minus clock_ratio times the wall clock, since the anchor (floored at -kClockCreditS)
};

/// OURS. The combat loop is late when its drains are this far apart (a normal pass is kCombatTick, 16 ms; the stall of 2026-11-17 was 22 s). Well above any
/// pass that is merely slow, well below a stall that fills the inbound queue (about 1.2 s of the live rate, then the newest datagrams are dropped).
inline constexpr double kLateLoopS = 2.0;

/// Whether the datagrams the inbound queue dropped hid a path the gates cannot judge: only when OUR loop was late (`loop_gap_s`, the time between two
/// drains). Then the pawn may have walked the whole gap and every gate is anchored again at its next move (GameServer::drain_inbound_until). Drops with an
/// on-time loop are a client flooding the socket, and a gate anchored again by that would be a free teleport for the flooder: they hide nothing. (Nothing before
/// the queue limits one connection's datagrams: the per-connection budgets -- rpc_per_s, chat -- run once a datagram is handled; the queue's caps are global.)
inline bool drops_hide_a_path(bool dropped, double loop_gap_s) { return dropped && loop_gap_s > kLateLoopS; }

}  // namespace aoc::anticheat
