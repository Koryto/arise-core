// For how long a swinging creature goes on turning: the lines of GameServer that put a Rotate To's RotationDuration to work
// (docs/creature-ai.md, "Turning: for how long").
//
// The rule is `world::state_turn_rate` (test_npc_turn), the clock is `NpcFight::turn_began` (test_npc_aggro), which follow-up keeps
// that clock is `abilities::follow_up_keeps_turn` (test_npc_attack_plan), and the plans' numbers are read by
// test_creature_ai_records. What none of them reaches is GameServer handing the one to the other, and that is where the defect was:
// `swing_turn_rate` gave an option's rate for the whole of its swing, so the minotaur's Earth Split -- which retail turns for the
// first 0.5 s of a 1.7 s wind-up -- followed its target until the blow fell and nobody could step out of its cone (Board MR 14's
// client round, 2026-11-13; with a database the same thing is seen whole by test_combat_delivery_npc_earthsplit_sidestep).
// GameServer is not a unit (a TU that includes game_server.h whole peaks at ~2.6 GB: docs/code-conventions.md, "Shape of the
// code"), so its lines are pinned the way test_class_pass_pins.cpp pins its guards: the source is read through AOC_REPO_ROOT and
// each statement is asserted as text, found by marker and never by line number, with the comments dropped first.
//
// What each pin guards, in the order of the checks below:
//   1. `swing_turn_rate` asks `state_turn_rate`, with the option's duration and the time its caller hands it;
//   2. `face_target` holds the facing at a rate of 0: `turn_toward` alone reads 0 as "at once", which would snap the creature
//      round to its target the moment its Rotate To had run out;
//   3. the swing in flight turns by the fight's turn clock;
//   4. the plan's dispatch reads whether a follow-up keeps that clock BEFORE it takes the follow-up off the fight's list (the edge
//      is read through that list), turns the swing's first tick by the kept clock, and hands the answer on to the swing;
//   5. `begin_npc_swing` hands it to `NpcAggro::begin_swing`, the one place the clock is started;
//   6. the timer rotation and the alert (#1829), which have no follow-ups, start the clock with every swing, and nothing
//      else begins a swing.
#include "source_pins.h"

#include <cstdio>
#include <filesystem>
#include <string>

using source_pins::between;
using source_pins::has;
using source_pins::in_order;
using source_pins::occurrences;
using source_pins::pin;
using source_pins::read_source;
using source_pins::squash;
using source_pins::without_comments;

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto attacks = without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp"));
    const auto attacks_decl = without_comments(read_source(root / "src/net/game_server/npc_attacks.inl"));
    const auto movement = without_comments(read_source(root / "src/net/game_server/npc_movement.cpp"));

    {
        const std::string rule = "swing_turn_rate ends an option's turn when its Rotate To's duration has run";
        const auto body = squash(between(movement, "double GameServer::swing_turn_rate(", "\n}\n", rule));
        pin(has(body, "double GameServer::swing_turn_rate(const aoc::world::NpcPlanOption* option, double elapsed_s) const {"), rule,
            "the time since the Rotate To was entered is handed in");
        pin(has(body, "return aoc::world::state_turn_rate(option->turn_deg_s.value_or(0.0), option->turn_for_s, elapsed_s);"),
            rule, "the option's rate goes through state_turn_rate with its turn_for_s");
        // The legacy road (`chase.tree_turn_rate` off) keeps the one rate it always had.
        pin(has(body, "if (!option || !chase.tree_turn_rate) return chase.turn_rate_deg_s;"), rule, "the legacy rate");
        std::printf("  [ok] swing_turn_rate asks state_turn_rate, with the option's duration and the caller's clock\n");
    }
    {
        const std::string rule = "face_target holds the facing at a rate of 0";
        const auto body = squash(between(movement, "void GameServer::face_target(", "\n}\n", rule));
        pin(has(body, "const double rate = rate_deg_s.value_or(turn_rate);"), rule, "the rate handed in wins over the chase's");
        pin(has(body, "const double after = rate > 0 ? aoc::world::turn_toward(before, yaw, rate, since) : before;"), rule,
            "0 is \"hold\", not turn_toward's \"at once\"");
        std::printf("  [ok] face_target holds the facing at a rate of 0\n");
    }
    {
        const std::string rule = "the swing in flight turns by the fight's turn clock";
        const auto body = squash(
            between(attacks, "if (ai.chase.turn_rate_deg_s > 0 && !struck.empty()) {", "fight.release_owed", rule));
        pin(has(body, "const double turned_s = std::chrono::duration<double>(now - fight.turn_began).count();"), rule,
            "the clock is turn_began");
        pin(has(body, "face_target(*npc, *turning_to, now, swing_turn_rate(option_in_flight, turned_s));"), rule,
            "the rate is asked with that clock");
        std::printf("  [ok] the swing in flight turns by the fight's turn clock\n");
    }
    {
        const std::string rule = "the plan's dispatch reads a follow-up's edge before it clears the list, and hands it on";
        const auto body =
            squash(between(attacks, "bool keeps_turn = false;", "fight.current_option = *chosen;", rule));
        pin(in_order(body, "keeps_turn = follow_up && aoc::abilities::follow_up_keeps_turn(plan, fight, *chosen);",
                     "fight.follow_up.clear();"),
            rule, "the edge is read while the follow-up is still owed");
        pin(has(body, "const double turned_s = keeps_turn ? std::chrono::duration<double>(now - fight.turn_began).count() : 0.0;"),
            rule, "a kept clock runs on; any other swing starts at 0");
        pin(has(body, "if (!ability_locked) face_target(npc, at, now, swing_turn_rate(&option, turned_s));"), rule,
            "the first tick turns by that clock");
        pin(has(body, "if (!begin_npc_swing(npc, at.key, at, swing, flight, now, keeps_turn, closes_gap)) return;"), rule,
            "the swing is told");
        std::printf("  [ok] the plan's dispatch reads the edge first, turns by the kept clock and tells the swing\n");
    }
    {
        const std::string rule = "begin_npc_swing hands keeps_turn to NpcAggro::begin_swing";
        const auto decl = squash(attacks_decl);
        pin(has(decl, "std::chrono::steady_clock::time_point now, bool keeps_turn = false, bool closes_gap = false);"), rule,
            "a swing starts the clock unless it is told otherwise");
        const auto body = squash(
            between(attacks, "bool GameServer::begin_npc_swing(", "std::vector<aoc::world::NpcLungeWindow> lunge_windows;", rule));
        pin(has(body, "std::chrono::steady_clock::time_point now, bool keeps_turn, bool closes_gap) {"), rule,
            "the out-of-line definition matches the declaration");
        pin(has(body, "const bool allow_empty = swing.motion_only || !swing.montage_effects.empty(); "
                      "if (!npc_aggro_.begin_swing(npc.actor_guid, target, lands_at, swing_frees_at, now, allow_empty, "
                      "landing_of, windows, keeps_turn)) return false;"),
            rule, "the last argument");
        std::printf("  [ok] begin_npc_swing hands keeps_turn to NpcAggro::begin_swing\n");
    }
    {
        const std::string rule = "the timer rotation starts the turn clock with every swing";
        pin(has(squash(attacks), "if (!begin_npc_swing(*npc, target, *who, swing, flight, now)) continue;"), rule,
            "its call names no keeps_turn");
        // The definition, the timer rotation, the plan and the alert's look before the fight (#1829, which has no
        // follow-ups either and starts the clock with its swing): a fifth caller would need its own answer.
        pin(occurrences(attacks, "begin_npc_swing(") == 4, rule, "begin_npc_swing has a caller these pins do not know");
        pin(has(squash(attacks), "if (begin_npc_swing(npc, who.key, who, it->second, 0.0, now)) {"), rule,
            "the alert's call names no keeps_turn");
        std::printf("  [ok] the timer rotation starts the clock with every swing; nothing else begins one\n");
    }
    std::printf("test_npc_turn_pins: ok\n");
    return 0;
}
