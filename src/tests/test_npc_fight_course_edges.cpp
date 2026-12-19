// Edge cases and exact branch boundaries for NPC fight course reading.
#include "world/npc_fight_course.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::world::Contender;
using aoc::world::FightCourse;
using aoc::world::FightRead;
using aoc::world::NpcAggro;
using aoc::world::NpcIntelligence;
using aoc::world::NpcLeash;
using aoc::world::read_fight;

namespace {

using Clock = NpcAggro::Clock;

NpcIntelligence make_temper() {
    NpcIntelligence temper;
    temper.read = true;
    temper.aggro_radius_cm = 2000.0;
    temper.sight_vertical_cm = 650.0;
    temper.leash_distance_cm = 14000.0;
    temper.threat_cooldown_seconds = 2.0;
    return temper;
}

constexpr double kLeashDelaySeconds = 0.1;

}  // namespace

int main() {
    const Clock::time_point t0 = Clock::time_point{} + std::chrono::seconds(1000);

    // 1. Aggro radius flat ground distance boundary (hypot <= 2000 cm)
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };

        // Just inside / on limit (2000.0 cm)
        const std::vector<Contender> inside{Contender{"p_on_radius", 2000.0, 0.0, 0.0, true}};
        const auto read_in = read_fight(aggro, leash, 0x1001, temper, 0.0, 0.0, 0.0, inside, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read_in.course == FightCourse::Fight);
        assert(read_in.who == &inside.front());
        assert(read_in.who->key == "p_on_radius");

        // Just outside limit (2000.1 cm)
        const std::vector<Contender> outside{Contender{"p_out_radius", 2000.1, 0.0, 0.0, true}};
        const auto read_out = read_fight(aggro, leash, 0x1002, temper, 0.0, 0.0, 0.0, outside, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read_out.course == FightCourse::WalkHome);
        assert(read_out.who == nullptr);
    }

    // 2. Sight vertical tolerance boundaries (+650 cm, -650 cm, and zero tolerance)
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };

        // Positive vertical limit (+650.0 cm)
        const std::vector<Contender> z_in{Contender{"z_pos_in", 0.0, 0.0, 650.0, true}};
        const auto read_z_in = read_fight(aggro, leash, 0x1003, temper, 0.0, 0.0, 0.0, z_in, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read_z_in.course == FightCourse::Fight);
        assert(read_z_in.who == &z_in.front());

        // Just outside positive vertical limit (+650.1 cm)
        const std::vector<Contender> z_out{Contender{"z_pos_out", 0.0, 0.0, 650.1, true}};
        const auto read_z_out = read_fight(aggro, leash, 0x1004, temper, 0.0, 0.0, 0.0, z_out, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read_z_out.course == FightCourse::WalkHome);
        assert(read_z_out.who == nullptr);

        // Negative vertical limit (-650.0 cm)
        const std::vector<Contender> z_neg_in{Contender{"z_neg_in", 0.0, 0.0, -650.0, true}};
        const auto read_z_neg_in = read_fight(aggro, leash, 0x1005, temper, 0.0, 0.0, 0.0, z_neg_in, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read_z_neg_in.course == FightCourse::Fight);
        assert(read_z_neg_in.who == &z_neg_in.front());

        // Just outside negative vertical limit (-650.1 cm)
        const std::vector<Contender> z_neg_out{Contender{"z_neg_out", 0.0, 0.0, -650.1, true}};
        const auto read_z_neg_out = read_fight(aggro, leash, 0x1006, temper, 0.0, 0.0, 0.0, z_neg_out, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read_z_neg_out.course == FightCourse::WalkHome);
        assert(read_z_neg_out.who == nullptr);

        // Sight vertical tolerance == 0 skips vertical check
        auto zero_vert_temper = temper;
        zero_vert_temper.sight_vertical_cm = 0.0;
        const std::vector<Contender> z_tall{Contender{"z_tall", 500.0, 0.0, 5000.0, true}};
        const auto read_tall = read_fight(aggro, leash, 0x1007, zero_vert_temper, 0.0, 0.0, 0.0, z_tall, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read_tall.course == FightCourse::Fight);
        assert(read_tall.who == &z_tall.front());
    }

    // 3. Hate map tie-breaker prefers lexicographically smaller key
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };

        // Test pair 1: "alice" vs "bob" with identical hate
        const uint64_t actor1 = 0x1010;
        aggro.add_hate(actor1, "bob", 50.0f, 50.0f);
        aggro.add_hate(actor1, "alice", 50.0f, 50.0f);
        const std::vector<Contender> pair1{Contender{"bob", 100.0, 0.0, 0.0, true}, Contender{"alice", 100.0, 0.0, 0.0, true}};
        const auto read1 = read_fight(aggro, leash, actor1, temper, 0.0, 0.0, 0.0, pair1, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read1.course == FightCourse::Fight);
        assert(read1.who != nullptr);
        assert(read1.who->key == "alice");

        // Test pair 2: "charlie" vs "bravo" with identical hate
        const uint64_t actor2 = 0x1011;
        aggro.add_hate(actor2, "charlie", 40.0f, 60.0f);
        aggro.add_hate(actor2, "bravo", 70.0f, 30.0f);
        const std::vector<Contender> pair2{Contender{"charlie", 100.0, 0.0, 0.0, true}, Contender{"bravo", 100.0, 0.0, 0.0, true}};
        const auto read2 = read_fight(aggro, leash, actor2, temper, 0.0, 0.0, 0.0, pair2, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read2.course == FightCourse::Fight);
        assert(read2.who != nullptr);
        assert(read2.who->key == "bravo");
    }

    // 4. Hate map ordering compares sum of damage and threat columns
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1012;

        // p_threat (10 dmg + 95 threat = 105 total) beats p_damage (100 dmg + 0 threat = 100 total)
        aggro.add_hate(actor, "p_threat", 10.0f, 95.0f);
        aggro.add_hate(actor, "p_damage", 100.0f, 0.0f);
        const std::vector<Contender> contenders{Contender{"p_damage", 100.0, 0.0, 0.0, true}, Contender{"p_threat", 100.0, 0.0, 0.0, true}};
        const auto read1 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, contenders, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read1.course == FightCourse::Fight);
        assert(read1.who != nullptr);
        assert(read1.who->key == "p_threat");

        // Adding 10 more damage to p_damage raises its total to 110 > 105
        aggro.add_hate(actor, "p_damage", 10.0f, 0.0f);
        // Force threat cooldown expiration
        const auto t_later = t0 + std::chrono::seconds(3);
        const auto read2 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, contenders, t_later, true, true, perceives, kLeashDelaySeconds);
        assert(read2.course == FightCourse::Fight);
        assert(read2.who != nullptr);
        assert(read2.who->key == "p_damage");
    }

    // 5. Threat cooldown keeps current target until exact duration has elapsed
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();  // threat_cooldown_seconds = 2.0 (2000 ms)
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1013;

        aggro.add_hate(actor, "target_orig", 100.0f, 0.0f);
        const std::vector<Contender> world{Contender{"target_orig", 100.0, 0.0, 0.0, true},
                                           Contender{"target_new", 100.0, 0.0, 0.0, true}};

        // Pick initial target at t0
        const auto r0 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t0, true, true, perceives, kLeashDelaySeconds);
        assert(r0.who != nullptr && r0.who->key == "target_orig");

        // Higher hate contender joins
        aggro.add_hate(actor, "target_new", 500.0f, 0.0f);

        // At 1999 ms, since < wait (1999 ms < 2000 ms), target_orig is kept
        const auto t_before = t0 + std::chrono::milliseconds(1999);
        const auto r_before = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t_before, true, true, perceives, kLeashDelaySeconds);
        assert(r_before.who != nullptr && r_before.who->key == "target_orig");

        // At 2000 ms, since < wait is false, target switches to target_new
        const auto t_exact = t0 + std::chrono::milliseconds(2000);
        const auto r_exact = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t_exact, true, true, perceives, kLeashDelaySeconds);
        assert(r_exact.who != nullptr && r_exact.who->key == "target_new");
    }

    // 6. Hate entry prune boundary in 3D (Pythagorean triple 9600^2 + 12800^2 = 16000^2)
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1014;

        // Exactly on 16000.0 cm reach: kept and fought
        aggro.add_hate(actor, "p_border", 50.0f, 0.0f);
        const std::vector<Contender> world_in{Contender{"p_border", 9600.0, 12800.0, 0.0, true}};
        const auto read_in = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world_in, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read_in.course == FightCourse::Fight);
        assert(read_in.who != nullptr && read_in.who->key == "p_border");
        assert(aggro.find(actor)->hate.count("p_border") == 1);

        // Just outside 16000.0 cm reach (9600^2 + 12801^2 > 16000^2): pruned from hate map
        const std::vector<Contender> world_out{Contender{"p_border", 9600.0, 12801.0, 0.0, true}};
        const auto read_out = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world_out, t0 + std::chrono::milliseconds(20),
                                         true, true, perceives, kLeashDelaySeconds);
        assert(read_out.course == FightCourse::Stand);
        assert(read_out.who == nullptr);
        assert(aggro.find(actor)->hate.empty());
    }

    // 7. Leash target distance strictly greater than leash distance (> 14000 cm)
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();  // leash_distance_cm = 14000.0
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1015;

        // Target at exactly 14000.0 cm: distance > 14000.0 is false, does not leash even after delay
        aggro.add_hate(actor, "kiter", 50.0f, 0.0f);
        const std::vector<Contender> at_limit{Contender{"kiter", 14000.0, 0.0, 0.0, true}};
        const auto r0 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, at_limit, t0, true, true, perceives, kLeashDelaySeconds);
        assert(r0.course == FightCourse::Fight);
        const auto r_later = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, at_limit, t0 + std::chrono::milliseconds(200),
                                        false, false, perceives, kLeashDelaySeconds);
        assert(r_later.course == FightCourse::Fight);
        assert(!leash.leashing(actor));

        // Target at 14001.0 cm: distance > 14000.0 is true, triggers and leashes once delay runs
        const std::vector<Contender> past_limit{Contender{"kiter", 14001.0, 0.0, 0.0, true}};
        const auto t_start = t0 + std::chrono::milliseconds(300);
        const auto r_trigger = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, past_limit, t_start, false, false, perceives, kLeashDelaySeconds);
        assert(r_trigger.course == FightCourse::Fight);
        const auto t_commit = t_start + std::chrono::milliseconds(100);
        const auto r_commit = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, past_limit, t_commit, false, false, perceives, kLeashDelaySeconds);
        assert(r_commit.course == FightCourse::Leash);
        assert(r_commit.who == nullptr);
        assert(leash.leashing(actor));
    }

    // 8. Leash point distance greater than or equal to leash distance (>= 14000 cm)
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();  // leash_distance_cm = 14000.0
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1016;

        // Fight begins at origin (0, 0, 0)
        aggro.add_hate(actor, "tank", 50.0f, 0.0f);
        const std::vector<Contender> world0{Contender{"tank", 0.0, 0.0, 0.0, true}};
        const auto r0 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world0, t0, true, true, perceives, kLeashDelaySeconds);
        assert(r0.course == FightCourse::Fight);

        // Creature moved to 13999.0 cm: distance >= 14000.0 is false, does not leash
        const std::vector<Contender> world_near{Contender{"tank", 13999.0, 0.0, 0.0, true}};
        const auto r_near = read_fight(aggro, leash, actor, temper, 13999.0, 0.0, 0.0, world_near,
                                       t0 + std::chrono::milliseconds(200), false, false, perceives, kLeashDelaySeconds);
        assert(r_near.course == FightCourse::Fight);
        assert(!leash.leashing(actor));

        // Creature moved to 14000.0 cm: distance >= 14000.0 is true, triggers and leashes after delay
        const std::vector<Contender> world_exact{Contender{"tank", 14000.0, 0.0, 0.0, true}};
        const auto t_start = t0 + std::chrono::milliseconds(300);
        const auto r_trig = read_fight(aggro, leash, actor, temper, 14000.0, 0.0, 0.0, world_exact, t_start,
                                       false, false, perceives, kLeashDelaySeconds);
        assert(r_trig.course == FightCourse::Fight);
        const auto t_commit = t_start + std::chrono::milliseconds(100);
        const auto r_commit = read_fight(aggro, leash, actor, temper, 14000.0, 0.0, 0.0, world_exact, t_commit,
                                         false, false, perceives, kLeashDelaySeconds);
        assert(r_commit.course == FightCourse::Leash);
        assert(r_commit.who == nullptr);
        assert(leash.leashing(actor));
    }

    // 9. Leash delay exact boundary (0.1 s = 100 ms) and trigger interruption reset
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1017;

        aggro.add_hate(actor, "dancer", 50.0f, 0.0f);
        const std::vector<Contender> out_world{Contender{"dancer", 15000.0, 0.0, 0.0, true}};
        const std::vector<Contender> in_world{Contender{"dancer", 1000.0, 0.0, 0.0, true}};

        // Start trigger at t0 (target at 15000 cm)
        const auto r0 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, out_world, t0, true, true, perceives, kLeashDelaySeconds);
        assert(r0.course == FightCourse::Fight);

        // At 99 ms: delay not met (99 ms < 100 ms)
        const auto r_99 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, out_world, t0 + std::chrono::milliseconds(99),
                                     false, false, perceives, kLeashDelaySeconds);
        assert(r_99.course == FightCourse::Fight);
        assert(!leash.leashing(actor));

        // Dancer steps inside leash at 50 ms in fresh fight to test interruption
        NpcAggro aggro2;
        NpcLeash leash2;
        const uint64_t actor2 = 0x1018;
        aggro2.add_hate(actor2, "dancer", 50.0f, 0.0f);
        read_fight(aggro2, leash2, actor2, temper, 0.0, 0.0, 0.0, out_world, t0, true, true, perceives, kLeashDelaySeconds);

        // At t0 + 50 ms: steps back inside -> trigger cleared
        const auto r_reset = read_fight(aggro2, leash2, actor2, temper, 0.0, 0.0, 0.0, in_world, t0 + std::chrono::milliseconds(50),
                                        false, false, perceives, kLeashDelaySeconds);
        assert(r_reset.course == FightCourse::Fight);

        // At t0 + 100 ms: still inside, does not leash despite 100 ms total elapsed
        const auto r_safe = read_fight(aggro2, leash2, actor2, temper, 0.0, 0.0, 0.0, in_world, t0 + std::chrono::milliseconds(100),
                                       false, false, perceives, kLeashDelaySeconds);
        assert(r_safe.course == FightCourse::Fight);
        assert(!leash2.leashing(actor2));

        // At t0 + 120 ms: steps back out -> trigger re-arms
        const auto t_rearm = t0 + std::chrono::milliseconds(120);
        read_fight(aggro2, leash2, actor2, temper, 0.0, 0.0, 0.0, out_world, t_rearm, false, false, perceives, kLeashDelaySeconds);

        // At t_rearm + 50 ms: only 50 ms into second trigger, does not leash
        const auto r_wait = read_fight(aggro2, leash2, actor2, temper, 0.0, 0.0, 0.0, out_world, t_rearm + std::chrono::milliseconds(50),
                                       false, false, perceives, kLeashDelaySeconds);
        assert(r_wait.course == FightCourse::Fight);

        // At t_rearm + 100 ms: full 100 ms second wait reached -> commits to Leash
        const auto r_done = read_fight(aggro2, leash2, actor2, temper, 0.0, 0.0, 0.0, out_world, t_rearm + std::chrono::milliseconds(100),
                                       false, false, perceives, kLeashDelaySeconds);
        assert(r_done.course == FightCourse::Leash);
        assert(leash2.leashing(actor2));
    }

    // 10. Non-scanning fallback re-pick forces notice = false and does not notice strangers
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1019;

        // Begin fight with target_a; stranger is in world within aggro radius (300 cm)
        aggro.add_hate(actor, "target_a", 50.0f, 0.0f);
        std::vector<Contender> world{Contender{"target_a", 500.0, 0.0, 0.0, true},
                                     Contender{"stranger", 300.0, 0.0, 0.0, true}};

        // Scan tick with notice = false keeps stranger off hate map
        const auto r0 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t0, true, false, perceives, kLeashDelaySeconds);
        assert(r0.who != nullptr && r0.who->key == "target_a");
        assert(aggro.find(actor)->hate.count("stranger") == 0);

        // On non-scanning tick, target_a dies; caller passes notice = true
        world[0].alive = false;
        const auto r_fallback = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t0 + std::chrono::milliseconds(20),
                                           false, true, perceives, kLeashDelaySeconds);
        // Fallback re-pick forces notice = false: stranger was NOT added, hate is empty, stands
        assert(r_fallback.course == FightCourse::Stand);
        assert(r_fallback.who == nullptr);
        assert(aggro.find(actor)->hate.empty());
        assert(aggro.find(actor)->hate.count("stranger") == 0);
    }

    // 11. Already leashing creature immediately returns Leash and ignores new hate/strangers
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1020;

        // Force leashing state
        leash.begin_fight(actor, 0.0, 0.0, 0.0);
        const aoc::world::NpcLeashRule rule{temper.leash_distance_cm, kLeashDelaySeconds};
        leash.tick(actor, rule, 0.0, 0.0, 0.0, nullptr, t0);
        leash.tick(actor, rule, 0.0, 0.0, 0.0, nullptr, t0 + std::chrono::milliseconds(100));
        assert(leash.leashing(actor));

        // Add massive hate and calming flag
        aggro.add_hate(actor, "attacker", 10000.0f, 10000.0f);
        aggro.fight(actor).calming = true;
        const std::vector<Contender> world{Contender{"attacker", 100.0, 0.0, 0.0, true}};

        const auto r_leash = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t0 + std::chrono::milliseconds(200),
                                        true, true, perceives, kLeashDelaySeconds);
        assert(r_leash.course == FightCourse::Leash);
        assert(r_leash.who == nullptr);
    }

    // 12. Empty hate map with no leash point walks home, but with leash point stands
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };

        // Actor with no hate and no leash point: WalkHome
        const uint64_t actor_empty = 0x1021;
        const std::vector<Contender> empty_world{};
        const auto r_walk = read_fight(aggro, leash, actor_empty, temper, 0.0, 0.0, 0.0, empty_world, t0, true, true, perceives, kLeashDelaySeconds);
        assert(r_walk.course == FightCourse::WalkHome);
        assert(r_walk.who == nullptr);

        // Actor who had hate and started fight, but contender was forgotten: Stand
        const uint64_t actor_forgot = 0x1022;
        aggro.add_hate(actor_forgot, "leaving", 10.0f, 0.0f);
        const std::vector<Contender> world{Contender{"leaving", 100.0, 0.0, 0.0, true}};
        read_fight(aggro, leash, actor_forgot, temper, 0.0, 0.0, 0.0, world, t0, true, true, perceives, kLeashDelaySeconds);
        assert(leash.point(actor_forgot) != nullptr);

        aggro.forget_player("leaving");
        assert(aggro.find(actor_forgot)->hate.empty());

        const auto r_stand = read_fight(aggro, leash, actor_forgot, temper, 0.0, 0.0, 0.0, empty_world,
                                        t0 + std::chrono::milliseconds(20), false, false, perceives, kLeashDelaySeconds);
        assert(r_stand.course == FightCourse::Stand);
        assert(r_stand.who == nullptr);
    }

    // 13. Unread temper prunes hate map on choose; zero leash distance never triggers distance leash
    {
        NpcAggro aggro;
        NpcLeash leash;
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };

        // Unread temper: choose prunes all entries
        auto unread_temper = make_temper();
        unread_temper.read = false;
        const uint64_t actor_unread = 0x1023;
        aggro.add_hate(actor_unread, "target", 50.0f, 0.0f);
        const std::vector<Contender> world{Contender{"target", 100.0, 0.0, 0.0, true}};
        const auto r_unread = read_fight(aggro, leash, actor_unread, unread_temper, 0.0, 0.0, 0.0, world, t0, true, true, perceives, kLeashDelaySeconds);
        assert(r_unread.course == FightCourse::Stand);
        assert(r_unread.who == nullptr);
        assert(aggro.find(actor_unread)->hate.empty());

        // Zero leash distance: never triggers distance-based leash
        auto no_leash_temper = make_temper();
        no_leash_temper.leash_distance_cm = 0.0;
        const uint64_t actor_no_leash = 0x1024;
        aggro.add_hate(actor_no_leash, "distant", 50.0f, 0.0f);
        const std::vector<Contender> distant_world{Contender{"distant", 15000.0, 0.0, 0.0, true}};
        const auto r_no_leash = read_fight(aggro, leash, actor_no_leash, no_leash_temper, 0.0, 0.0, 0.0, distant_world,
                                           t0, true, true, perceives, kLeashDelaySeconds);
        assert(r_no_leash.course == FightCourse::Fight);
        assert(r_no_leash.who != nullptr && r_no_leash.who->key == "distant");
        const auto r_no_leash_later = read_fight(aggro, leash, actor_no_leash, no_leash_temper, 0.0, 0.0, 0.0, distant_world,
                                                 t0 + std::chrono::milliseconds(500), false, false, perceives, kLeashDelaySeconds);
        assert(r_no_leash_later.course == FightCourse::Fight);
        assert(!leash.leashing(actor_no_leash));
    }

    // 14. FightRead::who returns exact pointer to the matching Contender element
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1025;

        const std::vector<Contender> world{
            Contender{"c0", 100.0, 10.0, 0.0, true},
            Contender{"c1", 200.0, 20.0, 0.0, true},
            Contender{"c2", 300.0, 30.0, 0.0, true},
        };
        aggro.add_hate(actor, "c1", 100.0f, 0.0f);

        const auto read = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t0, true, true, perceives, kLeashDelaySeconds);
        assert(read.course == FightCourse::Fight);
        assert(read.who == &world[1]);
        assert(read.who->key == "c1");
        assert(read.who->x_cm == 200.0);
        assert(read.who->y_cm == 20.0);
    }

    // 15. Leash point is recorded on first fight tick and remains immutable when creature moves
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1026;

        aggro.add_hate(actor, "foe", 10.0f, 0.0f);
        const std::vector<Contender> world{Contender{"foe", 50.0, 0.0, 0.0, true}};

        // Tick 1 at (111.0, 222.0, 333.0)
        read_fight(aggro, leash, actor, temper, 111.0, 222.0, 333.0, world, t0, true, true, perceives, kLeashDelaySeconds);
        const auto* pt = leash.point(actor);
        assert(pt != nullptr);
        assert(pt->x_cm == 111.0);
        assert(pt->y_cm == 222.0);
        assert(pt->z_cm == 333.0);

        // Tick 2 moved to (777.0, 888.0, 999.0)
        read_fight(aggro, leash, actor, temper, 777.0, 888.0, 999.0, world, t0 + std::chrono::milliseconds(20),
                   true, true, perceives, kLeashDelaySeconds);
        assert(leash.point(actor) == pt);
        assert(pt->x_cm == 111.0);
        assert(pt->y_cm == 222.0);
        assert(pt->z_cm == 333.0);
    }

    // 16. Non-scanning tick with valid usable target preserves target despite new higher-hate contender
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1027;

        aggro.add_hate(actor, "target1", 10.0f, 0.0f);
        const std::vector<Contender> world{Contender{"target1", 100.0, 0.0, 0.0, true},
                                           Contender{"target2", 100.0, 0.0, 0.0, true}};

        // Scan tick picks target1
        const auto r1 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t0, true, true, perceives, kLeashDelaySeconds);
        assert(r1.who != nullptr && r1.who->key == "target1");

        // target2 adds massive hate between scans
        aggro.add_hate(actor, "target2", 9999.0f, 9999.0f);

        // Non-scanning tick keeps target1 because target1 is still usable
        const auto r2 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t0 + std::chrono::milliseconds(20),
                                   false, false, perceives, kLeashDelaySeconds);
        assert(r2.course == FightCourse::Fight);
        assert(r2.who != nullptr && r2.who->key == "target1");
    }

    // 17. An evade drops the only player on the map (docs/creature-ai.md):
    // still inside the aggro radius, they are not noticed back on while the
    // ignore holds, so the fight stands for the leash's delay and then
    // leashes on its own no-target trigger -- home and whole again.
    {
        NpcAggro aggro;
        NpcLeash leash;
        const auto temper = make_temper();
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        const uint64_t actor = 0x1028;
        aggro.add_hate(actor, "ledge", 10.0f, 0.0f);
        const std::vector<Contender> world{Contender{"ledge", 100.0, 0.0, 400.0, true}};
        const auto r1 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world, t0, true, true, perceives,
                                   kLeashDelaySeconds);
        assert(r1.course == FightCourse::Fight && r1.who && r1.who->key == "ledge");
        assert(leash.point(actor));

        aggro.drop_target(actor, "ledge");
        aggro.ignore_noticing(actor, "ledge", t0 + std::chrono::seconds(15));
        const auto r2 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world,
                                   t0 + std::chrono::milliseconds(20), true, true, perceives, kLeashDelaySeconds);
        assert(r2.course == FightCourse::Stand && r2.who == nullptr);
        const auto r3 = read_fight(aggro, leash, actor, temper, 0.0, 0.0, 0.0, world,
                                   t0 + std::chrono::milliseconds(130), true, true, perceives, kLeashDelaySeconds);
        assert(r3.course == FightCourse::Leash);
        assert(leash.cause(actor) == aoc::world::LeashCause::NoTarget);
    }

    std::cout << "npc fight course edges: aggro radius boundaries, sight vertical tolerance, hate tie-breakers, "
              << "threat cooldown edges, 3D hate reach prune, leash distance/delay exact boundaries, and "
              << "non-scanning fallback notice semantics\n";
    return 0;
}
