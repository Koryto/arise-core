// Aelan Ruins Upper's zero-radius spawns notice players (OURS, against retail; docs/creature-ai.md, "Aelan Ruins Upper aggroes
// anyway"): the two lines of GameServer that put `notice.ignore_zero_override_regions` to work.
//
// The rule is `world::ignores_zero_spawn_override` (test_npc_perception), the list is read by CreatureAiTuning and shipped in
// config/creature-ai.json (test_creature_ai_tuning), and the region it names is the one world.json's spawns carry (test_monster_population).
// What none of them reaches is GameServer asking the rule: `npc_spawn_aggro_radius` (what the aggressive test and the flat radius
// read) and `npc_notice_radius` (the adjusted radius and the notice line) each had read develop's global switch alone, so a region
// listed in the config changed nothing and the 311 spawns of Aelan Ruins Upper, whose override is 0, noticed nobody.
// GameServer is not a unit (a TU that includes game_server.h whole peaks at ~2.6 GB: docs/code-conventions.md, "Shape of the
// code"), so its lines are pinned the way test_class_pass_pins.cpp pins its guards: the source is read through AOC_REPO_ROOT and
// each statement is asserted as text, found by marker and never by line number, with the comments dropped first.
//
// What each pin guards, in the order of the checks below:
//   1. `npc_spawn_aggro_radius` drops a zero override the rule ignores for the placement's region;
//   2. `npc_notice_radius` asks the same rule for the same placement, for the radius it keeps and for the notice line's "from its spawn";
//   3. nothing else in the file reads the global switch on its own: a third reader would leave the region list out.
//   4. bench_creature_ai's `scan_pass`, which copies `tick_npc_attacks`' temper line for line, keeps a spawn's own radius by
//      `base_aggro_radius_cm` with the same rule's answer: without it the bench passes Aelan Ruins Upper's zero-radius spawns
//      by while the server has them notice.
#include "source_pins.h"

#include <cstdio>
#include <filesystem>
#include <string>

using source_pins::between;
using source_pins::has;
using source_pins::occurrences;
using source_pins::pin;
using source_pins::read_source;
using source_pins::squash;
using source_pins::without_comments;

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto attacks = without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp"));

    // What a reader of the rule hands `ignores_zero_spawn_override`: the global switch, the list, the placement's own region.
    const std::string asks_the_rule =
        "rule.ignore_zero_spawn_override, rule.ignore_zero_override_regions, placement->region)";
    {
        const std::string rule = "npc_spawn_aggro_radius drops a zero override that the region's rule ignores";
        const auto body = squash(between(attacks, "std::optional<double> GameServer::npc_spawn_aggro_radius(", "\n}\n", rule));
        pin(has(body, "aoc::world::ignores_zero_spawn_override("), rule, "it does not ask the rule");
        pin(has(body, asks_the_rule), rule, "it asks without the global switch, the list or the placement's region");
        pin(has(body, asks_the_rule + " && *placement->aggro_radius_override_cm <= 0.0) return std::nullopt;"), rule,
            "only an override of 0 or less is dropped, and only once the rule ignores it");
        std::printf("  [ok] npc_spawn_aggro_radius asks the rule with the global switch, the list and the placement's region\n");
    }
    {
        const std::string rule = "npc_notice_radius asks the region's rule for the radius and for the notice line";
        const auto body = squash(between(attacks, "GameServer::npc_notice_radius(", "\n}\n", rule));
        pin(has(body, "aoc::world::ignores_zero_spawn_override("), rule, "it does not ask the rule");
        pin(has(body, asks_the_rule), rule, "it asks without the global switch, the list or the placement's region");
        pin(has(body, "!(ignore_zero && *spawn <= 0.0)"), rule, "\"from its spawn\" still counts a zero the rule ignores");
        pin(has(body, "base_aggro_radius_cm(temper, spawn, rule.spawn_override, ignore_zero)"), rule,
            "the radius is not made with the answer the notice line was made with");
        std::printf("  [ok] npc_notice_radius makes the radius and the notice line by the same answer of the rule\n");
    }
    {
        const std::string rule = "nothing but the rule reads the global switch";
        // Each call hands the switch over once, as its first argument; a read of it anywhere else is a reader of the switch alone.
        pin(occurrences(attacks, "rule.ignore_zero_spawn_override") == occurrences(attacks, "aoc::world::ignores_zero_spawn_override("),
            rule, "a reader of the switch that does not go through the rule leaves the region list out");
        pin(occurrences(attacks, "ignore_zero_spawn_override") == occurrences(attacks, "rule.ignore_zero_spawn_override"), rule,
            "the switch is read through something that is not the notice rule");
        pin(occurrences(attacks, "aoc::world::ignores_zero_spawn_override(") == 2, rule,
            "the rule has a caller these pins do not know");
        std::printf("  [ok] the global switch is read through the rule, at two places\n");
    }
    {
        const std::string rule = "bench_creature_ai keeps a spawn's own radius by the server's rule";
        const auto bench = without_comments(read_source(root / "src/tools/bench_creature_ai.cpp"));
        const auto body = squash(between(bench, "size_t scan_pass(", "\n}\n", rule));
        pin(has(body, "own_temper.aggro_radius_cm = base_aggro_radius_cm(own_temper, spawn.aggro_radius_override_cm, "
                      "notice.spawn_override, ignores_zero_spawn_override(notice.ignore_zero_spawn_override, "
                      "notice.ignore_zero_override_regions, spawn.region));"),
            rule, "the bench keeps a spawn's own radius by something other than the server's rule");
        pin(has(bench, "CreatureAiTuning::load(runtime / \"config/creature-ai.json\")"), rule,
            "the bench does not read the runtime's config/creature-ai.json");
        std::printf("  [ok] bench_creature_ai keeps a spawn's own radius by config/creature-ai.json's notice rule\n");
    }
    std::printf("test_zero_override_region_pins: ok\n");
    return 0;
}
