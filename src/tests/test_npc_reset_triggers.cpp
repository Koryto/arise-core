// What takes a creature out of a fight and walks it home when the people it is
// fighting go (world/npc_fight_course.h, docs/creature-leash.md), for a whole
// party rather than one player. test_npc_fight_course holds each loss on its
// own with two players; this holds the chain: three hated players, one gone
// after another, and the creature turning to the next one on its hate map
// each time -- no reset while anybody is left -- until the last goes and the
// leash takes it home through the point its fight began at (a target that
// walks out of range is one of the ways the last member goes; the exact edges of
// that range, 14000 cm from the target and from the point, are
// test_npc_fight_course_edges' 7 and 8).
//
// Driven with no server, the way `GameServer::tick_npc_attacks` drives it:
// one `read_fight` per tick, a scanning pass every eighth, the creature on
// the goblin's own numbers (NPCPawn's 2000 cm of aggro, 14000 cm of
// LeashDistance, two seconds of threat cooldown; ST_Goblin's 0.1 s
// LeashTransition delay). What a player's going does to the world is what the
// server does:
//
//  * dies: `contender_of` reports the corpse as not alive
//    (npc_attacks.inl:606-610) and `settle_player_death` takes the player off
//    every hate map (`NpcAggro::forget_player`, game_server.cpp:6618). The
//    creature's tick can come before the settle, so both orders are run.
//    Retail's own prune drops an entry whose target IsDead
//    (protocol notes).
//  * logs out: `forget_connection` erases the client, so it is no longer in
//    the world the tick builds (npc_attacks.inl:1172), and takes the player off
//    every map (connection_teardown.cpp:55).
//  * walks out of range: the position the tick reads is the client's live one
//    (npc_attacks.inl:607); past the class's LeashDistance the leash commits
//    (PastTarget), past the hate map's own 16000 cm the entry is pruned
//    (client_routine.txt:11-13) and the leash commits for want of a target.
//
// A teleport is none of these on its own. `teleport_player` writes the new
// `position_current` and tells the trade service (emberspring_service.cpp:
// 14-73, game_server.h:1822) and nothing else: no hate is dropped for it, so
// a creature reacts to one only as it does to any other distance -- by the
// last rule above, for a jump of more than 14000 cm. A short teleport leaves
// the fight as it was. test_npc_reset_pins holds the call sites.
#undef NDEBUG
#include "world/npc_fight_course.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

using aoc::world::Contender;
using aoc::world::FightCourse;
using aoc::world::FightRead;
using aoc::world::LeashCause;
using aoc::world::NpcAggro;
using aoc::world::NpcIntelligence;
using aoc::world::NpcLeash;
using aoc::world::NpcLeashPoint;
using Clock = std::chrono::steady_clock;

namespace {

constexpr uint64_t kGoblin = 0x1000;
// ST_Goblin's own LeashTransition Delay Task (`kLeashDelaySeconds`,
// net/game_server/npc_movement.inl).
constexpr double kDelaySeconds = 0.1;

NpcIntelligence goblin() {
    NpcIntelligence temper;
    temper.read = true;
    temper.aggro_radius_cm = 2000;
    temper.sight_vertical_cm = 650;
    temper.leash_distance_cm = 14000;
    temper.threat_cooldown_seconds = 2;
    return temper;
}

// The tick periods the combat loop runs at: its 16 ms sleep alone, and the
// ~25-30 ms the live logs' "ms lag" figures show.
const std::vector<int> kPeriodsMs{16, 25, 33};

// One creature, the players around it, and the combat loop's clock.
struct Fight {
    NpcAggro aggro;
    NpcLeash leash;
    NpcIntelligence temper = goblin();
    std::vector<Contender> world;
    double npc_x = 0;   // where the creature stands: on the x axis, wherever its chase has taken it
    Clock::time_point now = Clock::now();
    Clock::duration period;
    uint64_t tick = 0;

    explicit Fight(int period_ms) : period(std::chrono::milliseconds(period_ms)) {}

    Contender& player(const std::string& key) {
        for (auto& one : world)
            if (one.key == key) return one;
        assert(false);
        return world.front();
    }
    // The creature's tick sees a corpse (`contender_of`) ...
    void corpse(const std::string& key) { player(key).alive = false; }
    // ... and the dead player's keepalive settles the death (`settle_player_death`).
    void settle_death(const std::string& key) { aggro.forget_player(key); }
    void dies(const std::string& key) {
        corpse(key);
        settle_death(key);
    }
    // `forget_connection`: the client is gone from the world, and from every map.
    void logs_out(const std::string& key) {
        for (auto it = world.begin(); it != world.end(); ++it)
            if (it->key == key) { world.erase(it); break; }
        aggro.forget_player(key);
    }

    // A tick the fight is read on, with the combat loop's own cadence.
    FightRead step() {
        now += period;
        ++tick;
        const std::function<bool(const std::string&)> perceives = [](const std::string&) { return true; };
        return read_fight(aggro, leash, kGoblin, temper, npc_x, 0, 0, world, now, tick % 8 == 0, true, perceives,
                          kDelaySeconds);
    }
    bool scanning() const { return tick % 8 == 0; }
    // Ticks until a scan has just been taken, then `after` more.
    void run_past_scan(int after) {
        do step(); while (!scanning());
        for (int i = 0; i < after; ++i) step();
    }
    static bool fights(const FightRead& read, const std::string& key) {
        return read.course == FightCourse::Fight && read.who && read.who->key == key;
    }
    // The ticks from the next one until the leash commits: aimed at `until_then`
    // meanwhile (standing, with ""), and for not less than the delay nor more
    // than the 40 ticks it takes at the slowest period. True once it has.
    bool until_leash(const std::string& until_then) {
        const auto first = now + period;
        for (int i = 0; i < 40; ++i) {
            const auto read = step();
            const double waited = std::chrono::duration<double>(now - first).count();
            if (read.course == FightCourse::Leash) {
                assert(waited >= kDelaySeconds - 1e-9);
                return true;
            }
            assert(waited < kDelaySeconds);
            assert(until_then.empty() ? read.course == FightCourse::Stand : fights(read, until_then));
        }
        return false;
    }
};

}  // namespace

int main() {
    // ---- A party peels off, and the creature resets only when nobody is left
    //
    // Tank, healer and mage are on the goblin's map in that order of hate. The
    // tank dies: the very next tick is aimed at the healer, whatever the two
    // seconds of ThreatCooldownPeriod say -- losing a target is never waited
    // on (`NpcAggro::choose`; `AoCSTE_UpdateMostHated` re-picks on every
    // update, docs/creature-leash.md:360-381) -- and the leash is not armed,
    // however long the fight goes on. The healer logs out: the mage. Then the
    // last one goes in each way there is, and only then does the goblin
    // stand for the delay and walk to where its fight began.
    enum class Last { Dies, DiesBeforeTheSettle, LogsOut, LeavesLeash, BeyondHateReach };
    for (const Last last : {Last::Dies, Last::DiesBeforeTheSettle, Last::LogsOut, Last::LeavesLeash,
                            Last::BeyondHateReach})
        for (const int period : kPeriodsMs)
            for (int phase = 0; phase < 8; ++phase) {
                Fight fight(period);
                fight.world = {{"tank", 300, 0, 0}, {"healer", 500, 0, 0}, {"mage", 700, 0, 0}};
                fight.aggro.add_hate(kGoblin, "tank", 90, 90);
                fight.aggro.add_hate(kGoblin, "healer", 60, 60);
                fight.aggro.add_hate(kGoblin, "mage", 30, 30);
                fight.run_past_scan(phase);
                assert(fight.aggro.find(kGoblin)->target == "tank");
                assert(fight.leash.point(kGoblin));
                const NpcLeashPoint pull = *fight.leash.point(kGoblin);
                assert(pull.x_cm == 0 && pull.y_cm == 0 && pull.z_cm == 0);

                // The tank dies; the creature's tick comes before the settle.
                fight.corpse("tank");
                assert(Fight::fights(fight.step(), "healer"));
                fight.settle_death("tank");
                for (int i = 0; i < 20; ++i) {
                    assert(Fight::fights(fight.step(), "healer"));
                    assert(!fight.leash.leashing(kGoblin));
                }
                assert(fight.aggro.find(kGoblin)->hate.size() == 2 && !fight.aggro.find(kGoblin)->hate.count("tank"));

                // The healer logs out.
                fight.logs_out("healer");
                assert(Fight::fights(fight.step(), "mage"));
                for (int i = 0; i < 20; ++i) {
                    assert(Fight::fights(fight.step(), "mage"));
                    assert(!fight.leash.leashing(kGoblin));
                }
                // The survivor keeps the numbers it had, and the fight its point.
                assert(fight.aggro.find(kGoblin)->hate.size() == 1);
                assert(fight.aggro.find(kGoblin)->hate.at("mage").total() == 60);
                assert(fight.leash.point(kGoblin) && fight.leash.point(kGoblin)->x_cm == pull.x_cm);

                // The last one goes.
                switch (last) {
                case Last::Dies: fight.dies("mage"); break;
                case Last::DiesBeforeTheSettle: fight.corpse("mage"); break;
                case Last::LogsOut: fight.logs_out("mage"); break;
                case Last::LeavesLeash: fight.player("mage").x_cm = 15000; break;       // past 14000, inside 16000
                case Last::BeyondHateReach: fight.player("mage").x_cm = 20000; break;   // past 16000
                }
                // Out of leash range the creature goes on fighting its target
                // until the delay has run; with nobody it stands.
                assert(fight.until_leash(last == Last::LeavesLeash ? "mage" : ""));
                assert(fight.leash.leashing(kGoblin));
                assert(fight.leash.cause(kGoblin) == (last == Last::LeavesLeash ? LeashCause::PastTarget
                                                                                : LeashCause::NoTarget));
                // Through the point the fight began at, not where it ended.
                const auto* kept = fight.leash.point(kGoblin);
                assert(kept && kept->x_cm == pull.x_cm && kept->y_cm == pull.y_cm && kept->z_cm == pull.z_cm);
                // The mage out of range is still on the map (inside the hate
                // map's 16000 cm); every other way to go took it off.
                assert(fight.aggro.find(kGoblin)->hate.size() == (last == Last::LeavesLeash ? 1u : 0u));

                // From here on it is a walk home: nobody new is put on the map
                // for walking past, scanning tick or not.
                fight.world.push_back({"passer", 100, 0, 0});
                for (int i = 0; i < 24; ++i) assert(fight.step().course == FightCourse::Leash);
                assert(!fight.aggro.find(kGoblin)->hate.count("passer"));

                // It arrives: `arrive_at_leash_point` forgets the leash and, for
                // a tree that clears hate (the default), the hate map
                // (npc_movement.inl:2373-2379). The next fight is a new one, with
                // a new point where the creature stands.
                fight.leash.forget(kGoblin);
                fight.aggro.forget(kGoblin);
                assert(!fight.leash.leashing(kGoblin) && !fight.leash.point(kGoblin) && !fight.aggro.find(kGoblin));
                fight.npc_x = 50;
                fight.aggro.add_hate(kGoblin, "passer", 10, 10);
                assert(Fight::fights(fight.step(), "passer"));
                assert(!fight.leash.leashing(kGoblin));
                assert(fight.leash.point(kGoblin) && fight.leash.point(kGoblin)->x_cm == 50);
            }
    std::printf("  [ok] a party peeling off: the next hated player at once, a leash only with nobody left\n");

    std::printf("test_npc_reset_triggers: ok\n");
    return 0;
}
