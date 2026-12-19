// What the creatures cost the combat tick (docs/monster-ai-cost-results.md):
//  - NpcCombatWorld's idle index gives the effects' and the respawns' passes
//    the same answers, in the same order, as the walk over every creature;
//  - `hurt` holds every creature a blow took health from, for the regeneration pass;
//  - a thinned walk sends what changed, and something every quarter second;
//  - `!ai`'s switches by name.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "abilities/combat_settings.h"
#include "world/ambient_walk.h"
#include "world/move_thin.h"
#include "world/npc_combat.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

int main() {
    {   // the idle index answers as the whole walk does
        using namespace std::chrono;
        using aoc::world::NpcCombatWorld;
        const auto now = steady_clock::now();
        const auto make = [](NpcCombatWorld& world) {
            aoc::world::NpcPlacement goblin;
            goblin.archetype = "Goblin_LanguidGoblin";
            goblin.health = 100;
            goblin.level = 1;
            goblin.respawn_seconds = 5;
            for (uint64_t i = 0; i < 300; ++i) {
                goblin.id = "goblin-" + std::to_string(i);
                world.add(goblin, 0x1000 + i);
            }
        };
        NpcCombatWorld full, indexed;
        make(full);
        make(indexed);
        indexed.set_indexed(true);
        for (auto* world : {&full, &indexed}) {
            aoc::world::NpcEffect burn{"Status_Conflagrating", 0x77, "player", now, now + seconds(2)};
            burn.tick_seconds = 0.5;
            burn.next_tick = now;
            world->hold_effect(0x1000 + 7, burn);
            world->hold_effect(0x1000 + 250, aoc::world::NpcEffect{"Status_Chilled", 0x78, "player", now, now + seconds(1)});
            world->hold_effect(0x1000 + 251, aoc::world::NpcEffect{"Status_Chilled", 0x78, "player", now, now + seconds(1)});
            assert(world->kill(0x1000 + 30));
            assert(world->kill(0x1000 + 250));   // a corpse's effects come off at the next pass
        }
        assert(indexed.affected_count() == 3 && indexed.dead_count() == 2);
        const auto names = [](const std::vector<std::pair<uint64_t, aoc::world::StatusEffect>>& out) {
            std::vector<std::pair<uint64_t, std::string>> flat;
            for (const auto& [actor, effect] : out) flat.emplace_back(actor, effect.name);
            return flat;
        };
        size_t seen = 0;
        for (const auto t : {now, now + milliseconds(600), now + seconds(3), now + seconds(10)}) {
            const auto ticks = names(full.due_ticks(t));
            assert(ticks == names(indexed.due_ticks(t)));
            const auto gone = names(full.expired(t));
            assert(gone == names(indexed.expired(t)));
            const auto due = full.due_to_respawn(t);
            assert(due == indexed.due_to_respawn(t));
            seen += ticks.size() + gone.size() + due.size();
        }
        assert(seen >= 6);   // ticks, expiries and respawns were asked about: not an empty world's answers
        assert(indexed.due_to_respawn(now + seconds(10)).size() == 2);
        assert(indexed.affected_count() == 0);   // every effect gone: walked once more and let go
        // Infinite non-ticking spawn effects must not keep idle mobs in `affected_` every tick,
        // yet must still be reaped cleanly when the creature dies.
        aoc::world::NpcEffect tracker{"SkeletonReaper_Tracker", 0x5429e63284540313ULL, "npc:1001", now, {}};
        indexed.hold_effect(0x1000 + 1, tracker);
        assert(indexed.find(0x1000 + 1)->status.effects.size() == 1);
        assert(indexed.affected_count() == 0);
        assert(indexed.kill(0x1000 + 1));
        assert(indexed.affected_count() == 1);
        const auto reaped = indexed.expired(now + seconds(11));
        assert(reaped.size() == 1 && reaped[0].first == 0x1000 + 1 && reaped[0].second.name == "SkeletonReaper_Tracker");
        assert(indexed.affected_count() == 0);
        assert(indexed.respawn(0x1000 + 1));
        assert(indexed.respawn(0x1000 + 30) && indexed.dead_count() == 1);
        assert(indexed.forget(0x1000 + 250) && indexed.dead_count() == 0);
    }

    {   // `hurt`: every creature a blow took health from, until the regeneration pass finds it whole again
        aoc::world::NpcCombatWorld world;
        aoc::world::NpcPlacement goblin;
        goblin.health = 100;
        for (uint64_t i = 0; i < 4; ++i) {
            goblin.id = "goblin-" + std::to_string(i);
            world.add(goblin, 0x2000 + i);
        }
        assert(world.hurt().empty());
        assert(world.strike(0x2002, 30).hit && world.strike(0x2000, 10).hit);
        assert(!world.strike(0x2001, 0).hit);   // no blow, nothing taken
        assert((world.hurt() == std::set<uint64_t>{0x2000, 0x2002}));   // in actor order
        assert(world.kill(0x2003));              // dead, not hurt: `respawn` stands it up whole
        assert(world.hurt().count(0x2003) == 0);
        assert(world.restore(0x2000, 10.0f) > 0);
        assert(world.hurt().count(0x2000) == 1);  // whole again, until the pass says so
        world.whole(0x2000);
        assert(world.forget(0x2002));
        assert(world.hurt().empty());
    }

    {   // `move_thin`: an update that says the same velocity, on the line the last one set out, is left out for at
        // most a quarter of a second; a turn, a slow-down or a place off that line is sent at once.
        using aoc::world::move_update_needed;
        aoc::world::MoveSent none;
        assert(move_update_needed(none, 0, 0, 400, 0, 10.0));          // nothing sent yet
        const aoc::world::MoveSent sent{0, 0, 400, 0, 10.0, true};
        assert(!move_update_needed(sent, 25, 0, 400, 0, 10.0625));     // on the line, same velocity
        assert(!move_update_needed(sent, 75, 0, 400, 0, 10.1875));
        assert(move_update_needed(sent, 100, 0, 400, 0, 10.25));       // a quarter of a second: sent anyway
        assert(move_update_needed(sent, 25, 0, 380, 30, 10.0625));     // turned round a corner
        assert(move_update_needed(sent, 25, 0, 200, 0, 10.0625));      // slowed by a snare
        assert(move_update_needed(sent, 25, 40, 400, 0, 10.0625));     // 40 cm off the line
        assert(move_update_needed(sent, 0, 0, 400, 0, 9.9));           // a clock gone back
    }

    {   // `!ai`'s switches, by name
        aoc::abilities::CombatSettings combat;
        assert(combat.cost_switches() == "index on, thin off");
        assert(combat.set_cost_switch("index", false) && !combat.idle_index);
        assert(combat.set_cost_switch("thin", std::nullopt) && combat.move_thin);   // nothing after the name: flipped
        assert(combat.set_cost_switch("index", true) && combat.idle_index);
        assert(!combat.set_cost_switch("sleep", true));                           // no such switch: nothing changes
        assert(combat.cost_switches() == "index on, thin on");
    }

    std::cout << "test_creature_cost: all passed\n";
    // An ambient walker nobody has open costs nothing: with none registered the sweep's list is empty and a tick starts
    // nothing; forgotten ones leave the same state (docs/creature-ambient-walk.md, cost).
    {
        struct CountingSink final : aoc::world::IAmbientWalkSink {
            int calls = 0;
            std::optional<aoc::world::AmbientPoint> path_clear(uint64_t, const aoc::world::AmbientPoint&,
                                                               const aoc::world::AmbientPoint& to,
                                                               const aoc::world::AmbientPlan&) override {
                ++calls;
                return aoc::world::AmbientPoint{to.x, to.y, 0.0};
            }
            void start_leg(uint64_t, const std::vector<aoc::world::AmbientPoint>&, double, double, bool) override { ++calls; }
            std::size_t cancel_leg(uint64_t) override { ++calls; return 0; }
            bool alive(uint64_t) override { ++calls; return true; }
            bool watched(uint64_t) override { ++calls; return true; }
            bool busy(uint64_t) override { ++calls; return false; }
            bool has_leg(uint64_t) override { ++calls; return true; }
        } sink;
        aoc::world::AmbientWalkService service(sink, 1);
        assert(service.creatures().empty());
        service.tick(1000.0);
        service.sweep(1000.0);   // the world's sweep over none asks the world nothing
        assert(sink.calls == 0);
        aoc::world::AmbientPlan plan;
        plan.walks = true;
        plan.speed_multiplier = 0.21;
        assert(service.begin(77, plan, {0, 0}, {0, 0}, 0.0));
        const int after_begin = sink.calls;
        service.forget(77);
        assert(service.creatures().empty());
        service.tick(1000.0);
        assert(sink.calls == after_begin);   // forgetting leaves no leg and no cancel
    }

    // The open burst (#46, stage E4): a connection opens 264 wanderers at once and, with one delay of 0, all are due together.
    // `begin` makes no check; the passes that find them due build the routes, a pass spending 4 ms on tries and never cutting a
    // try. The clock here counts milliseconds and a check costs 1/8 of one, so a pass asks 32 checks and at most 2 more (a
    // forward check and the leg back of the last try); built in one call, as before, the 264 routes were 2 900 checks at once.
    {
        struct MeteredSink final : aoc::world::IAmbientWalkSink {
            double now_ms = 0;
            int checks = 0;
            int legs = 0;
            std::optional<aoc::world::AmbientPoint> path_clear(uint64_t, const aoc::world::AmbientPoint&,
                                                               const aoc::world::AmbientPoint& to,
                                                               const aoc::world::AmbientPlan&) override {
                ++checks;
                now_ms += 0.125;
                return aoc::world::AmbientPoint{to.x, to.y, 0.0};
            }
            void start_leg(uint64_t, const std::vector<aoc::world::AmbientPoint>&, double, double, bool) override { ++legs; }
            std::size_t cancel_leg(uint64_t) override { return 0; }
            bool alive(uint64_t) override { return true; }
            bool watched(uint64_t) override { return true; }
            bool busy(uint64_t) override { return false; }
            bool has_leg(uint64_t) override { return true; }
        } sink;
        aoc::world::AmbientWalkService service(sink, 1, [&sink] { return sink.now_ms; }, 4.0);
        aoc::world::AmbientPlan plan;
        plan.walks = true;
        plan.speed_multiplier = 0.21;
        plan.delay_s = 0;
        plan.deviation_s = 0;
        constexpr int kWanderers = 264;
        for (uint64_t id = 1; id <= kWanderers; ++id) assert(service.begin(id, plan, {0, 0}, {0, 0}, 0.0));
        assert(sink.checks == 0);   // the open itself asks the ground nothing
        int passes = 0, worst = 0;
        while (sink.legs < kWanderers && passes < 5000) {
            const int before = sink.checks;
            service.sweep(0.0);
            worst = std::max(worst, sink.checks - before);
            ++passes;
        }
        assert(sink.legs == kWanderers);   // everyone is served in the end
        assert(worst <= 32 + 2);           // ... and no pass asks more than its share
        assert(worst >= 32);               // ... which it does use
        assert(sink.checks >= kWanderers * 11 && passes >= sink.checks / (32 + 2));   // the 2 900 checks are spread over the passes
    }
    return 0;
}
