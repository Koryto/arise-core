// The movement judge (features/anticheat/data/move_gate.h), driven with hand-made clocks: what it finds and, as important,
// what it leaves alone.
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "features/anticheat/data/move_gate.h"

namespace {

using aoc::anticheat::MoveGate;
using Finding = MoveGate::Finding;

void check(bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "test_move_gate: FAILED: " << what << "\n";
    std::exit(1);
}

// A pawn walking along x at `speed` cm/s of the client's time (= wall time at clock 1), a move every `dt` s, the client's clock running
// `clock` times as fast as the wall clock.
struct Walker {
    MoveGate gate;
    MoveGate::Config config;
    double x = 0, wall = 100, client = 5000;
    uint8_t mode = 1;
    Walker() { gate.reanchor({0, 0, 0}, client, wall); }
    Finding step(double speed, double dt, double clock = 1.0) {
        wall += dt;
        client += dt * clock;
        x += speed * dt;
        return gate.feed(config, {x, 0, 0}, mode, client, wall);
    }
    // Runs `seconds` of moves and returns the strongest finding seen (the first not None).
    Finding run(double seconds, double speed, double clock = 1.0, double dt = 0.1) {
        Finding first = Finding::None;
        for (double t = 0; t < seconds; t += dt) {
            const auto f = step(speed, dt, clock);
            if (first == Finding::None) first = f;
        }
        return first;
    }
};

void test_findings() {
    {
        Walker w;
        w.run(2.0, 600);   // past the grace window
        check(w.run(10.0, 1800) == Finding::Speed, "3x walk speed, sustained, is Speed");
    }
    {
        Walker w;
        w.run(2.0, 600);
        const auto f = w.gate.feed(w.config, {w.x + 1500, 0, 0}, 1, w.client + 0.1, w.wall + 0.1);
        check(f == Finding::Teleport, "one 1500 cm step in 0.1 s is Teleport");
    }
    {
        Walker w;
        w.run(2.0, 600);
        const auto f = w.run(25.0, 600, 1.3);
        check(f == Finding::Clock, "a client clock at 1.3x for two windows is Clock");
    }
    {
        Walker w;
        w.run(2.0, 600);
        w.mode = MoveGate::kFlying;
        check(w.step(600, 0.1) == Finding::Flying, "movement mode 5 on foot is Flying");
    }
}

// A rider's gate (ClientState's ConnectionGuard::vehicle) is the same judge with the carrier's speed as `walk_cm_s`: a boosted wagon is 501 cm/s
// (BasicCaravan::boosted().move_speed, docs/caravans.md:769).
void test_wagon_config() {
    {
        Walker w;
        w.config.walk_cm_s = 501;
        w.run(2.0, 501);
        check(w.run(30.0, 501 * 2) == Finding::None, "a wagon at twice its boosted speed, the walk's slack, is quiet");
    }
    {
        Walker w;
        w.config.walk_cm_s = 501;
        w.run(2.0, 501);
        check(w.run(10.0, 501 * 3) == Finding::Speed, "a wagon at three times its boosted speed, sustained, is Speed");
    }
}

void test_leaves_alone() {
    {
        Walker w;
        check(w.run(60.0, 600) == Finding::None, "a 600 cm/s walk for a minute");
    }
    {
        Walker w;
        w.run(2.0, 600);
        w.wall += 2.0;
        w.client += 2.0;
        w.x += 1200;
        const auto stall = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall);
        check(stall == Finding::None, "a stall of 2 s and then the 1200 cm it owes");
        check(w.run(2.0, 600) == Finding::None, "and the walk goes on");
    }
    {
        Walker w;
        w.run(2.0, 600);
        w.gate.reanchor({50000, 0, 0}, w.client, w.wall);
        w.x = 50000;
        check(w.run(5.0, 600) == Finding::None, "a re-anchored pawn walks on from its new place");
    }
    {
        Walker w;
        w.run(2.0, 600);
        w.gate.reanchor({0, 0, 0}, w.client, w.wall);
        w.x = 0;
        check(w.step(5000, 0.1) == Finding::None, "nothing is judged inside the grace window after an anchor");
    }
    {
        Walker w;
        w.run(2.0, 600);
        w.wall += 0.1;
        check(w.gate.feed(w.config, {w.x, 0, 0}, 1, 3.0, w.wall) == Finding::None, "a client timestamp that resets backwards");
        w.client = 3.0;
        check(w.run(30.0, 600) == Finding::None, "and a walk after the reset, its clock counted from there");
    }
    {
        Walker w;
        w.run(2.0, 600);
        check(w.run(10.0, 0) == Finding::None, "standing still");
    }
    {   // An honest gap: the pawn stood for 4 s (or its packets were lost), then the one move that carries the 2400 cm it walked meanwhile.
        Walker w;
        w.run(2.0, 600);
        w.wall += 4.0;
        w.client += 4.0;
        w.x += 2400;
        check(w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall) == Finding::None, "a 4 s gap and the 2400 cm walked across it");
        check(w.run(3.0, 600) == Finding::None, "and the walk goes on");
        // A gap is credited up to MoveGate::kMaxIdleCreditS and no further: 25 s later, the same distance as a jump is not owed.
        w.wall += 25.0;
        w.client += 25.0;
        w.x += 3.0 * 1200 * MoveGate::kMaxIdleCreditS;   // three times what ten seconds at the allowed speed buy
        const auto f = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall);
        check(f == Finding::Speed || f == Finding::Teleport, "a minute's walk owed after a long gap is not credited in full");
    }
    {   // A leap while an ability is in flight: the server re-anchors every move of it (judge_movement, receive.inl), so the far landing is a
        // new place and not a step, and the walk after it is judged from there.
        Walker w;
        w.run(2.0, 600);
        for (int i = 0; i < 5; ++i) {
            w.wall += 0.1;
            w.client += 0.1;
            w.x += 400;   // 4000 cm/s: a lunge
            w.gate.reanchor({w.x, 0, 0}, w.client, w.wall);
        }
        check(w.run(5.0, 600) == Finding::None, "the walk after a leap is judged from where the leap ended");
    }
    {   // A steep downhill fall (MOVE_Falling, dz < 0): vertical speed under gravity exceeds horizontal walk*slack
        // and must not false-trip Teleport, while an upward jump or horizontal teleport in MOVE_Falling still does.
        Walker w;
        w.run(2.0, 600);
        w.wall += 0.3;
        w.client += 0.3;
        w.x += 180;
        const auto fall = w.gate.feed(w.config, {w.x, 0, -2200}, MoveGate::kFalling, w.client, w.wall);
        check(fall == Finding::None, "falling 22 m down a steep hill in 0.3 s is not Teleport");
        w.wall += 0.1;
        w.client += 0.1;
        const auto up_tp = w.gate.feed(w.config, {w.x, 0, 500}, MoveGate::kFalling, w.client, w.wall);
        check(up_tp == Finding::Teleport, "teleporting 27 m upward in MOVE_Falling is still Teleport");
    }
    {   // #1550: steep downhill MOVE_Walking (sliding/stepping down a cliff) also has dz < 0 and must not
        // false-trip Teleport (which previously snapped the pawn back into MOVE_Falling and killed it),
        // while upward MOVE_Walking teleport still trips Teleport.
        Walker w;
        w.run(2.0, 600);
        w.wall += 0.3;
        w.client += 0.3;
        w.x += 180;
        const auto down_walk = w.gate.feed(w.config, {w.x, 0, -2200}, 1, w.client, w.wall);
        check(down_walk == Finding::None, "steep downhill MOVE_Walking (dz < 0) is not Teleport (#1550)");
        w.wall += 0.1;
        w.client += 0.1;
        const auto up_walk = w.gate.feed(w.config, {w.x, 0, 500}, 1, w.client, w.wall);
        check(up_walk == Finding::Teleport, "upward 27 m MOVE_Walking step is still Teleport (#1550)");
    }
}


// The judge goes by the client's move time, not by when the moves arrived (move_gate.h): an honest client is quiet whatever the arrival does.
void test_client_time() {
    {   // Packet bunching: three seconds of walking arrive in one instant after three seconds of nothing, the moves in order and their client
        // times as they were.
        Walker w;
        w.run(2.0, 600);
        w.wall += 3.0;
        Finding first = Finding::None;
        for (int i = 0; i < 100; ++i) {
            w.client += 0.03;
            w.x += 18;   // 600 cm/s of client time
            const auto f = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall);
            if (first == Finding::None) first = f;
        }
        check(first == Finding::None, "100 moves, 3 s of walking, all arriving in the same instant");
        check(w.run(5.0, 600) == Finding::None, "and the walk goes on");
    }
    {   // A stall of 4 s on the server or the connection, then the moves it held up, at once.
        Walker w;
        w.run(2.0, 600);
        w.wall += 4.0;
        Finding first = Finding::None;
        for (int i = 0; i < 133; ++i) {
            w.client += 0.03;
            w.x += 18;
            const auto f = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall);
            if (first == Finding::None) first = f;
        }
        check(first == Finding::None, "a 4 s stall and the 4 s of moves it held up: no Speed, no Teleport, no Clock");
        check(w.run(20.0, 600) == Finding::None, "and the walk goes on");
    }
    {   // The same walk at 2x the slack, bunched, is still found: the speed is in the client's own time.
        Walker w;
        w.run(2.0, 600);
        w.wall += 9.0;
        Finding first = Finding::None;
        for (int i = 0; i < 300; ++i) {
            w.client += 0.03;
            w.x += 3 * 18 * 2;   // 3600 cm/s of client time, three times the allowed 1200
            const auto f = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall);
            if (first == Finding::None) first = f;
        }
        check(first == Finding::Speed, "3x the allowed speed in the client's time is Speed however the moves arrive");
    }
    {   // Moves that claim no time pass for nothing: a step with the same timestamp has no budget to spend it from.
        Walker w;
        w.run(2.0, 600);
        w.wall += 0.1;
        const auto f = w.gate.feed(w.config, {w.x + 1500, 0, 0}, 1, w.client, w.wall);
        check(f == Finding::Teleport, "1500 cm in no client time is Teleport");
    }
    {   // The live multiplier raises the allowed speed, and only raises it.
        Walker w;
        w.run(2.0, 600);
        Finding first = Finding::None;
        for (int i = 0; i < 100; ++i) {
            w.wall += 0.1;
            w.client += 0.1;
            w.x += 360;   // 3600 cm/s
            const auto f = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall, 4.0);
            if (first == Finding::None) first = f;
        }
        check(first == Finding::None, "3600 cm/s at a MoveSpeedMult of 4");
        check(w.run(10.0, 3600) == Finding::Speed, "and the same speed with the multiplier gone is Speed");
    }
    {   // A multiplier below 1 (a snare that has just ended) does not tighten the judge: 1100 cm/s is inside the allowed 1200, and a 0.5
        // multiplier applied as it stands would hold the walk to 600.
        Walker w;
        w.run(2.0, 600);
        Finding first = Finding::None;
        for (int i = 0; i < 100; ++i) {
            w.wall += 0.1;
            w.client += 0.1;
            w.x += 110;
            const auto f = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall, 0.5);
            if (first == Finding::None) first = f;
        }
        check(first == Finding::None, "1100 cm/s at a MoveSpeedMult of 0.5 is held to the base speed, not to half of it");
    }
}

// Bank, then blink: the client writes its own time, so a move that claims a long walk after a short wall gap is a jump.
// (Review of the first version of the client-time judge: stand 4.5 s, send a same-place move 0.01 s on, then 33 ms later a 5300 cm
// move that claims 4.49 s -- ten cycles moved 530 m with no finding.)
void test_blink() {
    Walker w;
    w.run(3.0, 600);
    int flagged = 0;
    for (int cycle = 0; cycle < 10; ++cycle) {
        w.wall += 4.5;
        w.client += 0.01;
        check(w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall) == Finding::None, "the idle move that banks");
        w.wall += 0.033;
        w.client += 4.49;
        w.x += 5300;
        flagged += w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall) != Finding::None;
    }
    check(flagged == 10, "every one of ten bank-then-blink cycles (5300 cm in 33 ms of wall time) is flagged");
    {   // And what remains: the same 5300 cm sent as the first move after an honest 4.5 s gap is the walk that gap buys at the walk's slack
        // (4.5 s x 1200 cm/s = 5400 cm) -- the bound the document names.
        Walker honest;
        honest.run(3.0, 600);
        honest.wall += 4.5;
        honest.client += 4.5;
        honest.x += 5300;
        check(honest.gate.feed(honest.config, {honest.x, 0, 0}, 1, honest.client, honest.wall) == Finding::None,
              "5300 cm after a real 4.5 s gap is within what the gap buys");
    }
}

// A stall of the server or the connection, then the moves it held up all at once: quiet under log, and under `correct` no loop of corrections.
void test_stall() {
    for (const double stall : {6.0, 10.0}) {
        Walker w;
        w.run(30.0, 600);   // long enough for an honest client's surplus to sit at the floor
        w.wall += stall;
        Finding first = Finding::None;
        const int moves = static_cast<int>(stall / 0.03);
        for (int i = 0; i < moves; ++i) {
            w.client += 0.03;
            w.x += 18;
            const auto f = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall);
            if (first == Finding::None) first = f;
        }
        check(first == Finding::None, "a " + std::to_string(stall) + " s stall and the moves it held up: no finding of any kind");
        check(w.run(30.0, 600) == Finding::None, "and the walk goes on");
    }
}

// The prod incident of 2026-11-17 09:54-09:56 UTC: the combat loop was blocked 22 s, and the moves it held up were handled all at once. The gate is fed
// the time each datagram ARRIVED (InboundDatagram::received, GameServer::movement_wall), so the moves keep the times they were sent at and the
// stall is invisible; a clock that runs fast is still found after it.
void test_server_stall() {
    for (const double clock : {1.0, 1.3}) {
        Walker w;
        w.run(30.0, 600);   // an honest surplus at its floor
        // 22 s of moves every 0.03 s, received as they come (wall advances with them) and handled at the end.
        Finding during = Finding::None;
        for (int i = 0; i < 733; ++i) {
            const auto f = w.step(600, 0.03, 1.0);
            if (during == Finding::None) during = f;
        }
        check(during == Finding::None, "a 22 s stall of the server, the held-up moves stamped at their arrival: no finding of any kind");
        double found = -1;
        for (double t = 0; t < 120.0 && found < 0; t += 0.1)
            if (w.step(600, 0.1, clock) == Finding::Clock) found = t;
        if (clock == 1.0) check(found < 0, "and a level clock stays quiet after it");
        else check(found >= 0 && found <= 50.0, "and a 1.3x clock is found after it within 50 s");
    }
    // The queue's cap drops the newest datagrams of a long stall: what is left is a gap of ~22 s on both clocks and a pawn that may have walked all of it
    // (600 cm/s is the walk, 750 the top of it: 13 200 and 16 500 cm, more than the budget's ceiling after a gap). The caller knows datagrams were lost
    // (GameServer::inbound_drop_epoch_) and anchors the gate again at the next move: no finding. Without that knowledge a gap is a pause, and a walk
    // that long in one move is still found.
    for (const double speed : {600.0, 750.0}) {
        // The drains 22 s apart (our own stall): the gap hides the path. The drains on time (a client flooding the socket until the queue drops): it hides
        // nothing, nobody is anchored again, and the same step is a jump.
        for (const double loop_gap_s : {22.0, 0.016}) {
            const bool dropped = aoc::anticheat::drops_hide_a_path(true, loop_gap_s);
            Walker w;
            w.run(30.0, 600);
            w.wall += 22.0;
            w.client += 22.0;
            w.x += speed * 22.0;
            Finding f = Finding::None;
            if (dropped) w.gate.reanchor({w.x, 0, 0}, w.client, w.wall);   // the next move after the loss is an anchor
            else f = w.gate.feed(w.config, {w.x, 0, 0}, 1, w.client, w.wall);
            const auto after = w.run(10.0, 600);
            if (dropped) check(f == Finding::None && after == Finding::None, "a walk at " + std::to_string(speed) + " cm/s through a 22 s gap of lost datagrams: no finding");
            else check(f == Finding::Speed || f == Finding::Teleport, "the same step with an on-time loop (a flood) is a move too far for the time: found");
        }
    }
    check(!aoc::anticheat::drops_hide_a_path(false, 22.0) && !aoc::anticheat::drops_hide_a_path(true, 0.016) && !aoc::anticheat::drops_hide_a_path(true, aoc::anticheat::kLateLoopS) &&
              aoc::anticheat::drops_hide_a_path(true, 22.0),
          "drops hide a path only when the loop was late too");
}

// What a finding measured (Measure), for the lines moderators read.
void test_measured() {
    {
        Walker w;
        w.run(2.0, 600);
        const double from = w.x;
        Finding first = Finding::None;
        for (int i = 0; i < 40 && first == Finding::None; ++i) first = w.step(3000, 0.1);
        const auto& m = w.gate.measured();
        check(first == Finding::Speed, "3000 cm/s is Speed");
        check(std::abs(m.cm / m.seconds - 3000) < 1 && m.seconds > 0.5 && m.seconds < 1.5, "Speed measures the walk since the budget was full: its speed is 3000 cm/s");
        check(m.from[0] == from && m.to[0] == w.x, "from where the walk began to where it is");
    }
    {
        Walker w;
        w.run(2.0, 600);
        const double from = w.x;
        const auto f = w.gate.feed(w.config, {from + 8200, 0, 30}, 1, w.client + 0.03, w.wall + 0.03);
        const auto& m = w.gate.measured();
        check(f == Finding::Teleport, "an 8200 cm step in 30 ms is Teleport");
        check(std::abs(m.cm - std::hypot(8200.0, 30.0)) < 1e-6 && std::abs(m.seconds - 0.03) < 1e-6 && m.from[0] == from && m.to[0] == from + 8200 && m.to[2] == 30,
              "Teleport measures the 3D step, the time that was allowed to explain it, and the two places");
    }
    {
        Walker w;
        w.run(300.0, 600);   // the surplus at its floor
        Finding f = Finding::None;
        for (int i = 0; i < 1000 && f == Finding::None; ++i) f = w.step(600, 0.1, 1.3);
        const auto& m = w.gate.measured();
        check(f == Finding::Clock, "a 1.3x clock is Clock");
        check(std::abs(m.ratio - 1.3) < 0.02 && m.seconds > 40 && m.seconds < 50 && m.to[0] == w.x,
              "Clock measures the gain since the surplus was lowest: 1.3x over some 46 s, at the pawn's place (" + std::to_string(m.ratio) + "x over " +
                  std::to_string(m.seconds) + " s)");
    }
}

// The client's clock against the wall clock (OURS, move_gate.h Config::clock_ratio, clock_margin_s, kClockCreditS).
void test_clock() {
    // Found within (credit full, the worst case): (margin 1.5 + credit 10) / (clock - 1.05)
    for (const auto& [clock, within] : {std::pair{1.2, 80.0}, std::pair{1.3, 50.0}, std::pair{1.5, 28.0}, std::pair{2.0, 13.0}}) {
        Walker w;
        w.run(300.0, 600);   // five honest minutes first: the surplus sits at its floor
        double found = -1;
        for (double t = 0; t < 120.0 && found < 0; t += 0.1)
            if (w.step(600, 0.1, clock) == Finding::Clock) found = t;
        check(found >= 0 && found <= within, "a client clock at " + std::to_string(clock) + "x is found within " + std::to_string(within) + " s");
    }
    {   // Jitter: frames of 20 to 200 ms, the clock level with the wall's. Two minutes of it.
        Walker w;
        w.run(2.0, 600);
        bool quiet = true;
        for (int i = 0; i < 1200; ++i) {
            const double dt = (i % 3 == 0) ? 0.2 : (i % 3 == 1) ? 0.02 : 0.08;
            quiet &= w.step(600, dt) == Finding::None;
        }
        check(quiet, "two minutes of uneven frames on a level clock");
    }
    {   // A long pause is not a stall to catch up on: the surplus starts from zero.
        Walker w;
        w.run(2.0, 600);
        w.wall += 30.0;
        w.client += 0.1;
        check(w.run(10.0, 600) == Finding::None, "after a 30 s pause");
    }
}

void test_anchor() {
    MoveGate gate;
    check(gate.anchor() == nullptr, "not anchored at first");
    MoveGate::Config config;
    check(gate.feed(config, {1, 2, 3}, 1, 10, 10) == Finding::None, "the first move only anchors");
    check(gate.anchor() && (*gate.anchor())[0] == 1 && (*gate.anchor())[2] == 3, "and is the anchor");
}

}  // namespace

int main() {
    test_findings();
    test_leaves_alone();
    test_wagon_config();
    test_client_time();
    test_clock();
    test_blink();
    test_stall();
    test_server_stall();
    test_measured();
    test_anchor();
    std::cout << "test_move_gate: ok\n";
    return 0;
}
