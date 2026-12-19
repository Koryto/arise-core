// How far from its target a lunge window stops (#1876): the lines of GameServer that hand a window's own `stop_short_cm` to
// the walker (docs/creature-lunges.md, "A window's own stop").
//
// The rule is `world::lunge_window_stop` (test_npc_lunge) and the row's field is read by `TimingCatalog` and copied onto the
// swing by `NpcAttackCatalog::resolve` (test_npc_attack_catalog). What neither reaches is GameServer carrying the number from
// the swing's lunge row to the window (`begin_npc_swing`, `NpcAggro::begin_lunges`) and `GameServer::lunge` asking the rule
// before it starts a walker -- a window with the field set would otherwise stop at the capsules as every row has, and a creature
// already inside the distance would be started on a walk that steps it nowhere (or, with the check misplaced, back).
// GameServer is not a unit (a TU that includes game_server.h whole peaks at ~2.6 GB: docs/code-conventions.md, "Shape of the
// code"), so its lines are pinned the way test_class_pass_pins.cpp pins its guards: the source is read through AOC_REPO_ROOT
// and each statement is asserted as text, found by marker and never by line number, with the comments dropped first.
//
// What each pin guards, in the order of the checks below:
//   1. `lunge` asks `lunge_window_stop` for the window's stop, with the creature's and the player's capsule radii, the window's
//      flags and field, and the 2D distance centre to centre -- after the walker already in flight is re-aimed, and before a
//      walker is started, which takes the answer's stop and is not started at all when the creature does not move;
//   2. `lunge` reads no `arrived_dist`/`min_arrived_dist` (many rows carry one, and retail's stop is the capsules touching);
//   3. `begin_npc_swing` copies the swing lunge's field onto the `NpcLungeWindow`;
//   4. `NpcAggro::begin_lunges` copies it onto the scheduled `NpcLunge` that `lunge` is handed;
//   5. `lunge` asks `lunge_in_flight` what to do with a lunge walker already in flight, re-aims only a walker of the window's
//      own, and ends another window's walker -- the iterator it found is dropped with it -- before the window starts its own
//      (the Disease zombie's leap, #1876: re-aimed, the run-up's walker kept its stop and its time and spent the leap's window).
#include "source_pins.h"

#include <cstdio>
#include <filesystem>
#include <string>

using source_pins::between;
using source_pins::has;
using source_pins::in_order;
using source_pins::pin;
using source_pins::read_source;
using source_pins::squash;
using source_pins::without_comments;

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto movement = without_comments(read_source(root / "src/net/game_server/npc_movement.cpp"));
    const auto attacks = without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp"));
    const auto aggro = without_comments(read_source(root / "src/world/npc_aggro.h"));

    {
        const std::string rule = "lunge asks lunge_window_stop for its window's stop, and a creature already within it does not move";
        const auto body = squash(between(movement, "void GameServer::lunge(const aoc::world::NpcCombatant& npc,", "\n}\n", rule));
        pin(has(body, "const auto stop = aoc::world::lunge_window_stop(npc.body_radius_cm, aoc::world::kDefaultNpcBodyRadiusCm, "
                      "window.fixed, window.stop_at_point, window.stop_short_cm, to_target);"),
            rule, "the rule takes the capsule radii, the window's flags and its field, and the distance");
        pin(has(body, "const double to_target = std::hypot(who.x_cm - npc.x, who.y_cm - npc.y);"), rule,
            "the distance is 2D, centre to centre, to the point the lunge aims at");
        pin(has(body, "if (!stop.moves) return;"), rule, "a creature already within the stop is not moved");
        pin(has(body, "remaining, stop.stop_short_cm);"), rule, "the walker takes the rule's stop");
        // A walker in flight is re-aimed first (it stops itself at the stop it was started with), and the check comes before
        // a walker replaces a chase or a step back: not moving means not starting one.
        pin(in_order(body, "aoc::world::aim_lunge(it->second.walk, rule,", "const auto stop = aoc::world::lunge_window_stop("),
            rule, "the walker in flight is re-aimed before the rule is asked");
        pin(in_order(body, "const auto stop = aoc::world::lunge_window_stop(", "if (!stop.moves) return;"), rule,
            "the answer is read before the walker");
        pin(in_order(body, "if (!stop.moves) return;", "auto walker = start_walker("), rule,
            "no walker is started for a creature that does not move");
        // The old rule, inlined, is gone: it would give every window the capsule stop whatever its row says.
        pin(!has(body, "window.stop_at_point ? 0.0") && !has(body, "aoc::world::lunge_stop_short_cm("), rule,
            "the stop is not worked out in lunge any more");
        std::printf("  [ok] lunge asks lunge_window_stop, and starts no walker for a creature already within the stop\n");
    }
    {
        const std::string rule = "a lunge's stop is the capsules touching or the row's stop_short_cm, never ArrivedDist";
        const auto body = between(movement, "void GameServer::lunge(const aoc::world::NpcCombatant& npc,", "\n}\n", rule);
        pin(!has(body, "arrived_dist") && !has(body, "min_arrived_dist"), rule,
            "retail's notify stops at the capsules touching (docs/creature-lunges.md), and many rows carry an arrived_dist");
        const auto swing = between(attacks, "aoc::world::NpcLungeWindow item{window.at,", "lunge_windows.push_back(item);", rule);
        pin(!has(swing, "arrived_dist"), rule, "begin_npc_swing does not read arrived_dist into the window either");
        std::printf("  [ok] no lunge reads arrived_dist\n");
    }
    {
        const std::string rule = "the row's stop_short_cm reaches the swing's NpcLungeWindow";
        const auto body = squash(between(attacks, "aoc::world::NpcLungeWindow item{window.at,", "lunge_windows.push_back(item);", rule));
        pin(has(body, "item.stop_short_cm = window.stop_short_cm;"), rule, "the field is copied from the swing's lunge");
        std::printf("  [ok] begin_npc_swing copies stop_short_cm onto the window\n");
    }
    {
        const std::string rule = "NpcAggro::begin_lunges schedules the window's stop_short_cm onto the NpcLunge";
        const auto body = squash(between(aggro, "void begin_lunges(uint64_t actor,", "fight.lunges.push_back(lunge);", rule));
        pin(has(body, "lunge.stop_short_cm = window.stop_short_cm;"), rule, "the field is copied onto the scheduled window");
        std::printf("  [ok] begin_lunges copies stop_short_cm onto the scheduled lunge\n");
    }

    {
        const std::string rule = "a lunge window that finds another window's walker in flight ends it and starts its own";
        const auto body = squash(between(movement, "void GameServer::lunge(const aoc::world::NpcCombatant& npc,", "\n}\n", rule));
        pin(has(body, "auto it = npc_walkers_.find(npc.actor_guid);") && !has(body, "const auto it = npc_walkers_.find(npc.actor_guid);"),
            rule, "the iterator is not const: it is dropped when the walker in flight is ended");
        pin(has(body, "if (it != npc_walkers_.end() && it->second.lunge) { "
                      "if (aoc::world::lunge_in_flight(it->second.lunge_ends_at, window.ends_at) == aoc::world::LungeInFlight::ReAim) {"),
            rule, "a lunge walker in flight is asked about: its window's end against this window's");
        // The re-aim sits inside the ReAim branch and nowhere else, and the walker of another window is ended where
        // `lunge` ends a lunge walker everywhere else (`stop_chase`: the watchers are told, `set_npc_moving`, erased).
        pin(has(body, "== aoc::world::LungeInFlight::ReAim) { "
                      "aoc::world::aim_lunge(it->second.walk, rule, who.x_cm, who.y_cm, goal_z, remaining); "
                      "it->second.lunge_ends_at = window.ends_at; return; } "
                      "stop_chase(npc); it = npc_walkers_.end(); }"),
            rule, "a walker of this window is re-aimed; any other is ended, and the iterator forgets it");
        pin(source_pins::occurrences(body, "aoc::world::aim_lunge(it->second.walk") == 1, rule,
            "a walker in flight is re-aimed in one place, the walker's own window's");
        // What comes after reads the walker by `it`: the one just ended must not stop the window at the GM-walk guard, and a
        // window whose rule says the creature does not move leaves it standing, the old walker already ended.
        pin(in_order(body, "stop_chase(npc); it = npc_walkers_.end(); }",
                     "if (it != npc_walkers_.end() && !aoc::abilities::NpcSwingMotionPolicy::can_lunge_override_walker( "
                     "it->second.back, it->second.chase, it->second.ambient, it->second.home)) return;"),
            rule, "the guard for a walk that is not this window's reads the iterator after the other window's walker is gone");
        pin(in_order(body, "stop_chase(npc); it = npc_walkers_.end(); }", "const auto stop = aoc::world::lunge_window_stop("),
            rule, "the other window's walker is ended before this window's stop is asked");
        std::printf("  [ok] lunge ends another window's walker and starts its own\n");
    }

    std::printf("npc lunge stop pins: all checks passed\n");
    return 0;
}
