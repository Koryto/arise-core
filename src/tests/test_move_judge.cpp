// What a connection does with the movement gate's findings (features/anticheat/data/move_judge.h): the mode of each signal and the correction at
// the accepted place. How they are counted and said is the detection module's (modules/anticheat/tests/test_move_report.cpp).
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <string>
#include <vector>

#include "features/anticheat/data/move_exemption.h"
#include "features/anticheat/data/move_judge.h"

namespace {

using namespace aoc::anticheat;
using Finding = MoveGate::Finding;

void check(bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "test_move_judge: FAILED: " << what << "\n";
    std::exit(1);
}

// A pawn at x, walking at `speed` cm/s of both clocks, a move every 0.1 s; `jump` adds a far step to the next move.
struct Pawn {
    MoveJudge judge;
    MoveGate::Config config;
    MoveEnforce enforce;
    double x = 0, wall = 100, client = 5000;
    Pawn() {
        judge.reanchor({0, 0, 0}, client, wall);
        for (int i = 0; i < 20; ++i) step(600);   // past the grace window
    }
    MoveJudge::Verdict step(double speed, double jump = 0, double correct_ratio = 1.0) {
        wall += 0.1;
        client += 0.1;
        const double to = x + speed * 0.1 + jump;
        const auto verdict = judge.feed(config, enforce, {to, 0, 0}, 1, client, wall, 1.0, correct_ratio);
        if (!verdict.correct_at) x = to;   // a refused move is not where the pawn is, as the server sees it
        return verdict;
    }
};

void test_modes() {
    {
        Pawn p;
        const auto v = p.step(600, 5000);
        check(v.finding == Finding::Teleport && v.mode == MoveMode::log && !v.correct_at,
              "log: a 5000 cm step is a Teleport, and not corrected");
    }
    {
        Pawn p;
        p.enforce.teleport = MoveMode::correct;
        const double before = p.x;
        const auto v = p.step(600, 5000);
        check(v.mode == MoveMode::correct && v.correct_at && (*v.correct_at)[0] == before, "correct: answered with the place before the step");
        check(p.judge.anchor() && (*p.judge.anchor())[0] == before, "and the gate stands where it stood");
        check(p.step(600).finding == Finding::None, "and the walk from the accepted place is quiet");
    }
    {
        Pawn p;
        p.enforce.teleport = MoveMode::correct;
        const auto v = p.step(600, 5000, 0.0);
        check(v.mode == MoveMode::log && !v.correct_at, "a correct ratio of 0 (a carrier answered elsewhere) holds `correct` at log");
    }
}

// The ratio (MoveJudge::feed `correct_ratio`): the gate refills at 600 x 2 = 1200 cm/s; a Speed finding is corrected only above ratio x that.
MoveJudge::Verdict first_speed_finding(double speed, double correct_ratio) {
    Pawn p;
    p.enforce.speed = MoveMode::correct;
    for (int i = 0; i < 100; ++i) {
        const auto v = p.step(speed, 0, correct_ratio);
        if (v.finding == Finding::Speed) return v;
    }
    check(false, "a pawn far over its rate is found within 10 s");
    return {};
}

void test_correct_ratio() {
    const auto walk = first_speed_finding(2000, 1.0);
    check(walk.mode == MoveMode::correct && walk.correct_at, "ratio 1 (the walk): every Speed finding is corrected, as before");
    check(walk.measured.cm > 1200 * walk.measured.seconds, "an overdraft always measures over the rate");
    const auto under = first_speed_finding(2000, 2.0);
    check(under.mode == MoveMode::log && !under.correct_at, "ratio 2: 2000 cm/s is under 2 x 1200 and held at log");
    const auto over = first_speed_finding(3000, 2.0);
    check(over.mode == MoveMode::correct && over.correct_at, "ratio 2: 3000 cm/s is over 2 x 1200 and corrected");
    {
        Pawn p;
        p.enforce.teleport = MoveMode::correct;
        const auto v = p.step(600, 5000, 2.0);
        check(v.finding == Finding::Teleport && v.correct_at, "ratio 2: a 5060 cm step in 0.1 s is over 2 x 1200 and corrected");
    }
    {   // A Teleport is measured as its step over the time allowed to explain it (MoveGate::Measure): a move 1.5 s after the last may step
        // 1000 + 1.5 x 1200 = 2800 cm before it is one, and is corrected at ratio 2 only past 1.5 x 2 x 1200 = 3600 cm.
        const auto stepped = [](double cm) {
            Pawn p;
            p.enforce.teleport = MoveMode::correct;
            p.wall += 1.5;
            p.client += 1.5;
            return p.judge.feed(p.config, p.enforce, {p.x + cm, 0, 0}, 1, p.client, p.wall, 1.0, 2.0);
        };
        const auto under = stepped(3000);
        check(under.finding == Finding::Teleport && under.mode == MoveMode::log && !under.correct_at, "ratio 2: a 3000 cm step in 1.5 s is said, not corrected");
        const auto over = stepped(4000);
        check(over.finding == Finding::Teleport && over.correct_at, "ratio 2: a 4000 cm step in 1.5 s is corrected");
    }
    {   // A refusal goes on through the Teleports it causes (MoveJudge::feed): a ride holds Teleport at log, and the hacked client's moves in flight are
        // far from the place the gate went back to. Speed correct, Teleport log, ratio 2, a client at 5x that ignores the corrections.
        Pawn p;
        p.enforce.speed = MoveMode::correct;
        bool refused = false;
        int accepted_teleports = 0;
        for (int i = 0; i < 100; ++i) {
            p.wall += 0.1;
            p.client += 0.1;
            const double to = p.x + 6000 * 0.1 * (i + 1);   // the client's own place runs on; p.x is the accepted one
            const auto v = p.judge.feed(p.config, p.enforce, {to, 0, 0}, 1, p.client, p.wall, 1.0, 2.0);
            refused = refused || v.correct_at.has_value();
            accepted_teleports += refused && !v.correct_at && v.finding == Finding::Teleport;
        }
        check(refused && accepted_teleports == 0, "once refused, a Teleport that follows is refused too, never accepted at log");
        Pawn honest;
        const auto v = honest.step(600, 5000, 2.0);
        check(v.finding == Finding::Teleport && v.mode == MoveMode::log && !v.correct_at, "a Teleport with no refusal before it stays at its own mode");
    }
    {   // A move fed with ratio 0 (a carrier answered elsewhere) neither accepts a Teleport nor ends a refusal that runs.
        Pawn p;
        p.enforce.speed = MoveMode::correct;
        check(!p.step(600, 5000, 2.0).correct_at, "a Teleport at log with no refusal is followed");
        p.enforce.teleport = MoveMode::correct;
        check(p.step(600, 5000, 2.0).correct_at.has_value(), "a refused Teleport starts a refusal");
        p.enforce.teleport = MoveMode::log;
        check(p.step(600, 5000, 0.0).correct_at.has_value(), "ratio 0: a Teleport while a refusal runs is refused, at log");
        check(!p.step(600, 0, 0.0).correct_at, "ratio 0: a quiet move is followed");
        check(p.step(600, 5000, 0.0).correct_at.has_value(), "but does not end the refusal: the Teleport after it is refused still");
        check(!p.step(600, 0, 2.0).correct_at, "a quiet move fed with a ratio is followed");
        check(!p.step(600, 5000, 2.0).correct_at, "and ends the refusal: the Teleport after it is at its own mode again");
    }
    {
        Pawn p;
        p.enforce.teleport = MoveMode::off;
        const auto v = p.step(600, 5000);
        check(v.finding == Finding::Teleport && v.mode == MoveMode::off && !v.correct_at, "off: nothing answered");
        check(p.step(600).finding == Finding::None, "and the gate has moved on");
    }
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string read_source(const char* path) {
    std::ifstream input(std::filesystem::path(AOC_REPO_ROOT) / path, std::ios::binary);
    check(input.good(), std::string("a source file is missing: ") + path);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

// The stall fix lives in the callers (docs/anticheat.md "Movement"): every gate is fed the datagram's arrival time, stamped by the receive thread.
void test_server_stall_wiring() {
    const auto queue = read_source("src/net/connection/inbound_queue.h");
    const auto drain = read_source("src/net/game_server/game_server.cpp");
    const auto receive = read_source("src/net/game_server/game_server_receive.cpp");
    const auto inbound = read_source("src/net/game_server/game_server_inbound.cpp");
    check(contains(queue, "InboundDatagram{std::vector<uint8_t>(data, data + len), from, handshake, received}"), "the queue stamps a datagram when the receive thread pushes it");
    check(contains(drain, "handling_received_at_ = datagram.received;"), "the combat thread handles each datagram under its arrival time");
    check(contains(receive, "const double wall = movement_wall(std::chrono::steady_clock::now());"), "the walk's judge runs on the arrival time");
    check(contains(receive, "aoc::anticheat::on_move(watch, verdict, config, wall, name, cs.account);"), "and every verdict of it reaches the detection module, on the same clock");
    check(!contains(inbound, "*move, steady_seconds(now)"), "no ride's judge is fed the handling time");
    size_t rides = 0;
    for (size_t at = inbound.find("*move, movement_wall(now), inbound_drop_epoch_)"); at != std::string::npos; at = inbound.find("*move, movement_wall(now), inbound_drop_epoch_)", at + 1)) ++rides;
    check(rides == 3, "the mount's, the boat's and the wagon's judges run on the arrival time, and are told of lost datagrams");
    // A stall that filled the queue is an unknown path, not a pause: every gate is anchored again after it.
    check(contains(drain, "++inbound_drop_epoch_;") && contains(drain, "inbound_.take_all(&dropped)") &&
              contains(drain, "drops_hide_a_path(dropped != inbound_drops_seen_, loop_gap_s)"),
          "the drain counts the stretches in which the queue dropped datagrams while the loop was late, and only those");
    check(!contains(drain, "const auto dropped = inbound_.dropped();") &&
              contains(drain, "round_started - last_drain_start_") && contains(drain, "last_drain_start_ = round_started;"),
          "losses during a handler stall advance the epoch only after the queued batch that precedes them");
    check(contains(receive, "cs.anticheat.drop_epoch != inbound_drop_epoch_") && contains(receive, "teleporting || lost_datagrams ||"), "the walk's judge is anchored again after them");
    check(contains(inbound, "ride.drop_epoch = drop_epoch;"), "and the ride's judge is told of them");
    // The ability exemption runs on the same clock as the gate: a trigger that arrived before a stall is before the moves that arrived after it.
    check(contains(receive, "const auto now_tp = handling_time(std::chrono::steady_clock::now());") &&
              contains(drain, "cs.last_trigger_at = handling_time(std::chrono::steady_clock::now());") &&
              !contains(inbound, "move_terms(*it, *client_key, now)"),
          "the ability exemption's window and the trigger's stamp run on the arrival time");
}

// A client clock that runs level and is held up by a stall (the review's case: a 6 s stall, 166 refused moves under `clock: correct`).
void test_stall_under_correct() {
    for (const double stall : {6.0, 10.0}) {
        Pawn p;
        p.enforce.clock = MoveMode::correct;
        for (int i = 0; i < 300; ++i) p.step(600);   // the surplus sits at its floor
        p.wall += stall;
        int refused = 0, said = 0;
        for (int i = 0; i < static_cast<int>(stall / 0.03); ++i) {
            p.client += 0.03;
            const auto v = p.judge.feed(p.config, p.enforce, {p.x += 18, 0, 0}, 1, p.client, p.wall, 1.0, true);
            refused += v.correct_at.has_value();
            said += v.finding != Finding::None;
        }
        check(refused == 0 && said == 0, "a " + std::to_string(stall) + " s stall and its burst: no finding, no correction");
    }
    {   // A stall longer than the credit is a Clock finding -- but one that is counted once, not once per move behind it.
        Pawn p;
        p.enforce.clock = MoveMode::correct;
        for (int i = 0; i < 300; ++i) p.step(600);
        p.wall += 20.0;
        int refused = 0;
        for (int i = 0; i < 660; ++i) {
            p.client += 0.03;
            const auto v = p.judge.feed(p.config, p.enforce, {p.x + 18, 0, 0}, 1, p.client, p.wall, 1.0, true);
            if (v.correct_at) ++refused; else p.x += 18;
        }
        check(refused >= 1 && refused <= 6, "a 20 s stall: a few corrections, not a loop (" + std::to_string(refused) + ")");
    }
}

// Bank, then blink, at the judge: every blink is refused under `correct` and the pawn never leaves the accepted place.
void test_blink_corrected() {
    Pawn p;
    p.enforce.teleport = MoveMode::correct;
    int refused = 0;
    for (int cycle = 0; cycle < 10; ++cycle) {
        p.wall += 4.5;
        p.client += 0.01;
        p.judge.feed(p.config, p.enforce, {p.x, 0, 0}, 1, p.client, p.wall, 1.0, true);
        p.wall += 0.033;
        p.client += 4.49;
        const auto v = p.judge.feed(p.config, p.enforce, {p.x + 5300, 0, 0}, 1, p.client, p.wall, 1.0, true);
        refused += v.correct_at.has_value() && v.finding == Finding::Teleport;
    }
    check(refused == 10 && (*p.judge.anchor())[0] == p.x, "ten blinks, ten corrections, the pawn still at the accepted place");
}

// What a movement ability exempts (move_exemption.h): the pet's lunge does not, a tapped Charge does to its animation's end, spamming is capped.
void test_exemption() {
    check(ability_moves_own_pawn("Tank", "Tank_Charge", "Tank", false), "a Tank's Charge moves a Tank");
    check(!ability_moves_own_pawn("Tank", "Tank_Charge", "Summoner", false), "and not a Summoner");
    check(!ability_moves_own_pawn("Summoner", "Summoner_Pet_Hunter_Lunge", "Summoner", false), "a Summoner's pet's lunge moves nothing of the Summoner");
    check(!ability_moves_own_pawn("Goblin", "Goblin_Elude", "Tank", false) && !ability_moves_own_pawn("Raven", "Raven_Glide", "Ranger", false),
          "a creature's ability is no character's");
    check(ability_moves_own_pawn("MountAbility", "MountAbility_Sprint", "Tank", true) && !ability_moves_own_pawn("MountAbility", "MountAbility_Sprint", "Tank", false),
          "a mount ability counts while the character rides");
    // Tank_Charge: held, max_hold 1.25 s, AoCAnimEnd 1.8255 s; the key comes up at 0.3 s, the server ends the use there.
    check(ability_window_open(0.3, 1.25, 1.8255) && ability_window_open(1.8, 1.25, 1.8255) && !ability_window_open(1.9, 1.25, 1.8255),
          "a tapped Charge is exempt to the animation's end, and not after it");
    check(ability_window_open(1.5, 2.0, 1.0) && !ability_window_open(-0.1, 1.25, 1.8255), "a hold longer than the animation holds the window; never before the trigger");

    // A GM is exempt and costs the budget nothing; the multiplier is passed on.
    ExemptBudget budget;
    const auto gm = make_terms(true, 3.0, false, budget, 100.0);
    check(gm.exempt && gm.speed_scale == 3.0, "a GM walking through the world is exempt, and its multiplier is passed on");
    check(!make_terms(false, 1.0, false, budget, 100.0).exempt, "an ordinary character with no window is judged");

    // Pressing a movement ability again and again: one second of window every second, for 30 s, at 30 moves a second.
    ExemptBudget spam;
    double exempt_s = 0;
    for (int i = 0; i < 900; ++i) {
        const double t = 100.0 + i / 30.0;
        if (make_terms(false, 1.0, true, spam, t).exempt) exempt_s += 1.0 / 30.0;
    }
    check(exempt_s <= 3 * ExemptBudget::kPerPeriodS + 0.2 && exempt_s >= 3 * ExemptBudget::kPerPeriodS - 1.0,
          "an ability pressed every second is exempt for 4 s of every 10, not for ever (" + std::to_string(exempt_s) + " s of 30)");
    // One honest window of 1.83 s every 30 s is exempt all the way.
    ExemptBudget honest;
    double honest_s = 0;
    for (int i = 0; i < 55; ++i)
        if (make_terms(false, 1.0, true, honest, 200.0 + i / 30.0).exempt) honest_s += 1.0 / 30.0;
    check(honest_s > 1.7, "one real Charge window is exempt in full");
}

}  // namespace

int main() {
    test_modes();
    test_correct_ratio();
    test_server_stall_wiring();
    test_stall_under_correct();
    test_blink_corrected();
    test_exemption();
    std::cout << "test_move_judge: ok\n";
    return 0;
}
