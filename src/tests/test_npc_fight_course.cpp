// What a fight asks of a creature on a combat tick (world/npc_fight_course.h),
// driven with no server and no design data the way
// `GameServer::tick_npc_attacks` drives it: one `read_fight` per tick, a
// scanning pass every eighth, the creature standing at the origin with the
// leash and the hate map it holds (docs/creature-leash.md).
//
// The numbers are a goblin's: `NPCPawn`'s 2000 cm of aggro, 14000 cm of
// leash distance and two seconds of threat cooldown, and ST_Goblin's own
// 0.1 s LeashTransition delay -- which is shorter than the 8 ticks between
// scans at any period the combat loop runs at. That is the whole defect these
// tests hold: the leash's "no valid target" trigger used to be asked every
// tick, while a target was only picked on a scan, so a creature whose target
// was empty, lost or stale in between armed the trigger over a hate map that
// had somebody on it and walked away from a fight it was in (review of the
// leash branch). Every fight below is run at every tick period from the
// 16 ms sleep to a loop that has fallen behind, and the ones the defect
// depends on at every offset from the scan they begin after.
#undef NDEBUG
#include "world/npc_fight_course.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <vector>

using aoc::world::Contender;
using aoc::world::FightCourse;
using aoc::world::FightRead;
using aoc::world::NpcAggro;
using aoc::world::NpcIntelligence;
using aoc::world::NpcLeash;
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

// The tick periods the combat loop runs at: its 16 ms sleep alone, a little
// over it, and the ~25-30 ms the live logs' "ms lag" figures show.
const std::vector<int> kPeriodsMs{16, 17, 20, 25, 30, 33};

// One creature at the origin, the players around it, and the combat loop's
// clock.
struct Fight {
    NpcAggro aggro;
    NpcLeash leash;
    NpcIntelligence temper = goblin();
    std::vector<Contender> world;
    std::set<std::string> unseen;   // hidden from it by their stealth
    bool hostile = true;            // `Hostility::starts`
    aoc::world::FightReadOptions options;   // the legacy rule unless a test says otherwise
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
    void leaves(const std::string& key) {
        for (auto it = world.begin(); it != world.end(); ++it)
            if (it->key == key) { world.erase(it); break; }
        aggro.forget_player(key);
    }

    // A tick in which nothing looks at the creature: it holds no grudge.
    void idle() { now += period; ++tick; }
    // A tick the fight is read on, with the combat loop's own cadence.
    FightRead step() {
        now += period;
        ++tick;
        const std::function<bool(const std::string&)> perceives = [&](const std::string& key) {
            return unseen.count(key) == 0;
        };
        return read_fight(aggro, leash, kGoblin, temper, 0, 0, 0, world, now, tick % 8 == 0, hostile,
                          perceives, kDelaySeconds, options);
    }
    // A tick as the server runs it with the playtest brain's give-up: on a
    // scanning pass, whoever the creature has neither reached nor been hit by
    // for 20 s comes off its map before the fight is read, and only for a
    // creature that holds a fight (`GameServer::tick_npc_attacks`,
    // `NpcAggro::give_up`).
    FightRead step_giving_up() {
        if ((tick + 1) % 8 == 0 && aggro.find(kGoblin)) aggro.give_up(kGoblin, now + period);
        return step();
    }
    bool scanning() const { return tick % 8 == 0; }
    // Ticks until the next scan has just been taken: what a fight begins after.
    void run_to_scan() {
        do step(); while (!scanning());
    }
    // Ticks before it has been taken, `after` ticks past one, with the fight
    // already going.
    void run_past_scan(int after) {
        run_to_scan();
        for (int i = 0; i < after; ++i) step();
    }
    // What the tick would do with `read`, in the words the tests use.
    static bool fights(const FightRead& read, const std::string& key) {
        return read.course == FightCourse::Fight && read.who && read.who->key == key;
    }
};

}  // namespace

int main() {
    // ---- A hit from outside the aggro radius starts a fight, and it is not reset
    //
    // A Ranger shoots a goblin from 25 m, outside its 20 m radius. The hit puts
    // the Ranger on the map (`GameServer::blame`), between two scans, and the
    // target is still empty: nothing has picked one. The leash's no-target
    // trigger must not arm on that -- it armed, committed 0.1 s later, and the
    // goblin healed to full and forgot the fight without ever turning.
    for (const int period : kPeriodsMs)
        for (int phase = 0; phase < 8; ++phase) {
            Fight fight(period);
            fight.world = {{"ranger", 2500, 0, 0}};
            for (int i = 0; i < 16 + phase; ++i) fight.idle();
            fight.aggro.add_hate(kGoblin, "ranger", 40, 40);
            // The first tick after the hit picks the target at once.
            assert(Fight::fights(fight.step(), "ranger"));
            assert(fight.aggro.find(kGoblin)->target == "ranger");
            for (int i = 0; i < 80; ++i) {
                assert(Fight::fights(fight.step(), "ranger"));
                assert(!fight.leash.leashing(kGoblin));
            }
            assert(fight.leash.point(kGoblin));
        }

    // ---- Two hated players, and the target leaves: it switches to the other
    //
    // Whoever is the target stops being one -- logged out (`forget_player`
    // clears the target), killed by another creature's blow, stealthed, or
    // gone past the hate map's own reach -- while a second player is still on
    // the map. Retail's `AoCSTE_UpdateMostHated` re-picks on every update, so
    // the very next tick is aimed at the second player; nothing arms the leash.
    enum class Loss { LogsOut, Dies, Stealths, FarAway };
    for (const Loss loss : {Loss::LogsOut, Loss::Dies, Loss::Stealths, Loss::FarAway})
        for (const int period : kPeriodsMs)
            for (int phase = 0; phase < 8; ++phase) {
                Fight fight(period);
                fight.world = {{"tank", 300, 0, 0}, {"healer", 500, 0, 0}};
                fight.aggro.add_hate(kGoblin, "tank", 90, 90);
                fight.aggro.add_hate(kGoblin, "healer", 30, 30);
                fight.run_past_scan(phase);
                assert(fight.aggro.find(kGoblin)->target == "tank");
                switch (loss) {
                case Loss::LogsOut: fight.leaves("tank"); break;
                case Loss::Dies: fight.player("tank").alive = false; break;
                case Loss::Stealths: fight.unseen.insert("tank"); break;
                case Loss::FarAway: fight.player("tank").x_cm = 20000; break;
                }
                for (int i = 0; i < 80; ++i) {
                    assert(Fight::fights(fight.step(), "healer"));
                    assert(!fight.leash.leashing(kGoblin));
                }
                // Nobody who was left out is forgotten by mistake: the one who
                // is only unseen stays on the map, and the fight goes on.
                assert(fight.aggro.find(kGoblin)->hate.count("healer"));
                assert(loss != Loss::Stealths || fight.aggro.find(kGoblin)->hate.count("tank"));
            }

    // ---- One hated player who dies or leaves: the fight leashes, through its own point
    //
    // With nobody left on the map the creature stands for the leash's delay
    // and then walks to the point its fight began at, and heals when it
    // arrives (`arrive_at_leash_point`). It is never sent to its placement
    // ("walk home"): that is not retail's reset and gives back none of the
    // health it lost, which is what happened to a goblin whose only target
    // died or logged out.
    for (const Loss loss : {Loss::LogsOut, Loss::Dies, Loss::FarAway})
        for (const int period : kPeriodsMs)
            for (int phase = 0; phase < 8; ++phase) {
                Fight fight(period);
                fight.world = {{"tank", 300, 0, 0}};
                fight.aggro.add_hate(kGoblin, "tank", 90, 90);
                fight.run_past_scan(phase);
                const auto* began = fight.leash.point(kGoblin);
                assert(began);
                switch (loss) {
                case Loss::LogsOut: fight.leaves("tank"); break;
                case Loss::Dies: fight.player("tank").alive = false; break;
                case Loss::FarAway: fight.player("tank").x_cm = 20000; break;
                default: break;
                }
                // Stands until the delay has run, from the first tick with nobody.
                const auto first = fight.now + fight.period;
                bool committed = false;
                for (int i = 0; i < 40; ++i) {
                    const auto read = fight.step();
                    assert(read.course != FightCourse::WalkHome && read.course != FightCourse::Fight);
                    assert(fight.leash.point(kGoblin));
                    const auto waited = std::chrono::duration<double>(fight.now - first).count();
                    if (read.course == FightCourse::Leash) {
                        assert(waited >= kDelaySeconds - 1e-9);
                        committed = true;
                        break;
                    }
                    assert(read.course == FightCourse::Stand);
                    assert(waited < kDelaySeconds);
                }
                assert(committed && fight.leash.leashing(kGoblin));
                // Where the fight began, not where it ended, and kept until
                // `arrive_at_leash_point` forgets it.
                assert(fight.leash.point(kGoblin) == began && began->x_cm == 0);
                // From here on it is a walk home to be finished: nobody new is
                // put on the map for walking past, scanning tick or not.
                fight.world.push_back({"passer", 100, 0, 0});
                for (int i = 0; i < 24; ++i) assert(fight.step().course == FightCourse::Leash);
                assert(!fight.aggro.find(kGoblin)->hate.count("passer"));
            }

    // ---- The same, at the end of a swing
    //
    // A Languid goblin kills its only target with a blow at 1.2 s of a 1.5 s
    // montage, and the map is empty by the time the swing is over -- the
    // corpse pruned by a scanning pass in the 0.3 s that are left, which is
    // what `choose` does on a scan mid-swing as well (`GameServer::
    // tick_npc_attacks`), or the target logging out. The swing ends as it
    // always has; the fight is then read like any other.
    for (const bool corpse : {true, false})
        for (const int period : kPeriodsMs) {
            Fight fight(period);
            fight.world = {{"tank", 100, 0, 0}};
            fight.aggro.add_hate(kGoblin, "tank", 90, 90);
            fight.run_past_scan(2);
            assert(fight.aggro.begin_swing(kGoblin, "tank", {1.2}, 1.5, fight.now));
            if (corpse) {
                fight.player("tank").alive = false;
                (void)fight.aggro.choose(kGoblin, fight.temper, 0, 0, 0, fight.world, fight.now, fight.hostile);
                assert(fight.aggro.find(kGoblin)->hate.empty());
                fight.aggro.drop_swing(kGoblin);   // its target is off the map: no blow falls
            } else {
                fight.leaves("tank");              // off the map before the blow
            }
            assert(!fight.aggro.blow_falls(kGoblin, fight.now + std::chrono::milliseconds(1200)));
            const auto over = fight.now + std::chrono::milliseconds(1500);
            assert(fight.aggro.swing_over(kGoblin, over));
            fight.now = over;
            assert(fight.step().course == FightCourse::Stand);
            assert(fight.leash.point(kGoblin));
            bool committed = false;
            for (int i = 0; i < 40 && !committed; ++i) {
                const auto read = fight.step();
                assert(read.course == FightCourse::Stand || read.course == FightCourse::Leash);
                committed = read.course == FightCourse::Leash;
            }
            assert(committed);
        }

    // ---- Nobody perceived is nobody: the leash, unless somebody is seen again
    //
    // Everyone on the map hidden from it is "no valid target" the same way
    // (`GetMostHated` returns nothing, client_routine.txt:196). They stay on
    // the map, and the fight is over the moment the leash's delay has run
    // unless one of them is seen before it.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.world = {{"tank", 300, 0, 0}, {"healer", 500, 0, 0}};
        fight.aggro.add_hate(kGoblin, "tank", 90, 90);
        fight.aggro.add_hate(kGoblin, "healer", 30, 30);
        fight.run_past_scan(3);
        fight.unseen = {"tank", "healer"};
        assert(fight.step().course == FightCourse::Stand);
        assert(fight.aggro.find(kGoblin)->hate.size() == 2);
        // One is seen again inside the delay: it is back to the fight.
        fight.unseen = {"tank"};
        assert(Fight::fights(fight.step(), "healer"));
        assert(!fight.leash.leashing(kGoblin));
        // And nobody is, for good: it leashes.
        fight.unseen = {"tank", "healer"};
        bool committed = false;
        for (int i = 0; i < 40 && !committed; ++i) committed = fight.step().course == FightCourse::Leash;
        assert(committed && fight.aggro.find(kGoblin)->hate.size() == 2);
    }

    // ---- A target too far away is still a leash
    //
    // The other two of retail's triggers are not weakened by asking the
    // first one properly: a target more than the class's `LeashDistance` from
    // the creature, and a creature that has been dragged that far from where
    // its fight began, both leash after the delay, whoever else is hated.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.world = {{"kiter", 300, 0, 0}};
        fight.aggro.add_hate(kGoblin, "kiter", 90, 90);
        fight.run_past_scan(2);
        fight.player("kiter").x_cm = 15000;   // past 14000 cm, inside the 16000 cm hate reach
        bool committed = false;
        FightCourse last = FightCourse::Fight;
        for (int i = 0; i < 40 && !committed; ++i) {
            const auto read = fight.step();
            last = read.course;
            committed = read.course == FightCourse::Leash;
            assert(committed || read.course == FightCourse::Fight);   // it goes on fighting until the delay has run
        }
        assert(committed && last == FightCourse::Leash);
        // Leashing, its map is still pruned at 16000 cm (client_routine.txt:11-13, ahead of the
        // tick's only bIsLeashing test at :608): inside it the kiter stays in combat until the
        // reset, past it they are out at once, with the walk home still going (#1815).
        for (int i = 0; i < 24; ++i) assert(fight.step().course == FightCourse::Leash);
        assert(fight.aggro.hated_by_any("kiter"));
        fight.player("kiter").x_cm = 16500;
        assert(fight.step().course == FightCourse::Leash);
        assert(!fight.aggro.hated_by_any("kiter") && fight.aggro.find(kGoblin)->target.empty());
    }

    // ---- `!calm` asked mid-swing walks it home, and forgets the fight
    //
    // Not a leash: a GM's instant forgetting has no fight to reset (`!calm`
    // asked between swings does the same at once, in the command itself).
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.world = {{"gm", 100, 0, 0}};
        fight.aggro.add_hate(kGoblin, "gm", 0, 0);
        fight.run_past_scan(1);
        assert(fight.aggro.begin_swing(kGoblin, "gm", {0.3336}, 0.4696, fight.now));
        assert(!fight.aggro.calm(kGoblin));
        const auto over = fight.now + std::chrono::milliseconds(470);
        assert(fight.aggro.swing_over(kGoblin, over));
        fight.now = over;
        for (int i = 0; i < 16; ++i) {   // scanning ticks too
            const auto read = fight.step();
            assert(read.course == FightCourse::WalkHome);
            assert(!read.never_held);   // a `!calm` is a fight that is ended: the creature goes home
        }
    }

    // ---- A fight nobody was ever on the map of has nothing to leash from
    //
    // A creature that woke to somebody it could not see -- the stealth check
    // kept them off its map on the scan that noticed them -- holds an empty
    // fight and no point: it is forgotten, and walked home if it strayed.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.world = {{"rogue", 500, 0, 0}};
        fight.unseen = {"rogue"};
        fight.tick = 7;   // the scan that notices them is the next tick
        const auto read = fight.step();
        assert(fight.scanning() && read.course == FightCourse::WalkHome);
        // Never held anybody: the combat tick leaves the creature's stroll alone and only drops the entry.
        assert(read.never_held);
        assert(fight.aggro.find(kGoblin)->hate.empty());
        assert(!fight.leash.point(kGoblin) && !fight.leash.leashing(kGoblin));
    }

    // ---- A creature that does not start fights still finishes one
    //
    // The Sickly Goblin's map fills from `blame` alone (`Hostility::starts`
    // false): the same reads hold with nobody noticed on a scan.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.hostile = false;
        fight.temper.aggro_radius_cm = 0;
        fight.world = {{"tank", 100, 0, 0}, {"passer", 200, 0, 0}};
        for (int i = 0; i < 9; ++i) fight.idle();
        fight.aggro.add_hate(kGoblin, "tank", 12, 12);
        for (int i = 0; i < 40; ++i) {
            assert(Fight::fights(fight.step(), "tank"));
            assert(!fight.aggro.find(kGoblin)->hate.count("passer"));
        }
        fight.leaves("tank");
        const auto after = fight.step();
        assert(after.course == FightCourse::Stand && !after.never_held);   // one that held somebody is a fight
    }

    // ---- A chase that cannot close is given up, and the emptied map leashes
    //
    // The playtest brain's give-up (`NpcAggro::give_up`: 20 s neither reached
    // nor hit), with the server's own limits on the goblin's temper
    // (`NpcAggro::limited`: noticed within 15 m, leashed past 60 m). A player
    // who has kited it out past its notice radius -- but inside its 60 m
    // leash and the hate map's 16000 cm, so neither of retail's own triggers
    // would ever end the fight -- is let go on the first scan past 20 s, and
    // the map that leaves empty leashes the way a fight whose only target
    // left does: it stands for the delay, then walks to the point the fight
    // began at (merge of develop, 2026-10-01; the playtest brain walked home
    // instead, healing there). A blow keeps the striker on the map.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.temper = NpcAggro::limited(goblin(), NpcAggro::kNoticeLimitCm, NpcAggro::kLeashLimitCm);
        fight.world = {{"runner", 1400, 0, 0}};
        fight.run_to_scan();   // noticed on the scan: `give_up`'s clock starts there
        const auto noticed = fight.now;
        assert(fight.aggro.find(kGoblin)->target == "runner");
        // The fight's point is saved on the first read with somebody on the
        // map: the tick after the scan that noticed them.
        assert(Fight::fights(fight.step_giving_up(), "runner"));
        const auto* began = fight.leash.point(kGoblin);
        assert(began && began->x_cm == 0 && began->y_cm == 0);
        fight.player("runner").x_cm = 3000;   // out of the 15 m notice radius, inside the 60 m leash
        while (fight.now + fight.period - noticed < std::chrono::seconds(20)) {
            assert(Fight::fights(fight.step_giving_up(), "runner"));
            assert(!fight.leash.leashing(kGoblin));
        }
        bool stood = false, committed = false;
        for (int i = 0; i < 200 && !committed; ++i) {
            const auto read = fight.step_giving_up();
            if (read.course == FightCourse::Leash) committed = true;
            else if (read.course == FightCourse::Stand) stood = true;
            else assert(Fight::fights(read, "runner"));
        }
        assert(stood && committed && fight.leash.leashing(kGoblin));
        assert(fight.aggro.find(kGoblin)->hate.empty());
        // Given up on the first scan past 20 s, and leashed 0.1 s after.
        assert(fight.now - noticed < std::chrono::milliseconds(20000 + 8 * period + 100 + 2 * period));
        assert(fight.leash.point(kGoblin)->x_cm == 0);
    }
    // Hit every ten seconds from out there, the same runner is never given up.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.temper = NpcAggro::limited(goblin(), NpcAggro::kNoticeLimitCm, NpcAggro::kLeashLimitCm);
        fight.world = {{"runner", 1400, 0, 0}};
        fight.run_to_scan();
        const auto noticed = fight.now;
        fight.player("runner").x_cm = 3000;
        auto last_hit = noticed;
        while (fight.now - noticed < std::chrono::seconds(45)) {
            if (fight.now - last_hit >= std::chrono::seconds(10)) {
                fight.aggro.add_hate(kGoblin, "runner", 5, 5, fight.now);   // `blame`, stamped
                last_hit = fight.now;
            }
            assert(Fight::fights(fight.step_giving_up(), "runner"));
            assert(!fight.leash.leashing(kGoblin));
        }
    }
    // One still inside the notice radius is noticed again on the very scan
    // that gave them up: giving up lets go only of somebody the creature can
    // no longer notice, and the fight goes on without a stand or a leash.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.temper = NpcAggro::limited(goblin(), NpcAggro::kNoticeLimitCm, NpcAggro::kLeashLimitCm);
        fight.world = {{"ledge", 1400, 0, 0}};
        fight.run_to_scan();
        const auto noticed = fight.now;
        while (fight.now - noticed < std::chrono::seconds(30)) {
            assert(Fight::fights(fight.step_giving_up(), "ledge"));
            assert(!fight.leash.leashing(kGoblin));
        }
        assert(fight.now - fight.aggro.find(kGoblin)->hate.at("ledge").engaged < std::chrono::seconds(20));
    }

    // ---- Hotfix 2: nobody new is noticed while the map holds anybody (R5)
    //
    // Retail rejects an enemy candidate once bIsOwnerInCombat
    // (protocol-ref): with `notice_only_when_idle` a creature
    // fighting one player puts nobody else on its map for walking up, scan or
    // not; once its map is empty again it notices as before.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.options.choose.notice_only_when_idle = true;
        fight.world = {{"first", 300, 0, 0}};
        fight.run_to_scan();
        assert(fight.aggro.find(kGoblin)->hate.count("first"));
        fight.world.push_back({"second", 400, 0, 0});
        for (int i = 0; i < 40; ++i) {
            assert(Fight::fights(fight.step(), "first"));
            assert(!fight.aggro.find(kGoblin)->hate.count("second"));
        }
        // The same with the old rule: the second is noticed on the next scan.
        Fight old(period);
        old.world = {{"first", 300, 0, 0}};
        old.run_to_scan();
        old.world.push_back({"second", 400, 0, 0});
        old.run_to_scan();
        assert(old.aggro.find(kGoblin)->hate.count("second"));
        // An empty map notices again: the first leaves before the creature
        // has a fight to leash from (nobody was ever on a map at a tick).
        Fight idle(period);
        idle.options.choose.notice_only_when_idle = true;
        idle.world = {{"walker", 300, 0, 0}};
        idle.run_to_scan();
        assert(idle.aggro.find(kGoblin)->hate.count("walker"));
    }

    // ---- Hotfix 2: the unreachable clock is the leash's fourth gate (R12)
    //
    // `nav_abuse` is handed to the leash: with it the creature leashes after
    // the delay though its target is right there, and the cause says so.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.world = {{"ledge", 300, 0, 0}};
        fight.aggro.add_hate(kGoblin, "ledge", 5, 5);
        fight.run_past_scan(1);
        assert(!fight.leash.leashing(kGoblin));
        fight.options.nav_abuse = true;
        bool committed = false;
        for (int i = 0; i < 40 && !committed; ++i) {
            const auto read = fight.step();
            committed = read.course == FightCourse::Leash;
            assert(committed || Fight::fights(read, "ledge"));
        }
        assert(committed && fight.leash.cause(kGoblin) == aoc::world::LeashCause::NavAbuse);
        // Leashing, it notices nobody and stays a leash, whatever the options.
        fight.options.nav_abuse = false;
        fight.options.choose.notice_only_when_idle = false;
        fight.world.push_back({"passer", 100, 0, 0});
        for (int i = 0; i < 24; ++i) assert(fight.step().course == FightCourse::Leash);
        assert(!fight.aggro.find(kGoblin)->hate.count("passer"));
    }

    // ---- Hotfix 2: a leash point at the placement (SpawnLocation)
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.options.leash_point = aoc::world::NpcLeashPoint{500, 600, 0};
        fight.world = {{"tank", 300, 0, 0}};
        fight.aggro.add_hate(kGoblin, "tank", 5, 5);
        fight.run_past_scan(1);
        const auto* point = fight.leash.point(kGoblin);
        assert(point && point->x_cm == 500 && point->y_cm == 600);
    }

    // ---- A taunt's lock ends the tick it runs out, not at the next scan
    //
    // The tank taunts a goblin the cleric leads by threat; the lock holds the
    // goblin on the tank until it runs out. That happening between two scans,
    // the goblin turns back to the cleric on that very tick (`expire_taunt`,
    // docs/game/threat.md 4) -- before, it stayed on the tank up to seven ticks
    // more, until the next scan let the map decide. Nobody new is noticed off
    // a scan: a stranger walking in at that tick is not picked.
    for (const int period : kPeriodsMs) {
        Fight fight(period);
        fight.world = {{"cleric", 300, 0, 0}, {"tank", 400, 0, 0}};
        fight.aggro.add_hate(kGoblin, "cleric", 500, 500, fight.now);
        fight.aggro.add_hate(kGoblin, "tank", 10, 10, fight.now);
        fight.run_to_scan();
        assert(Fight::fights(fight.step(), "cleric"));
        // Longer than the goblin's 2 s threat cooldown, which would hold the
        // tank anyway (`ChooseRule`, legacy rule).
        const auto lock = std::chrono::seconds(3);
        fight.aggro.taunt(kGoblin, "tank", fight.now, fight.now + lock);
        // Mid-scan: the forced target is used once the held one is
        // re-asked; step until the lock is past and off a scanning tick.
        bool held = false;
        while (fight.now + fight.period < fight.aggro.find(kGoblin)->forced_until) {
            const auto read = fight.step();
            held = held || Fight::fights(read, "tank");
        }
        while ((fight.tick + 1) % 8 == 0) fight.idle();   // the next step is no scan
        fight.world.push_back({"stranger", 100, 0, 0});
        const auto ended = fight.step();
        assert(!fight.scanning());
        assert(fight.aggro.find(kGoblin)->forced.empty());
        assert(Fight::fights(ended, "cleric"));
        assert(!fight.aggro.find(kGoblin)->hate.count("stranger"));
        assert(held);
    }

    std::printf("npc fight course: a hit from outside the aggro radius starts a fight, the target that "
                "leaves is replaced by the second player on the map, and only a map that is empty or unseen "
                "leashes -- through the fight's own point -- at every tick period; a chase the playtest "
                "give-up ends leashes the same way; nobody new is noticed mid-fight, the unreachable clock "
                "leashes, and a SpawnLocation leash point is the placement\n");
    return 0;
}
