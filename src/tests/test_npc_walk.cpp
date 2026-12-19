// The walk `!walk` drives (world/npc_walk.h): a straight line on the ground,
// stepped by measured time, reported every 62.5 ms and ended by one update
// at rest -- the shape of the retail guard's run.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/npc_walk.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using aoc::world::aim_walk;
using aoc::world::heading_deg;
using aoc::world::NpcWalk;
using aoc::world::start_walk;
using aoc::world::step_walk;

namespace {

struct Run {
    NpcWalk walk;
    std::vector<double> sent_at;   // seconds since the start, moving updates
    int stops = 0;
    int sends_after_stop = 0;
};

Run run(NpcWalk walk, double tick, double seconds) {
    Run out{walk, {}, 0, 0};
    double now = 0;
    for (int i = 0; now + tick <= seconds + 1e-9; ++i) {
        now += tick;
        const auto step = step_walk(out.walk, tick);
        if (!step.send) continue;
        if (out.stops) { ++out.sends_after_stop; continue; }
        if (step.stopped) {
            ++out.stops;
            assert(step.vx == 0 && step.vy == 0);
            continue;
        }
        out.sent_at.push_back(now);
    }
    return out;
}

}  // namespace

int main() {
    {
        // The same distance whatever the loop's tick: 63 ticks of 16 ms and
        // 48 of 21 ms are both 1.008 s, and at 600 cm/s both are 604.8 cm.
        // A walk stepped by tick count instead would differ by a quarter.
        const auto walk = start_walk(0, 0, 12000, 100000, 0, 600, 10, 0, 0);
        const auto fast = run(walk, 0.016, 1.008);
        const auto slow = run(walk, 0.021, 1.008);
        assert(std::abs(fast.walk.x - 604.8) < 1e-6);
        assert(std::abs(slow.walk.x - 604.8) < 1e-6);
        assert(fast.walk.y == 0 && slow.walk.y == 0);
        assert(fast.walk.z == 12000 && slow.walk.z == 12000 && "the height is not invented");
        std::cout << "Distance by time: 604.8 cm in 1.008 s at 16 ms and at 21 ms ticks\n";
    }

    {
        // An update every 62.5 ms by the clock, not every fourth tick. Over
        // five seconds that is eighty whichever the tick; at 21 ms, every
        // third tick would have made 79, every fourth 60.
        const auto walk = start_walk(0, 0, 0, 1e6, 0, 600, 60, 0, 0);
        for (const double tick : {0.016, 0.021, 0.0167}) {
            const auto r = run(walk, tick, 5.0);
            assert(r.stops == 0);
            const auto count = static_cast<double>(r.sent_at.size());
            assert(std::abs(count - 5.0 / NpcWalk::kUpdatePeriod) <= 1.0);
            // No gap longer than a period and a tick, none shorter than a
            // period less a tick: the schedule is kept, not reset.
            for (size_t i = 1; i < r.sent_at.size(); ++i) {
                const double gap = r.sent_at[i] - r.sent_at[i - 1];
                assert(gap <= NpcWalk::kUpdatePeriod + tick + 1e-9);
                assert(gap >= NpcWalk::kUpdatePeriod - tick - 1e-9);
            }
            const double mean = (r.sent_at.back() - r.sent_at.front()) / (count - 1);
            assert(std::abs(mean - NpcWalk::kUpdatePeriod) < tick / 10);
        }
        std::cout << "An update every 62.5 ms at 16, 16.7 and 21 ms ticks\n";
    }

    {
        // An ambient leg, a chase, a walk home and a leash walk are stepped once every fourth 16 ms pass (`kWalkStepEvery`
        // in npc_movement.inl): every one of those 64 ms steps sends its update, and the walk covers the same ground by
        // the clock as one stepped every pass.
        const auto walk = start_walk(0, 0, 0, 1e6, 0, 150, 60, 0, 0);
        const auto every_pass = run(walk, 0.016, 4.992);
        const auto ambient = run(walk, 0.064, 4.992);
        assert(ambient.sent_at.size() == 78 && "4.992 s / 64 ms: a send on every step");
        assert(std::abs(ambient.walk.x - every_pass.walk.x) < 1e-6);
        std::cout << "An ambient leg stepped every 64 ms sends on every step and walks as far\n";
    }

    {
        // Out of time: exactly one update at rest, then nothing at all.
        const auto r = run(start_walk(0, 0, 0, 1e6, 0, 600, 3, 0, 0), 0.016, 5.0);
        assert(r.stops == 1 && r.sends_after_stop == 0);
        assert(std::abs(r.walk.x - 1800) < 600 * 0.016 + 1e-6);
        assert(r.walk.finished);
        std::cout << "Three seconds at 600 cm/s: " << r.walk.x << " cm, then one stop\n";
    }

    {
        // At the player: it stops short of them, on the spot, with the stop.
        // Retail's guard stood 233 cm off the player it swung at.
        const auto r = run(start_walk(0, 0, 0, 1000, 0, 600, 10, 200, 0), 0.016, 5.0);
        assert(r.stops == 1 && r.sends_after_stop == 0);
        assert(std::abs(r.walk.x - 800) < 1e-6 && r.walk.y == 0);
        // Stepped every 64 ms (a chase, `kWalkStepEvery`), it stops on the same spot, once.
        const auto coarse = run(start_walk(0, 0, 0, 1000, 0, 600, 10, 200, 0), 0.064, 5.0);
        assert(coarse.stops == 1 && coarse.sends_after_stop == 0);
        assert(std::abs(coarse.walk.x - 800) < 1e-6 && coarse.walk.y == 0);
        // Already there: no walk, one stop, the yaw it had.
        auto there = start_walk(0, 0, 0, 100, 0, 600, 10, 200, 42);
        assert(there.yaw_deg == 42);
        const auto step = step_walk(there, 0.016);
        assert(step.send && step.stopped && there.x == 0);
        std::cout << "Stops 200 cm short of the goal, once\n";
    }

    {
        // Facing the way it walks. The guard's run toward the player went
        // along (-1331, -1212) with yaw byte 158: 222.19 degrees.
        auto walk = start_walk(0, 0, 0, -1331, -1212, 1800, 10, 0, 0);
        assert(std::abs(walk.yaw_deg - 222.32) < 0.01);
        assert(std::lround(walk.yaw_deg * 256.0 / 360.0) == 158);
        const auto step = step_walk(walk, 0.016);
        assert(step.send && !step.stopped);
        assert(std::abs(std::hypot(step.vx, step.vy) - 1800) < 1e-6);
        assert(step.vx < 0 && step.vy < 0);
        // Due east and due north, for the sign of the angle.
        assert(start_walk(0, 0, 0, 100, 0, 600, 1, 0, 0).yaw_deg == 0);
        assert(std::abs(start_walk(0, 0, 0, 0, 100, 600, 1, 0, 0).yaw_deg - 90) < 1e-9);
        assert(std::abs(start_walk(0, 0, 0, 0, -100, 600, 1, 0, 0).yaw_deg - 270) < 1e-9);
        // heading_deg is the same formula aim_walk turns into yaw_deg above
        // (item 8: !rares' own bearing line, game_server_console.inl, calls
        // it too now) -- asserted directly here once, not just through
        // aim_walk's own effect on yaw.
        assert(heading_deg(100, 0) == 0);
        assert(std::abs(heading_deg(0, 100) - 90) < 1e-9);
        assert(std::abs(heading_deg(-1331, -1212) - 222.32) < 0.01);
        std::cout << "Yaw is the heading, as retail's guard faced its run\n";
    }

    {
        // A tick the server stalled on moves a quarter of a second, not two:
        // the time is lost rather than made up in one jump. Nonsense time
        // moves nothing.
        auto walk = start_walk(0, 0, 0, 1e6, 0, 600, 60, 0, 0);
        step_walk(walk, 2.0);
        assert(std::abs(walk.x - 600 * NpcWalk::kLongestStep) < 1e-6);
        const double before = walk.x;
        step_walk(walk, std::nan(""));
        step_walk(walk, -1.0);
        assert(walk.x == before);
        std::cout << "A stalled tick moves at most " << NpcWalk::kLongestStep << " s\n";
    }

    {
        // A walk that slopes closes on its goal's measured height in step with
        // the ground it covers: halfway along, halfway up. One that does not
        // slope keeps its height whatever goal_z says.
        auto up = start_walk(0, 0, 1000, 1000, 0, 500, 60, 0, 0);
        up.slope = true;
        aim_walk(up, 1000, 0, 1200);
        step_walk(up, 0.25);
        step_walk(up, 0.25);
        step_walk(up, 0.25);
        step_walk(up, 0.25);
        assert(std::abs(up.x - 500) < 1e-6 && std::abs(up.z - 1100) < 1e-6);
        auto flat = start_walk(0, 0, 1000, 1000, 0, 500, 60, 0, 0);
        flat.goal_z = 1200;
        step_walk(flat, 0.25);
        assert(flat.z == 1000 && "the height is not invented");
        std::cout << "A sloping walk closes on its goal's height: halfway along, halfway up\n";
    }

    {
        // A chase: the goal moves every tick and the walk is re-aimed at it,
        // turning to the new heading; it stops `stop_short_cm` from wherever
        // the goal is when it gets there, with one update at rest.
        auto chase = start_walk(0, 0, 0, 1000, 0, 600, 30, 160, 0);
        assert(chase.yaw_deg == 0);
        aim_walk(chase, 1000, 1000, 0);
        assert(std::abs(chase.yaw_deg - 45) < 1e-9);
        Run r;
        r.walk = chase;
        double goal_y = 1000;
        for (int i = 0; i < 1000 && !r.walk.finished; ++i) {
            goal_y += 1.0;   // the target walks away slowly
            aim_walk(r.walk, 1000, goal_y, 0);
            const auto step = step_walk(r.walk, 0.016);
            if (step.stopped) ++r.stops;
        }
        assert(r.walk.finished && r.stops == 1);
        assert(std::abs(std::hypot(1000 - r.walk.x, goal_y - r.walk.y) - 160) < 1.0);
        std::cout << "A chase re-aimed every tick stops 160 cm from where its target is\n";
    }

    {
        // A snare slows the walk and stretches it alike (`speed_scale`, set
        // from world/crowd_control.h's `movement_scale`): at three quarters
        // of 600 cm/s it covers three quarters of the ground in the same time
        // and reports that velocity, on the same 62.5 ms cadence.
        auto snared = start_walk(0, 0, 0, 1e6, 0, 600, 60, 0, 0);
        snared.speed_scale = 0.75;
        const auto step = step_walk(snared, 0.2);
        assert(step.send && !step.stopped);
        assert(std::abs(snared.x - 600 * 0.75 * 0.2) < 1e-6);
        assert(std::abs(std::hypot(step.vx, step.vy) - 450) < 1e-6);
        const auto cadence = run(snared, 0.016, 5.0);
        assert(std::abs(static_cast<double>(cadence.sent_at.size()) - 5.0 / NpcWalk::kUpdatePeriod) <= 1.0);
        // A walk home is given the time its distance takes at full speed and
        // a second: 1200 cm at 600 cm/s, three seconds. Snared to a quarter
        // it takes eight, and it still gets all the way there, once --
        // spending its time at a quarter too, where a walk that spent it
        // whole would have stopped 450 cm out.
        auto home = start_walk(0, 0, 0, 1200, 0, 600, 3, 0, 0);
        home.speed_scale = 0.25;
        const auto r = run(home, 0.016, 10.0);
        assert(r.stops == 1 && r.sends_after_stop == 0);
        assert(std::abs(r.walk.x - 1200) < 1e-6);
        std::cout << "A snare at 75% covers 75% of the ground; a walk home snared to 25% still arrives\n";
    }

    {
        // `speed_scale` is not capped at 1: an ordinary creature's own
        // MoveSpeedMult is already over 1 (`move_speed_mult_scale`,
        // world/move_speed_mult.h, the elite-rank curve applying at rank
        // zero too), and the cap used to throw that away here (found in
        // review of fix/move-speed-mult-slows). 1.25 covers 125% of the
        // ground `speed_cm_s` alone would, the same way 0.75 covers 75% of
        // it above.
        auto sped_up = start_walk(0, 0, 0, 1e6, 0, 600, 60, 0, 0);
        sped_up.speed_scale = 1.25;
        const auto step = step_walk(sped_up, 0.2);
        assert(step.send && !step.stopped);
        assert(std::abs(sped_up.x - 600 * 1.25 * 0.2) < 1e-6);
        assert(std::abs(std::hypot(step.vx, step.vy) - 750) < 1e-6);
        std::cout << "MoveSpeedMult over 1 moves a creature faster than speed_cm_s alone\n";
    }

    {
        // A leash walk ends idle at its placement's own facing, and the stop
        // is the update that tells the client which way that is: a yaw set on
        // the server alone was never sent, and the client drew the creature
        // facing the way it walked while the server -- the stealth cone, the
        // Tomahawk's from-behind trip -- took it for the placement's (review
        // of the leash's arrival). A GM creature placed facing 180 walks back
        // east (heading 0).
        auto home = start_walk(0, 0, 0, 1000, 0, 600, 10, 25, 180);
        home.stop_yaw_deg = 180.0;
        double yaw_when_moving = -1;
        bool stopped = false;
        for (int i = 0; i < 200 && !stopped; ++i) {
            const auto step = step_walk(home, 0.016);
            if (step.stopped) stopped = true;
            else if (step.send) yaw_when_moving = home.yaw_deg;
        }
        assert(stopped && home.finished);
        // It faced its heading all the way there, and is turned on the stop.
        assert(yaw_when_moving == 0.0);
        assert(home.yaw_deg == 180.0);
        assert(std::abs(home.x - 975) < 1e-6);   // 25 cm short of the point
        // A walk that ends out of time instead of on arrival is turned too:
        // whichever way it stops, it stands the same way.
        auto timed_out = start_walk(0, 0, 0, 1e6, 0, 600, 0.5, 0, 90);
        timed_out.stop_yaw_deg = 45.0;
        for (int i = 0; i < 100 && !timed_out.finished; ++i) step_walk(timed_out, 0.016);
        assert(timed_out.finished && timed_out.yaw_deg == 45.0);
        // Without one, a walk keeps the way it walked: a chase, a walk home
        // and a lunge all end facing where they were going.
        auto plain = start_walk(0, 0, 0, 1000, 0, 600, 10, 25, 180);
        for (int i = 0; i < 200 && !plain.finished; ++i) step_walk(plain, 0.016);
        assert(plain.finished && plain.yaw_deg == 0.0);
        // And the yaw is only ever changed by the stop that reports it: the
        // step after a walk is over does nothing more.
        home.yaw_deg = 10;
        assert(!step_walk(home, 0.016).send && home.yaw_deg == 10);
        std::cout << "A walk with a stop yaw turns on its stop, and nowhere else\n";
    }

    {
        // A creature that cannot run -- the Cyclops shaman's totem, 0 cm/s --
        // has a walk that stops on its first step, where it stands, with the
        // one update at rest. A leash it has committed to
        // (`walk_to_leash_point`) relies on that to reach its arrival reset,
        // instead of leashing for good with nowhere to walk to; the stop turns
        // it to the way it is to stand.
        auto totem = start_walk(500, 300, 0, 9000, 300, 0, 30, 25, 270);
        totem.stop_yaw_deg = 180.0;
        const auto step = step_walk(totem, 0.016);
        assert(step.send && step.stopped && step.vx == 0 && step.vy == 0);
        assert(totem.finished && totem.x == 500 && totem.y == 300 && totem.yaw_deg == 180.0);
        assert(!step_walk(totem, 0.016).send);
        std::cout << "A walk of speed zero stops on its first step, where it stands\n";
    }

    {
        // A chase that reaches its stop parks (creature AI hotfix 2, stage 3
        // M2; `chase.park_at_arrival`): its one stop is reported, arrived --
        // not out of time -- and once parked a step sends nothing, moves
        // nothing and spends nothing, however long it stands there.
        auto chase = start_walk(0, 0, 0, 1000, 0, 600, 30, 215, 0);
        int stops = 0;
        aoc::world::NpcWalkStep last;
        for (int i = 0; i < 200 && !chase.finished; ++i) {
            last = step_walk(chase, 0.016);
            stops += last.stopped;
        }
        assert(stops == 1 && last.send && last.stopped && last.arrived);
        assert(std::abs(chase.x - 785) < 1e-6);
        aoc::world::park_walk(chase, 25);
        assert(chase.parked && chase.finished && chase.resume_beyond_cm == 25);
        const double seconds = chase.seconds_left, x = chase.x;
        for (int i = 0; i < 100; ++i) {
            const auto step = step_walk(chase, 0.016);
            assert(!step.send && !step.stopped && step.vx == 0 && step.vy == 0);
        }
        assert(chase.x == x && chase.seconds_left == seconds);
        // Its target moves 10 cm farther: still within 25 cm past its stop,
        // it stays parked, and it keeps the way it stopped facing (the
        // update that said so was the last it sent).
        chase.yaw_deg = 0;
        aim_walk(chase, 1010, 40, 0);
        assert(chase.parked && chase.finished && chase.yaw_deg == 0);
        assert(!step_walk(chase, 0.016).send && chase.x == x);
        // 30 cm beyond its stop: it walks again, and its first step sends at
        // once (`until_update_s` 0) -- no wait of a period before the client
        // hears it has started.
        aim_walk(chase, 1030, 0, 0);
        assert(!chase.parked && !chase.finished && chase.until_update_s == 0);
        chase.seconds_left = 30;   // the chase's own time, given again on every aim
        const auto resumed = step_walk(chase, 0.016);
        assert(resumed.send && !resumed.stopped && resumed.vx > 0);
        assert(chase.x > x);
        // ... and it parks again where it stops, with one stop more.
        stops = 0;
        for (int i = 0; i < 200 && !chase.finished; ++i) stops += step_walk(chase, 0.016).stopped;
        assert(stops == 1 && std::abs(chase.x - 815) < 1e-6);
        // A walk whose time runs out stops all the same, but not arrived:
        // the server erases that walker rather than parking it.
        auto timed_out = start_walk(0, 0, 0, 1e6, 0, 600, 0.3, 215, 0);
        aoc::world::NpcWalkStep end;
        for (int i = 0; i < 100 && !timed_out.finished; ++i) end = step_walk(timed_out, 0.016);
        assert(timed_out.finished && end.stopped && !end.arrived && !timed_out.parked);
        std::cout << "A chase parks at its stop, sends nothing parked, and walks again 25 cm past it\n";
    }

    {
        // Review of hotfix 2, finding 2: a chase whose target backs off
        // slower than it runs. The live combat ticks are 31 to 47 ms apart;
        // the target's goal is re-aimed every tick, the way `grounded_chase`
        // does, and a walker that arrives is parked and resumes 25 cm past
        // its stop, the way `tick_npc_movement` and `aim_walk` do.
        struct Tally {
            int stops = 0, moving = 0, still_moving = 0;   // still_moving: a moving update at velocity 0
            double worst_lag = 0;                           // the most room it let open, once it had closed in
            double worst_mismatch = 0;                      // |reported speed - ground covered per second|
        };
        const double ticks[] = {0.031, 0.047, 0.039, 0.035, 0.044};
        const auto chase_retreat = [&](bool follow, double speed, double retreat, double stop_short, double seconds,
                                       int target_update_every) {
            Tally tally;
            auto walk = start_walk(0, 0, 0, stop_short + 100, 0, speed, 30, stop_short, 0);
            walk.follow = follow;
            double goal = stop_short + 100, now = 0, pending = 0;
            int tick = 0;
            while (now < seconds) {
                const double dt = ticks[tick % 5];
                now += dt;
                // The target's own position reaches the server every
                // `target_update_every` ticks, all it walked since in one go.
                pending += retreat * dt;
                if (++tick % target_update_every == 0) {
                    goal += pending;
                    pending = 0;
                }
                aim_walk(walk, goal, 0, 0);
                walk.seconds_left = 30;
                const double before = walk.x;
                const auto step = step_walk(walk, dt);
                const double covered = (walk.x - before) / dt;
                if (step.stopped) {
                    ++tally.stops;
                    if (step.arrived) aoc::world::park_walk(walk, 25);
                    continue;
                }
                if (!step.send) continue;
                ++tally.moving;
                if (step.vx == 0 && step.vy == 0) ++tally.still_moving;
                if (follow && covered > 0) tally.worst_mismatch = std::max(tally.worst_mismatch, std::abs(step.vx - covered));
                if (now > 1.0) tally.worst_lag = std::max(tally.worst_lag, goal - walk.x - stop_short);
            }
            return tally;
        };
        // Before: the goblin (630 cm/s, its 215 cm centre stop) against a
        // 360 cm/s retreat stopped and started again several times a second.
        const auto before = chase_retreat(false, 630, 360, 215, 4.0, 1);
        assert(before.stops > 10);
        // Following: not one stop while the target backs off, every update a
        // moving one whose velocity is the ground it covered, and it keeps
        // pace a few centimetres behind its stop.
        const auto goblin = chase_retreat(true, 630, 360, 215, 3.0, 1);
        assert(goblin.stops == 0 && goblin.still_moving == 0 && goblin.moving > 30);
        assert(goblin.worst_mismatch < 1e-6 && goblin.worst_lag < 25);
        // The wolf (1260 cm/s, 80 cm edge) against a 600 cm/s retreat: one
        // tick of its run covers the 25 cm it resumed for, where it used to
        // stop again at once and slide 25-48 cm an update at velocity 0.
        const auto wolf_before = chase_retreat(false, 1260, 600, 135, 3.0, 1);
        assert(wolf_before.stops > 20);
        const auto wolf = chase_retreat(true, 1260, 600, 135, 3.0, 1);
        assert(wolf.stops == 0 && wolf.still_moving == 0 && wolf.worst_lag < 30);
        // The target's updates reach the server on every other tick only: a
        // tick its goal did not move keeps the last velocity, and is no stop.
        const auto gappy = chase_retreat(true, 630, 360, 215, 3.0, 2);
        assert(gappy.stops == 0 && gappy.still_moving == 0);
        // The target stops: the follower closes its room and stops there
        // once, arrived, after its goal has held still `settle_s`.
        {
            auto walk = start_walk(0, 0, 0, 615, 0, 630, 30, 215, 0);
            walk.follow = true;
            double goal = 615;
            int stops = 0;
            double stopped_at = -1, now = 0;
            for (int tick = 0; now < 4.0 && stops == 0; ++tick) {
                const double dt = ticks[tick % 5];
                now += dt;
                if (now < 2.0) goal += 360 * dt;
                aim_walk(walk, goal, 0, 0);
                const auto step = step_walk(walk, dt);
                if (step.stopped) {
                    ++stops;
                    assert(step.arrived && step.vx == 0);
                    stopped_at = now;
                }
            }
            assert(stops == 1 && std::abs(goal - walk.x - 215) < 1e-6);
            assert(stopped_at >= 2.0 + walk.settle_s - 0.05 && stopped_at < 2.0 + walk.settle_s + 0.2);
        }
        // A target that walks at the creature stops it at once: it is not
        // drawing away, so the walk arrives where it would have before.
        {
            auto walk = start_walk(0, 0, 0, 400, 0, 630, 30, 215, 0);
            walk.follow = true;
            bool stopped = false;
            for (int i = 0; i < 40 && !stopped; ++i) {
                aim_walk(walk, 400 - 3.0 * i, 0, 0);
                const auto step = step_walk(walk, 0.04);
                stopped = step.stopped && step.arrived;
            }
            assert(stopped);
        }
        std::cout << "A chase follows a target backing off with no stop, every update moving, and stops once it "
                     "holds still\n";
    }

    std::cout << "npc_walk: all checks passed\n";
    return 0;
}
