#pragma once
// What one connection does with the findings of its MoveGate (move_gate.h): the mode each signal is held at, the correction a
// finding is answered with, and the episode a run of findings is said as.
//
// Pure -- the caller passes the clocks and the character's terms, a test drives it without a server. Where it is applied: the walk
// (game_server_receive.inl, judge_movement) and the rides (the detection module's on_ride, module.h); docs/anticheat.md entry 8.
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

#include "features/anticheat/data/move_gate.h"

namespace aoc::anticheat {

/// What the server does with a finding of one signal (config/anticheat.json movement.enforce). All of it is OURS: no capture shows what retail
/// does about a client that moves wrongly, so the default is `log` and the owner flips a signal live once the lines show it is a cheat.
///   off      not counted, not said, not answered.
///   log      counted and said ([Suspect] movement), nothing else changes.
///   correct  counted and said, and the offending move is not followed: it is answered with a correction at the place the gate last accepted
///            (the walk: into MOVE_Falling; a mount: back to where it stood, on its own channel). Nobody is kicked. How far over its limit a
///            Speed or Teleport finding must be to be corrected is the caller's `correct_ratio` (MoveJudge::feed).
enum class MoveMode : uint8_t { off, log, correct };

struct MoveEnforce {
    MoveMode speed = MoveMode::log;
    MoveMode teleport = MoveMode::log;
    MoveMode clock = MoveMode::log;
    MoveMode flying = MoveMode::log;

    MoveMode of(MoveGate::Finding finding) const {
        switch (finding) {
            case MoveGate::Finding::Speed: return speed;
            case MoveGate::Finding::Teleport: return teleport;
            case MoveGate::Finding::Clock: return clock;
            case MoveGate::Finding::Flying: return flying;
            case MoveGate::Finding::None: break;
        }
        return MoveMode::log;
    }
};

/// What the character's own state says about judging its next move, as the server reads it (not the client): `exempt` when the move is not
/// the pawn's own walking (a GM's no-clip or speed, an ability that moves the pawn), `speed_scale` the live MoveSpeedMult over its base.
struct MoveTerms {
    bool exempt = false;
    double speed_scale = 1.0;
};

class MoveJudge {
public:
    using Finding = MoveGate::Finding;

    /// What the detection module's report says of it, and when, is the module's (module.h `on_move`, `on_ride`): the core answers and counts nothing.
    struct Verdict {
        Finding finding = Finding::None;
        MoveMode mode = MoveMode::log;              ///< with a finding: what its signal is answered with
        MoveGate::Measure measured;                 ///< with a finding: what it measured
        std::optional<std::array<double, 3>> correct_at;   ///< with `correct`: answer the move with a correction here, follow nothing
    };

    const std::array<double, 3>* anchor() const { return gate_.anchor(); }
    void reanchor(const std::array<double, 3>& location, double client_ts, double wall_s) {
        gate_.reanchor(location, client_ts, wall_s);
        refusing_ = false;
    }

    /// `correct_ratio`: a `correct` Speed or Teleport finding is corrected only when it measured more than `correct_ratio` times the gate's refill rate
    /// (walk_cm_s x slack x MoveSpeedMult, MoveGate::feed; a Teleport's step over the time that was allowed to explain it), and held at `log` below it;
    /// the other signals are corrected as set. Up to 1.0 every finding is corrected unmeasured (the walk, as before the ratio); 0 or less corrects
    /// nothing of its own (a carrier whose moves are answered elsewhere).
    /// While a refusal runs -- from a refused move until a move fed with a ratio above 0 is accepted -- a Teleport finding is refused too, whatever the
    /// ratio and its signal's mode short of `off`: once the gate stands at the old place, the moves already in flight (and a hacked client's next ones)
    /// are far from it and read as a Teleport, which would otherwise let the hacked place through every few moves. A move fed with ratio 0 neither
    /// accepts such a Teleport nor ends the refusal. A pawn never refused is not touched.
    Verdict feed(const MoveGate::Config& config, const MoveEnforce& enforce, const std::array<double, 3>& location, uint8_t mode,
                 double client_ts, double wall_s, double speed_scale, double correct_ratio) {
        const MoveGate before = gate_;
        Verdict verdict;
        verdict.finding = gate_.feed(config, location, mode, client_ts, wall_s, speed_scale);
        verdict.measured = gate_.measured();
        const bool refusing = refusing_;
        if (correct_ratio > 0.0) refusing_ = false;   // accepted unless refused below
        if (verdict.finding == Finding::None) return verdict;
        verdict.mode = enforce.of(verdict.finding);
        if (verdict.mode == MoveMode::off) return verdict;   // judged and forgotten: the gate moved on as it does under `log`
        if (refusing && verdict.finding == Finding::Teleport) verdict.mode = MoveMode::correct;
        else if (verdict.mode == MoveMode::correct && !over(config, verdict, speed_scale, correct_ratio)) verdict.mode = MoveMode::log;
        if (verdict.mode == MoveMode::correct) {
            verdict.correct_at = *before.anchor();
            gate_.refuse(before);   // the move is refused: the pawn stands where it stood, so the next move is judged against the place accepted
            refusing_ = true;
        }
        return verdict;
    }

private:
    static bool over(const MoveGate::Config& config, const Verdict& verdict, double speed_scale, double correct_ratio) {
        if (correct_ratio <= 0.0) return false;
        if (correct_ratio <= 1.0 || (verdict.finding != Finding::Speed && verdict.finding != Finding::Teleport)) return true;
        const double rate = config.walk_cm_s * config.slack * std::max(1.0, speed_scale);   // MoveGate::feed's refill
        return verdict.measured.cm > correct_ratio * rate * verdict.measured.seconds;     // no time at all is over any rate
    }

    MoveGate gate_;
    bool refusing_ = false;   // the last move fed was refused
};

}  // namespace aoc::anticheat
