// A monster's decisions (world/npc_brain.h): noticing, chasing along the
// player's own path, stopping in reach, and leashing home.
#include "world/npc_brain.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <iostream>

using aoc::world::NpcBrain;
using aoc::world::NpcBrainConfig;
using aoc::world::NpcMind;
using aoc::world::NpcPoint;
using aoc::world::NpcSighting;

static bool near(double a, double b, double tolerance = 1e-6) { return std::abs(a - b) <= tolerance; }

int main() {
    // The default notices nobody further than 15 m, whatever its Blueprint
    // says, and never anyone when its Blueprint says zero.
    {
        NpcBrainConfig defaults;    // NPCPawn's 20 m radius, the 15 m cap
        NpcBrain brain({0, 0, 1000}, 0, defaults);
        assert(brain.aggro_cm() == 1500);
        std::map<std::string, NpcSighting> players{{"p", {{1600, 0, 1090}}}};
        brain.tick(0.1, players);
        assert(brain.mind() == NpcMind::Idle);
        players["p"].at.x = 1400;
        brain.tick(0.1, players);
        assert(brain.mind() == NpcMind::Chase);
        defaults.aggro_radius_cm = 0;
        assert(NpcBrain({0, 0, 1000}, 0, defaults).aggro_cm() == 0);
    }

    NpcBrainConfig config;          // NPCPawn: 20 m aggro, 140 m leash, 600 cm/s
    config.aggro_limit_cm = 2000;   // the scenarios below start further out
    config.half_height_cm = 50;     // a small creature
    const NpcPoint home{0, 0, 1000};

    // Nobody near: it stays put and sends nothing.
    {
        NpcBrain brain(home, 90, config);
        std::map<std::string, NpcSighting> players{{"far", {{5000, 0, 1090}}}};
        const auto step = brain.tick(0.1, players);
        assert(brain.mind() == NpcMind::Idle && !step.moved && !brain.moving());
    }

    // Inside 20 m: it takes the target and starts running at once.
    {
        NpcBrain brain(home, 0, config);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        const auto step = brain.tick(0.1, players);
        assert(step.aggro && step.started && step.moved);
        assert(brain.mind() == NpcMind::Chase && brain.target() == "p");
        // 2000 cm/s^2 for a tenth of a second: 200 cm/s, 20 cm covered.
        assert(near(brain.at().x, 20, 0.1) && near(brain.velocity().x, 200, 0.5) && near(brain.yaw_deg(), 0));
        // Its origin heads for its own half height above the player's ground:
        // 1090 - 96 + 50.
        assert(brain.at().z > 1000 && brain.at().z < 1044);
    }

    // Out of sight vertically, hidden, or dead: not noticed.
    {
        NpcBrain brain(home, 0, config);
        std::map<std::string, NpcSighting> players{
            {"above", {{100, 0, 1000 + 800}}},
            {"stealthed", {{100, 0, 1090}, true, true}},
            {"dead", {{100, 0, 1090}, false, false}}};
        brain.tick(0.1, players);
        assert(brain.mind() == NpcMind::Idle);
    }

    // A creature with no aggro radius ignores a player at its feet until hit.
    {
        auto passive = config;
        passive.aggro_radius_cm = 0;
        NpcBrain brain(home, 0, passive);
        std::map<std::string, NpcSighting> players{{"p", {{300, 0, 1090}}}};
        brain.tick(0.1, players);
        assert(brain.mind() == NpcMind::Idle);
        assert(brain.provoke("p") && brain.mind() == NpcMind::Chase);
        assert(!brain.provoke("q") && brain.target() == "p");   // busy already
    }

    // It runs until in reach, then stands facing the target.
    {
        NpcBrain brain(home, 0, config);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        bool stopped = false;
        for (int i = 0; i < 60 && !stopped; ++i) stopped = brain.tick(0.1, players).stopped;
        assert(stopped && !brain.moving());
        const double gap = 1500 - brain.at().x;
        assert(near(gap, brain.reach_cm(), 1.0));
        // Stopped short of it, most of the way down to that ground.
        assert(brain.at().z > 1035 && brain.at().z < 1044);
        const auto step = brain.tick(0.1, players);
        assert(step.in_reach && !step.started && brain.mind() == NpcMind::Chase);
        // Standing its ground with nothing changed says nothing.
        assert(!step.moved && !brain.tick(0.1, players).moved);
        // The target steps round it: it turns, and says so.
        players["p"].at = {brain.at().x, brain.at().y + 150, 1090};
        assert(brain.tick(0.1, players).moved && near(brain.yaw_deg(), 90, 1));
        // In reach it swings: after its wind-up, then every two seconds.
        std::vector<int> swings;
        for (int i = 0; i < 50; ++i)
            if (brain.tick(0.1, players).attack) swings.push_back(i);
        assert(swings.size() >= 2);
        assert(swings[1] - swings[0] == 20);
        // Killed mid-chase: it stays where it fell, thinking nothing.
        brain.stand_down();
        const double fell_at = brain.at().x;
        assert(brain.mind() == NpcMind::Idle && brain.target().empty() && !brain.moving());
        assert(near(brain.at().x, fell_at));
    }

    // A player who walks into it is not stood inside: it steps back to arm's
    // length and keeps facing them.
    {
        NpcBrain brain(home, 0, config);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        for (int i = 0; i < 60 && !brain.tick(0.1, players).in_reach; ++i) {}
        players["p"].at = {brain.at().x - 30, brain.at().y, 1090};   // right into it
        for (int i = 0; i < 20; ++i) brain.tick(0.1, players);
        const double gap = std::hypot(brain.at().x - players["p"].at.x, brain.at().y - players["p"].at.y);
        assert(gap >= brain.personal_space_cm() && gap <= brain.reach_cm());
        assert(near(std::abs(std::remainder(brain.yaw_deg() - 180.0, 360.0)), 0, 1));  // facing back at them
        assert(brain.mind() == NpcMind::Chase);
    }

    // Following the player's path: a player who ran round a corner is followed
    // round it, not through it.
    {
        auto tireless = config;     // no reset range or boredom in the way
        tireless.pursuit_limit_cm = 1e9;
        tireless.give_up_seconds = 1e9;
        NpcBrain brain(home, 0, tireless);
        std::map<std::string, NpcSighting> players{{"p", {{1000, 0, 1090}}}};
        brain.tick(0.1, players);
        // The player runs east to 3000, then north to (3000, 3000), faster
        // than the mob; the mob must pass near the corner.
        double best_to_corner = 1e9;
        for (int i = 0; i < 200; ++i) {
            const double t = i * 0.1;
            NpcPoint p = t < 2 ? NpcPoint{1000 + 1000 * t, 0, 1090}
                               : NpcPoint{3000, std::min(3000.0, 1000 * (t - 2)), 1090};
            players["p"].at = p;
            brain.tick(0.1, players);
            best_to_corner = std::min(best_to_corner, std::hypot(brain.at().x - 3000, brain.at().y));
        }
        assert(best_to_corner < 200);
        assert(brain.mind() == NpcMind::Chase);
    }

    // The trail, and the distance at which it is abandoned. The player walks
    // a U around something between them and ends four metres away. Following
    // the trail takes the mob out to x = 300 first; cutting straight across
    // keeps it near x = 0.
    //
    // Both are wanted, at different ranges: far out the trail is the only
    // thing standing in for a path, and close in a mob that retraces the
    // player's footsteps chases where they were and never arrives. The switch
    // is `direct_limit_cm`, so the test drives it from both sides.
    {
        std::vector<NpcPoint> route;
        for (int y = 0; y <= 400; y += 50) route.push_back({300, double(y), 1090});
        for (int x = 250; x >= 0; x -= 50) route.push_back({double(x), 400, 1090});
        const auto walk_the_u = [&](double direct_limit_cm) {
            auto tireless = config;
            tireless.give_up_seconds = 1e9;
            tireless.direct_limit_cm = direct_limit_cm;
            NpcBrain brain(home, 0, tireless);
            std::map<std::string, NpcSighting> players{{"p", {{300, 0, 1090}}}};
            brain.tick(0.1, players);
            double furthest_x = 0;
            for (size_t i = 0; i < 80; ++i) {
                players["p"].at = route[std::min(i * 3, route.size() - 1)];   // faster than it runs
                brain.tick(0.1, players);
                furthest_x = std::max(furthest_x, brain.at().x);
            }
            return furthest_x;
        };
        // Beyond the switch: round the obstacle, not through it.
        assert(walk_the_u(0) > 200);
        // Inside it: straight at them, which is what makes a mob arrive.
        assert(walk_the_u(1000) < 200);
    }

    // Pulled too far: it leashes, runs home along its footsteps, and is idle
    // again facing the way it spawned.
    {
        auto short_leash = config;
        short_leash.leash_distance_cm = 3000;
        NpcBrain brain(home, 45, short_leash);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        bool leashed = false;
        for (int i = 0; i < 200 && !leashed; ++i) {
            players["p"].at.x += 70;      // faster than 600 cm/s
            leashed = brain.tick(0.1, players).leashed;
        }
        assert(leashed && brain.mind() == NpcMind::Return && brain.target().empty());
        bool home_again = false;
        for (int i = 0; i < 200 && !home_again; ++i) home_again = brain.tick(0.1, players).home;
        assert(home_again && brain.mind() == NpcMind::Idle && !brain.moving());
        assert(near(brain.at().x, 0) && near(brain.at().y, 0) && near(brain.at().z, 1000));
        assert(near(brain.yaw_deg(), 45));
    }

    // The Blueprints' 140 m leash is not what it runs: 60 m from home it
    // gives up, even on a target it could still see. The eight-second rule
    // would end this chase first, so it is lifted to leave the distance on
    // its own.
    {
        auto patient = config;
        patient.give_up_seconds = 1e9;
        NpcBrain brain(home, 0, patient);
        assert(brain.leash_cm() == 6000);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        double furthest = 0;
        bool leashed = false;
        for (int i = 0; i < 400 && !leashed; ++i) {
            players["p"].at.x += 70;
            leashed = brain.tick(0.1, players).leashed;
            furthest = std::max(furthest, brain.at().x);
        }
        assert(leashed && furthest > 5900 && furthest < 6200);
    }

    // It walks a slope rather than climbing a cliff: a target directly above
    // it is approached at a walkable grade, not risen to.
    {
        auto climber = config;
        climber.aggro_limit_cm = 1e9;
        climber.vertical_tolerance_cm = 1e9;   // it can see up the cliff
        NpcBrain brain(home, 0, climber);
        // Ten metres out and twenty metres up -- a sheer face.
        std::map<std::string, NpcSighting> players{{"p", {{1000, 0, 3000}}}};
        double flat = 0, rise = 0;
        for (int i = 0; i < 40; ++i) {
            brain.tick(0.1, players);
            flat = std::hypot(brain.at().x - home.x, brain.at().y - home.y);
            rise = brain.at().z - home.z;
        }
        assert(flat > 0);
        assert(rise <= flat * NpcBrain::kWalkableSlope + 1e-6);
        // And its replicated velocity is flat whatever the ground did.
        assert(near(brain.velocity().z, 0));
    }

    // A chase that goes nowhere is given up: eight seconds without reaching
    // the target, unless the target keeps hitting it.
    {
        auto patient = config;
        patient.pursuit_limit_cm = 1e9;
        patient.leash_distance_cm = 1e9;
        NpcBrain brain(home, 0, patient);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        brain.tick(0.1, players);
        // Kept exactly out of reach, and hit every second up to four seconds in.
        int ticks = 0;
        bool leashed = false;
        for (; ticks < 300 && !leashed; ++ticks) {
            players["p"].at.x = brain.at().x + 1000;
            if (ticks < 50 && ticks % 10 == 0) brain.provoke("p");
            leashed = brain.tick(0.1, players).leashed;
        }
        // The last hit at four seconds, then the twenty of nothing that a
        // chase now gets before it is given up.
        assert(leashed && ticks > 235 && ticks < 245);
    }

    // Its target vanishing -- logged out, or into stealth -- sends it home too.
    {
        NpcBrain brain(home, 0, config);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        // Far enough out that one tick does not already carry it home.
        for (int i = 0; i < 8; ++i) brain.tick(0.1, players);
        players["p"].hidden = true;
        assert(brain.tick(0.1, players).leashed && brain.mind() == NpcMind::Return);
        // And on the way home it will not take anyone new.
        players["q"] = {{brain.at().x + 100, 0, 1090}};
        brain.tick(0.1, players);
        assert(brain.mind() == NpcMind::Return);
    }

    // A reset puts it back on its spawn point at once.
    {
        NpcBrain brain(home, 10, config);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        for (int i = 0; i < 5; ++i) brain.tick(0.1, players);
        brain.reset();
        assert(brain.mind() == NpcMind::Idle && !brain.moving() && near(brain.at().x, 0) &&
               near(brain.yaw_deg(), 10));
    }

    // One that shoots stays where it is while its target is in range, and
    // shoots from there: the archer that walked up and loosed its bow
    // point-blank (reported live 2026-09-22).
    {
        auto archer = config;
        archer.attack_range_cm = 2000;
        NpcBrain brain(home, 0, archer);
        std::map<std::string, NpcSighting> players{{"p", {{1500, 0, 1090}}}};
        int shots = 0;
        for (int i = 0; i < 30; ++i) {
            const auto step = brain.tick(0.1, players);
            assert(step.in_reach);
            shots += step.attack;
        }
        assert(shots >= 1 && near(brain.at().x, 0) && !brain.moving());
        assert(brain.mind() == NpcMind::Chase);

        // The target backs off to 30 m along the ground: it follows their
        // trail only until they are back in range, and stops 20 m short.
        for (int i = 0; i < 150; ++i) {
            players["p"].at.x = std::min(3000.0, players["p"].at.x + 60);
            brain.tick(0.1, players);
        }
        const double gap = players["p"].at.x - brain.at().x;
        assert(!brain.moving() && gap <= 2000 && gap > 1800);
        assert(brain.mind() == NpcMind::Chase);
    }

    // A player who walks up to it is still shot, and it steps back off them
    // as a melee mob does.
    {
        auto archer = config;
        archer.attack_range_cm = 2000;
        NpcBrain brain(home, 0, archer);
        std::map<std::string, NpcSighting> players{{"p", {{40, 0, 1090}}}};
        for (int i = 0; i < 20; ++i) brain.tick(0.1, players);
        assert(std::abs(brain.at().x - 40) >= brain.personal_space_cm() - 1);
    }

    // Held and slowed. A root holds it where it stands -- one caught at a run
    // stops, and says so -- and freed, it runs again. A snare's -0.25 moves
    // it at three quarters of a run: 450 cm/s against 600. Nothing read a
    // monster's effects before, so a rooted mob ran on at full speed.
    {
        std::map<std::string, NpcSighting> players{{"p", {{1900, 0, 1090}}}};
        NpcBrain free(home, 0, config), snared(home, 0, config), rooted(home, 0, config);
        snared.restrain(false, 0.75);
        for (int i = 0; i < 10; ++i) {
            free.tick(0.1, players);
            snared.tick(0.1, players);
        }
        assert(near(free.velocity().x, 600, 1) && near(snared.velocity().x, 450, 1));
        assert(snared.at().x < free.at().x);

        rooted.tick(0.1, players);
        rooted.tick(0.1, players);
        assert(rooted.moving());
        const auto where = rooted.at();
        rooted.restrain(true, 1.0);
        const auto stop = rooted.tick(0.1, players);
        assert(stop.moved && !rooted.moving() && rooted.held());
        for (int i = 0; i < 10; ++i) rooted.tick(0.1, players);
        assert(near(rooted.at().x, where.x) && near(rooted.at().y, where.y));
        rooted.restrain(false, 1.0);
        for (int i = 0; i < 3; ++i) rooted.tick(0.1, players);
        assert(rooted.at().x > where.x);
    }

    std::cout << "npc brain: notice, chase along the trail, reach, range, leash and reset verified\n";
    return 0;
}
