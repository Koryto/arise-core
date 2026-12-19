// This server's creature AI switches (world/creature_ai_tuning.h;
// config/creature-ai.json; docs/creature-ai.md): a missing file is every
// switch ON at the documented numbers, the shipped file says exactly the
// same, a partial file overrides only what it names, and a malformed one is
// the defaults again -- never a throw.
#undef NDEBUG
#include "world/creature_ai_tuning.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using aoc::world::CreatureAiTuning;

namespace {

std::filesystem::path scratch(const char* name, const std::string& text) {
    const auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    return path;
}

void the_defaults(const CreatureAiTuning& t) {
    assert(t.grounding.enabled);
    assert(t.grounding.step_height_cm == 50);
    assert(t.grounding.blind_grade == 0.25);
    assert(t.grounding.blind_rise_max_cm == 250);
    assert(t.grounding.airborne_grace_seconds == 1.5);
    assert(t.grounding.standing_match_cm == 300);
    assert(t.grounding.mounted_band_cm == 250);
    // A rider is on a floor while the mount's moves walk (Discord bug #16).
    assert(t.grounding.rider_by_movement_mode);
    assert(t.trail_chase.enabled);
    assert(t.trail_chase.spacing_cm == 50);
    assert(t.trail_chase.rise_cm == 20);
    assert(t.trail_chase.walk_grade == 1.0);
    assert(t.trail_chase.break_drop_cm == 50);
    assert(t.trail_chase.break_gap_cm == 1500);
    assert(t.trail_chase.limit_points == 512);
    assert(t.trail_chase.direct_cm == 300);
    assert(t.trail_chase.blind_hop_cm == 1500);
    assert(t.trail_chase.corridor_cm == 60);
    assert(t.trail_chase.waypoint_reached_cm == 60);
    assert(t.trail_chase.lookahead_points == 64);
    assert(t.trail_chase.straight_without_walked_way);
    assert(t.trail_chase.max_detour_ratio == 2.0);
    assert(t.reach_3d);
    assert(t.ignore_airborne);
    // Hotfix 2: every retail rule on, the server's own give-ups off.
    assert(t.notice.retail_senses && t.notice.level_curve && t.notice.use_set_level);
    assert(t.notice.detection_interval && t.notice.not_while_fighting && t.notice.cap_cm == 0);
    // Aggro verification: the spawn's own AggroRadius over the class's.
    assert(t.notice.spawn_override && !t.notice.ignore_zero_spawn_override);
    // Retail default (owner decision 2026-12-11, #1905): no region ignores zero spawn overrides by default.
    assert(t.notice.ignore_zero_override_regions.empty());
    // Aggro calibration: a first notice only at a gather that admits them
    // (C1), and a creature that turns at 360 deg/s, a swing at its own tree's
    // Rotate To speed (C4).
    assert(t.notice.gather_perceives);
    assert(t.chase.turn_rate_deg_s == 360 && t.chase.tree_turn_rate);
    assert(t.targeting.soft_claim);
    assert(t.social.enabled);
    assert(t.attacks.tree_plans && t.attacks.facing_gate && t.attacks.cooldown_after_swing);
    assert(t.attacks.stop_per_ability);
    // Review of hotfix 2: a no-blow option with a follow-up plays, a dropped
    // ability keeps its legacy timer, an unsound plan is refused.
    assert(t.attacks.motion_only && t.attacks.legacy_timers && t.attacks.refuse_unsound);
    // #1545: a no-damage stance that only an unrun transition ends is not chosen.
    assert(t.attacks.refuse_stuck_stances);
    // Round 2: a rolled cooldown is drawn, a recursive hit's damage lands.
    assert(t.attacks.rolled_cooldowns && t.attacks.recursive_damage);
    // Round 2, stage 2: hit windows land in their volumes, on every player in
    // them, a charge travels, and a creature's hit applies its effects.
    assert(t.attacks.hit_windows && t.attacks.hit_volumes && t.attacks.volume_slack_cm == 100);
    // #1357: the Arcane plants' Ring of Apnea falls in its own sphere, not by
    // its Special Attacks gate's 1800 cm; #1720: the Reapers' Guillotine and
    // Slice fall in their boxes, not anywhere within their 800 cm gate.
    assert((t.attacks.dealt_in_place == std::vector<std::string>{"PlantMonster_Arcane_RingofApnea", "BloodCultist_RottenEruption",
                                                                 "SkeletonReaper_Guillotine", "SkeletonReaper_Slice"}));
    assert(t.attacks.multi_target && t.attacks.charge_travel && t.attacks.release_held);
    // The creature's movement updates carry RepRootMotion for a swing whose lunge rows are marked root motion
    // (docs/creature-lunges.md, "Root motion on the wire").
    assert(t.attacks.root_motion_wire);
    // Bug 3 (2026-10-28): a plan's shot whose damage is the ground it leaves
    // resolves -- the goblin shamans' Oozing Bomb.
    assert(t.attacks.zone_shots);
    // #1056 / #1385: a lock-on blow lands as its targeting record's bCheckValidity says, capped by gate + grace.
    assert(t.attacks.lock_on_validity && t.attacks.lock_on_max_grace_cm == 400);
    // #1655: a homing lunge is cut when its target is past gate + grace as its window opens.
    assert(t.attacks.lunge_within_reach && t.attacks.arcing_at_spot);
    assert(t.creature_effects.on_hit && t.creature_effects.self && t.creature_effects.dots &&
           t.creature_effects.cc_on_players && t.creature_effects.aura_ticks);
    // #1805: eight adds a chain, a world boss (elite rank 5) none.
    assert(t.adds.max_per_chain == 8 && t.adds.uncapped_elite_rank == 5);
    assert(t.chase.tree_arrival && t.chase.tree_speed);
    assert(t.chase.park_at_arrival && t.chase.resume_beyond_cm == 25);
    assert(t.chase.follow && t.chase.follow_settle_s == 0.15);
    assert(t.chase.separation);
    assert(t.describe().find("chase: separation ON, tree arrival ON") != std::string::npos);
    assert(t.leash.class_distance && t.leash.spawn_override && t.leash.min_spawn_override_cm == 4000.0 &&
           t.leash.cap_cm == 0 && t.leash.tree_delay && t.leash.nav_abuse_leashes);
    assert(t.leash.tree_location && t.leash.tree_reset);
    assert(t.evade.enabled);
    assert(t.evade.unreachable_seconds == 5.0);
    assert(t.evade.unreachable_decay_per_second == 0.25);
    assert(!t.evade.no_contact_enabled);
    assert(t.evade.no_contact_seconds == 15.0);
    assert(t.evade.ignore_after_seconds == 0.0);
    assert(!t.give_up.enabled && t.give_up.seconds == 20.0);
    assert(t.leash_walk.along_footsteps);
    assert(t.leash_walk.footstep_spacing_cm == 100);
    assert(t.leash_walk.footstep_limit == 256);
    assert(t.leash_walk.tree_speed && t.leash_walk.legacy_speed_factor == 1.5);
    assert(t.ambient_walk.enabled);   // config/creature-ai.json: on by default
    assert(t.heal.on_walk_home);
    assert(t.heal.on_let_go);
    assert(t.heal.regeneration);
    assert(t.smoothing.server_time);
    // Hotfix 2 stage 4: a creature's blow by retail's formula.
    assert(t.damage.power_mult && t.damage.school_by_element && t.damage.rolls && t.damage.fractional);
    // The structures on the landscape, and the scan near players only.
    assert(t.collision.enabled && t.collision.slide && t.collision.stuck_unreachable && !t.collision.navmesh_only);
    assert(t.collision.spawn_search_cm == 1000 && t.collision.stuck_home_seconds == 5.0 &&
           t.collision.exclude_submerged_cm == 50.0);
    assert(t.activity.near_players_only && t.activity.margin_cm == 2000);
    // Round 2: line of sight, asked everywhere retail asks it, at retail's numbers.
    const auto& s = t.sight;
    assert(s.enabled && s.notice && s.social && s.options && s.at_use && s.on_hit && s.chase_arrival);
    assert(s.cache_s == 2.0 && s.cleanup_s == 30.0 && s.terrain_step_cm == 100 && s.terrain_tolerance_cm == 25);
    assert(s.eye_height_cm == 64 && s.pawn_retry_cm == 8000 && s.capsule_retry_cm == 2000 && s.skip_blocking_volumes);
    const auto los = s.los();
    assert(los.eye_height_cm == 64 && los.pawn_retry_cm == 8000 && los.capsule_retry_cm == 2000 &&
           los.terrain_step_cm == 100 && los.terrain_tolerance_cm == 25 && los.skip_blocking_volumes);
    // Round 2, stage 4: the respawn is a new actor on its own clock, and a
    // boss's corpse keeps a boss's times.
    assert(t.respawn.independent_of_corpse && t.respawn.boss_corpse_times);
    // A population slot draws over every alternative at each respawn, its kind included (the operator, 2026-11-25:
    // "alles muss dynamisch gewürfelt werden"), and its point stands 2 m from any other on its floor
    // (docs/monster-population.md, "A slot keeps its kind", "Hunting mix", "Spacing").
    assert(t.respawn.redraw_kind && t.respawn.spacing_cm == 200);
    // Guards: creatures fight each other as retail's guards do; the floor, a
    // player's PvP, the loot, the quest credit and bInCombat are off.
    const auto& g = t.guards;
    assert(g.enabled && g.scope == "guards" && g.context_walk && g.notice_creatures && g.npc_detection_intervals);
    assert(g.protect_players && g.protect_from_players && g.creatures_notice_guards && g.fight_back);
    assert(g.chase_run_speed);
    assert(!g.lethal && g.kill_credit == "top_damager" && !g.credit_loot && !g.credit_quests);
    assert(g.third_party_hits && g.third_party_radius_cm == 1500 && g.third_party_field == 171);
    assert(!g.combat_info && g.active == "open");
    // bInCombat against a player is retail's and on (#385).
    assert(g.combat_info_players);
}

}  // namespace

int main() {
    {
        // No file: the struct's own defaults, every switch ON.
        const auto t = CreatureAiTuning::load(std::filesystem::temp_directory_path() / "no-such-creature-ai.json");
        the_defaults(t);
        assert(t.problems.empty());
        // The log line names every switch, and the numbers that matter.
        const auto line = t.describe();
        assert(line.find("grounded z ON (step 50 cm, blind grade 0.25)") != std::string::npos);
        assert(line.find("trail chase ON (spacing 50 cm, approach within 300 cm, blind hop 1500 cm)") !=
               std::string::npos);
        assert(line.find("3D reach ON") != std::string::npos);
        assert(line.find("airborne not noticed ON, rider grounded by its mount's moves ON") != std::string::npos);
        assert(line.find("evade ON (unreachable 5.0 s, no contact OFF, ignored 0.0 s after)") != std::string::npos);
        assert(line.find("leash along footsteps ON") != std::string::npos);
        assert(line.find("heal on walk home ON, heal on let go ON, regeneration ON") != std::string::npos);
        assert(line.find("update timestamps (h31) ON") != std::string::npos);
        // Every hotfix 2 switch is named.
        for (const char* named :
             {"straight without a walked way ON",
              "retail senses ON, spawn's own radius ON, level curve ON",
              "set level ON",
              "detection interval ON, first notice at a gather ON, not while fighting ON", "cap none",
              "soft claim ON", "social ON",
              "park at arrival ON (runs again 25 cm past its stop), turn 360 deg/s (a swing at its tree's own "
              "RotateTo speed); leash:",
              "tree plans ON", "facing gate ON", "cooldown after swing ON", "tree arrival ON", "tree speed ON",
              "class distance ON, spawn override ON (cap none, min override 4000 cm)", "tree delay ON", "nav abuse leashes ON", "tree location ON",
              "tree reset ON", "give up OFF", "leash walk tree speed ON",
              "park at arrival ON (runs again 25 cm past its stop)", "stop per ability ON",
              "motion only ON, legacy timers ON, refuse unsound ON, refuse stuck stances ON, rolled cooldowns ON",
              "rolled cooldowns ON, recursive damage ON, stop per ability ON",
              "stop per ability ON, hit windows ON, hit volumes ON (slack 100 cm, 4 dealt in place), multi target ON,"
              " charge travel ON,"
              " release held ON, root motion wire ON,"
              " zone shots ON, lock-on validity ON (grace 400 cm), lunge within reach ON, arcing at spot ON; creature effects:"
              " on hit ON, self ON,"
              " dots ON, cc on players ON,"
              " aura ticks ON;",
              "follow ON (stops 0.15 s after its target holds still)",
              "trail detour limit x2.0",
              "damage: power mult ON, school by element ON, rolls ON, fractional ON",
              "collision ON (slide ON, stuck is unreachable ON, every solid rock, spawn search 1000 cm, stuck walk "
              "home 5.0 s)",
              "scan near players only ON (margin 2000 cm); line of sight ON; respawn independent of the corpse ON"})
            assert(line.find(named) != std::string::npos);
        // The sight block's own line.
        assert(t.describe_sight() ==
               "notice ON, social ON, options ON, at use ON, on hit ON, chase arrival ON; cache 2.0 s (swept every "
               "30 s), eye 64 cm, top retry 8000 cm to a pawn and 2000 cm to a capsule, landscape every 100 cm (25 "
               "cm under), BlockingVolumes pass Visibility");
        // The guards block's own line, and its switch at the end of the main one.
        assert(t.describe_guards() ==
               "scope guards, context walk ON, notice creatures ON (NPCDetectionInterval, heightened while "
               "fighting), protect players ON (from players ON), creatures notice guards ON, fight back ON, chase "
               "at run speed ON, lethal floor OFF, kill credit top_damager (loot OFF, quests OFF), third-party hits "
               "ON (within 1500 cm, field 171), combat info OFF, active open");
        assert(line.find("; respawn independent of the corpse ON; guards ON") != std::string::npos);
        // The respawn block's own line.
        assert(t.describe_respawn() ==
               "independent of the corpse ON (a new actor on a channel and a NetGUID block of its own, its respawn "
               "time after the death; the corpse lies on its own clock and closes Destroyed); boss corpse times ON "
               "(20 s emptied, public 120 s, gone 240 s); redraw kind ON (a respawn draws over every alternative of "
               "its slot); spacing 200 cm");
        std::printf("  [ok] a missing file is every switch at its documented default, every one named\n");
    }
    {
        // The shipped file says exactly what the defaults say: switching a
        // default is a change to both, never to one.
        const auto t = CreatureAiTuning::load(AOC_TEST_CREATURE_AI_JSON);
        the_defaults(t);
        assert(t.problems.empty());
        std::printf("  [ok] config/creature-ai.json is the struct's defaults\n");
    }
    {
        // A partial file overrides only what it names.
        const auto path = scratch("creature-ai-partial.json",
                                  R"({"grounding": {"step_height_cm": 45}, "evade": {"enabled": false},
                                      "reach_3d": {"enabled": false}, "trail_chase": {"limit_points": 100}})");
        const auto t = CreatureAiTuning::load(path);
        assert(t.problems.empty());
        assert(t.grounding.enabled && t.grounding.step_height_cm == 45 && t.grounding.blind_grade == 0.25);
        assert(!t.evade.enabled && t.evade.unreachable_seconds == 5.0 && !t.evade.no_contact_enabled);
        assert(!t.reach_3d && t.ignore_airborne);
        assert(t.trail_chase.limit_points == 100 && t.trail_chase.spacing_cm == 50);
        assert(t.heal.on_walk_home && t.leash_walk.along_footsteps && t.smoothing.server_time);
        assert(t.describe().find("evade OFF") != std::string::npos);
        assert(t.describe().find("3D reach OFF") != std::string::npos);
        std::filesystem::remove(path);
        std::printf("  [ok] a partial file overrides only the keys it has\n");
    }
    {
        // Each switch reads back off.
        const auto path = scratch("creature-ai-off.json",
                                  R"({"grounding": {"enabled": false, "rider_by_movement_mode": false},
                                      "trail_chase": {"enabled": false},
                                      "reach_3d": {"enabled": false}, "notice": {"ignore_airborne": false},
                                      "evade": {"enabled": false, "no_contact_enabled": false},
                                      "leash_walk": {"along_footsteps": false},
                                      "heal": {"on_walk_home": false, "on_let_go": false},
                                      "smoothing": {"server_time": false},
                                      "collision": {"enabled": false, "slide": false, "stuck_unreachable": false,
                                                    "navmesh_only": true, "spawn_search_cm": 200,
                                                    "stuck_home_seconds": 2.5},
                                      "activity": {"near_players_only": false, "margin_cm": 500},
                                      "sight": {"enabled": false, "notice": false, "social": false,
                                                "options": false, "at_use": false, "on_hit": false,
                                                "chase_arrival": false, "cache_s": 1.0, "cleanup_s": 10,
                                                "terrain_step_cm": 50, "terrain_tolerance_cm": 10,
                                                "eye_height_cm": 70, "pawn_retry_cm": 4000,
                                                "capsule_retry_cm": 1000, "skip_blocking_volumes": false},
                                      "respawn": {"independent_of_corpse": false, "boss_corpse_times": false,
                                                  "redraw_kind": false, "spacing_cm": 0}})");
        const auto t = CreatureAiTuning::load(path);
        assert(t.problems.empty());
        assert(!t.respawn.independent_of_corpse && !t.respawn.boss_corpse_times);
        assert(!t.respawn.redraw_kind && t.respawn.spacing_cm == 0);
        assert(t.describe().find("; respawn independent of the corpse OFF") != std::string::npos);
        assert(t.describe_respawn() ==
               "independent of the corpse OFF (one actor per point, standing back up in place once its corpse has "
               "gone, as before); boss corpse times OFF; redraw kind OFF (a slot keeps the kind its load roll gave it, "
               "huntable or not); spacing 0 cm");
        const auto& s = t.sight;
        assert(!s.enabled && !s.notice && !s.social && !s.options && !s.at_use && !s.on_hit && !s.chase_arrival);
        assert(s.cache_s == 1.0 && s.cleanup_s == 10 && s.terrain_step_cm == 50 && s.terrain_tolerance_cm == 10);
        assert(s.eye_height_cm == 70 && s.pawn_retry_cm == 4000 && s.capsule_retry_cm == 1000);
        assert(!s.skip_blocking_volumes && !s.los().skip_blocking_volumes && s.los().eye_height_cm == 70);
        assert(!s.asks(true) && !s.asks(false));
        assert(t.describe().find("; line of sight OFF") != std::string::npos);
        assert(t.describe_sight() == "OFF (creatures see through everything, as before)");
        // On, each use read alone; a step under 10 cm is refused.
        const auto partial = scratch("creature-ai-sight-partial.json",
                                     R"({"sight": {"notice": false, "terrain_step_cm": 5}})");
        const auto u = CreatureAiTuning::load(partial);
        assert(u.problems.size() == 1 && u.sight.terrain_step_cm == 100);
        assert(u.sight.asks(u.sight.social) && !u.sight.asks(u.sight.notice));
        assert(u.describe_sight().find("notice OFF, social ON") == 0);
        std::filesystem::remove(partial);
        assert(!t.grounding.enabled && !t.trail_chase.enabled && !t.reach_3d && !t.ignore_airborne);
        assert(!t.grounding.rider_by_movement_mode && !t.ground_rule().rider_by_movement_mode);
        assert(t.describe().find("airborne not noticed OFF, rider grounded by its mount's moves OFF") !=
               std::string::npos);
        assert(!t.evade.enabled && !t.evade.no_contact_enabled && !t.leash_walk.along_footsteps);
        assert(!t.heal.on_walk_home && !t.heal.on_let_go);
        assert(!t.smoothing.server_time);
        assert(!t.collision.enabled && !t.collision.slide && !t.collision.stuck_unreachable &&
               t.collision.navmesh_only && t.collision.spawn_search_cm == 200 &&
               t.collision.stuck_home_seconds == 2.5);
        assert(!t.activity.near_players_only && t.activity.margin_cm == 500);
        assert(t.describe().find("grounded z OFF, trail chase OFF") != std::string::npos);
        assert(t.describe().find("update timestamps (h31) OFF") != std::string::npos);
        assert(t.describe().find("collision OFF; scan near players only OFF") != std::string::npos);
        std::filesystem::remove(path);
        std::printf("  [ok] every switch reads back off\n");
    }
    {
        // Each hotfix 2 switch reads back off, and the old numbers back in:
        // `notice.cap_cm` 1500, `leash.cap_cm` 6000, the 1.5 walk home, the
        // 15 s no-contact evade and ignore, the 20 s give-up.
        const auto path = scratch("creature-ai-hotfix2-off.json",
                                  R"({"trail_chase": {"straight_without_walked_way": false, "max_detour_ratio": 0},
                                      "notice": {"retail_senses": false, "level_curve": false, "use_set_level": false,
                                                 "detection_interval": false, "not_while_fighting": false,
                                                 "gather_perceives": false, "spawn_override": false,
                                                 "cap_cm": 1500},
                                      "targeting": {"soft_claim": false}, "social": {"enabled": false},
                                      "attacks": {"tree_plans": false, "facing_gate": false,
                                                  "cooldown_after_swing": false, "stop_per_ability": false,
                                                  "motion_only": false, "legacy_timers": false,
                                                  "refuse_unsound": false, "refuse_stuck_stances": false,
                                                  "rolled_cooldowns": false, "recursive_damage": false,
                                                  "hit_windows": false, "hit_volumes": false, "volume_slack_cm": 0,
                                                  "dealt_in_place": [],
                                                  "multi_target": false, "charge_travel": false,
                                                  "release_held": false, "root_motion_wire": false,
                                                  "zone_shots": false, "lock_on_validity": false,
                                                  "lock_on_max_grace_cm": 0, "lunge_within_reach": false,
                                                  "arcing_at_spot": false},
                                      "creature_effects": {"on_hit": false, "self": false, "dots": false,
                                                           "cc_on_players": false, "aura_ticks": false},
                                      "adds": {"max_per_chain": 3, "uncapped_elite_rank": 0},
                                      "chase": {"tree_arrival": false, "tree_speed": false,
                                                "park_at_arrival": false, "resume_beyond_cm": 40,
                                                "follow": false, "follow_settle_s": 0.3,
                                                "turn_rate_deg_s": 0, "tree_turn_rate": false,
                                                "separation": false},
                                      "leash": {"class_distance": true, "cap_cm": 6000, "tree_delay": false,
                                                "nav_abuse_leashes": false, "tree_location": false,
                                                "tree_reset": false},
                                      "evade": {"no_contact_enabled": true, "ignore_after_seconds": 15},
                                      "give_up": {"enabled": true, "seconds": 20},
                                      "leash_walk": {"tree_speed": false, "legacy_speed_factor": 1.5},
                                      "ambient_walk": {"enabled": false},
                                      "heal": {"regeneration": false},
                                      "damage": {"power_mult": false, "school_by_element": false,
                                                 "rolls": false, "fractional": false}})");
        const auto t = CreatureAiTuning::load(path);
        assert(t.problems.empty());
        assert(!t.trail_chase.straight_without_walked_way && t.trail_chase.max_detour_ratio == 0);
        assert(t.chase_rule().max_detour_ratio == 0);
        assert(!t.notice.retail_senses && !t.notice.level_curve && !t.notice.use_set_level);
        assert(!t.notice.detection_interval && !t.notice.not_while_fighting && t.notice.cap_cm == 1500);
        assert(!t.notice.gather_perceives && t.chase.turn_rate_deg_s == 0 && !t.chase.tree_turn_rate);
        assert(!t.notice.spawn_override && t.describe().find("spawn's own radius OFF") != std::string::npos);
        assert(!t.targeting.soft_claim && !t.social.enabled);
        assert(!t.attacks.tree_plans && !t.attacks.facing_gate && !t.attacks.cooldown_after_swing);
        assert(!t.attacks.stop_per_ability);
        assert(!t.attacks.motion_only && !t.attacks.legacy_timers && !t.attacks.refuse_unsound);
        assert(!t.attacks.refuse_stuck_stances);
        assert(!t.attacks.rolled_cooldowns && !t.attacks.recursive_damage);
        assert(!t.attacks.hit_windows && !t.attacks.hit_volumes && t.attacks.volume_slack_cm == 0);
        assert(t.attacks.dealt_in_place.empty());
        assert(!t.attacks.multi_target && !t.attacks.charge_travel && !t.attacks.zone_shots);
        assert(!t.attacks.lock_on_validity && t.attacks.lock_on_max_grace_cm == 0 && !t.attacks.lunge_within_reach &&
               !t.attacks.arcing_at_spot);
        assert(!t.attacks.release_held && t.describe().find("release held OFF") != std::string::npos);
        assert(!t.attacks.root_motion_wire && t.describe().find("root motion wire OFF") != std::string::npos);
        assert(!t.creature_effects.on_hit && !t.creature_effects.self && !t.creature_effects.dots &&
               !t.creature_effects.cc_on_players && !t.creature_effects.aura_ticks);
        assert(t.adds.max_per_chain == 3 && t.adds.uncapped_elite_rank == 0);
        assert(!t.chase.tree_arrival && !t.chase.tree_speed);
        assert(!t.chase.park_at_arrival && t.chase.resume_beyond_cm == 40);
        assert(!t.chase.follow && t.chase.follow_settle_s == 0.3);
        assert(!t.chase.separation && t.describe().find("chase: separation OFF,") != std::string::npos);
        assert(t.leash.cap_cm == 6000 && !t.leash.tree_delay && !t.leash.nav_abuse_leashes);
        assert(!t.leash.tree_location && !t.leash.tree_reset);
        assert(t.evade.no_contact_enabled && t.evade.ignore_after_seconds == 15);
        assert(t.give_up.enabled && t.give_up.seconds == 20);
        assert(!t.leash_walk.tree_speed && t.leash_walk.legacy_speed_factor == 1.5);
        assert(!t.ambient_walk.enabled);
        assert(!t.heal.regeneration);
        assert(!t.damage.power_mult && !t.damage.school_by_element && !t.damage.rolls && !t.damage.fractional);
        const auto line = t.describe();
        assert(line.find("damage: power mult OFF, school by element OFF, rolls OFF, fractional OFF") !=
               std::string::npos);
        assert(line.find("retail senses OFF") != std::string::npos);
        assert(line.find("cap 1500 cm") != std::string::npos);
        assert(line.find("class distance ON, spawn override ON (cap 6000 cm, min override 4000 cm)") != std::string::npos);
        assert(line.find("give up ON (20 s)") != std::string::npos);
        assert(line.find("leash walk tree speed OFF (x1.50)") != std::string::npos);
        assert(line.find("regeneration OFF") != std::string::npos);
        assert(line.find("park at arrival OFF, turn instant;") != std::string::npos);
        assert(line.find("tree speed OFF, follow OFF, park at arrival OFF, turn instant;") != std::string::npos);
        assert(line.find("first notice at a gather OFF") != std::string::npos);
        assert(line.find("motion only OFF, legacy timers OFF, refuse unsound OFF") !=
               std::string::npos);
        assert(line.find("rolled cooldowns OFF, recursive damage OFF, stop per ability OFF, hit windows OFF, hit"
                         " volumes OFF, multi target OFF, charge travel OFF, release held OFF, root motion wire OFF,"
                         " zone shots OFF,"
                         " lock-on validity OFF, lunge within reach OFF, arcing at spot OFF;"
                         " creature effects: on hit OFF,"
                         " self OFF,"
                         " dots OFF, cc on players OFF, aura ticks OFF;") != std::string::npos);
        assert(line.find("trail detour limit OFF") != std::string::npos);
        assert(line.find("evade ON (unreachable 5.0 s, no contact 15.0 s, ignored 15.0 s after)") !=
               std::string::npos);
        // `leash.class_distance` off is the old 6000 cm whatever `cap_cm` says.
        const auto off = scratch("creature-ai-class-distance-off.json", R"({"leash": {"class_distance": false}})");
        assert(CreatureAiTuning::load(off).describe().find("class distance OFF, spawn override ON (cap 6000 cm, min override 4000 cm)") != std::string::npos);
        std::filesystem::remove(off);
        std::filesystem::remove(path);
        std::printf("  [ok] every hotfix 2 switch reads back off, and the old numbers back in\n");
    }
    {
        // The guards block reads back off, its words checked: a word it does
        // not know keeps the default and is named.
        const auto path = scratch("creature-ai-guards-off.json",
                                  R"({"guards": {"enabled": false, "scope": "all", "context_walk": false,
                                                 "notice_creatures": false, "npc_detection_intervals": false,
                                                 "protect_players": false, "protect_from_players": true,
                                                 "creatures_notice_guards": false, "fight_back": false,
                                                 "chase_run_speed": false,
                                                 "lethal": true, "kill_credit": "damagers", "credit_loot": true,
                                                 "credit_quests": true, "third_party_hits": false,
                                                 "third_party_radius_cm": 900, "third_party_field": 170,
                                                 "combat_info": true, "combat_info_players": false,
                                                 "active": "senses"}})");
        const auto t = CreatureAiTuning::load(path);
        assert(t.problems.empty());
        const auto& g = t.guards;
        assert(!g.enabled && g.scope == "all" && !g.context_walk && !g.notice_creatures &&
               !g.npc_detection_intervals);
        assert(!g.protect_players && g.protect_from_players && !g.creatures_notice_guards && !g.fight_back);
        assert(!g.chase_run_speed);
        assert(g.lethal && g.kill_credit == "damagers" && g.credit_loot && g.credit_quests);
        assert(!g.third_party_hits && g.third_party_radius_cm == 900 && g.third_party_field == 170);
        assert(g.combat_info && !g.combat_info_players && g.active == "senses");
        assert(t.describe_guards() == "OFF (no creature fights another, as before)");
        assert(t.describe().find("; guards OFF") != std::string::npos);
        std::filesystem::remove(path);
        const auto words = scratch("creature-ai-guards-words.json",
                                   R"({"guards": {"scope": "everyone", "kill_credit": "first", "active": "always",
                                                  "third_party_field": 3, "lethal": true}})");
        const auto u = CreatureAiTuning::load(words);
        assert(u.problems.size() == 4);
        assert(u.guards.scope == "guards" && u.guards.kill_credit == "top_damager" && u.guards.active == "open" &&
               u.guards.third_party_field == 171 && u.guards.lethal);
        assert(u.describe_guards().find("lethal floor ON") != std::string::npos);
        std::filesystem::remove(words);
        std::printf("  [ok] the guards block reads back off, an unknown word is its default\n");
    }
    {
        // #1357: `attacks.dealt_in_place` is a list of ability names; one
        // entry that is not a string keeps the default list and is named.
        const auto names = scratch("creature-ai-in-place.json",
                                   R"({"attacks": {"dealt_in_place": ["A_Ring", "B_Ring"]}})");
        const auto t = CreatureAiTuning::load(names);
        assert(t.problems.empty() && t.attacks.dealt_in_place == std::vector<std::string>({"A_Ring", "B_Ring"}));
        assert(t.describe().find("(slack 100 cm, 2 dealt in place)") != std::string::npos);
        std::filesystem::remove(names);
        const auto mixed = scratch("creature-ai-in-place-bad.json",
                                   R"({"attacks": {"dealt_in_place": ["A_Ring", 3]}})");
        const auto u = CreatureAiTuning::load(mixed);
        assert(u.problems.size() == 1 && u.problems.front() == "attacks.dealt_in_place is not a list of strings");
        assert(u.attacks.dealt_in_place == CreatureAiTuning{}.attacks.dealt_in_place);
        std::filesystem::remove(mixed);
        std::printf("  [ok] dealt_in_place reads a list of names, a malformed one keeps the default\n");
    }
    {
        // #1385: `attacks.lock_on_max_grace_cm` accepts 0 (disabled) or positive
        // numbers, and rejects negative/non-number values back to default 400.
        const auto custom = scratch("creature-ai-lock-on-grace.json",
                                    R"({"attacks": {"lock_on_max_grace_cm": 250}})");
        const auto t = CreatureAiTuning::load(custom);
        assert(t.problems.empty() && t.attacks.lock_on_max_grace_cm == 250);
        assert(t.describe().find("lock-on validity ON (grace 250 cm), lunge within reach ON, arcing at spot ON;") != std::string::npos);
        std::filesystem::remove(custom);
        const auto off = scratch("creature-ai-lock-on-grace-off.json",
                                 R"({"attacks": {"lock_on_max_grace_cm": 0}})");
        const auto u = CreatureAiTuning::load(off);
        assert(u.problems.empty() && u.attacks.lock_on_max_grace_cm == 0);
        assert(u.describe().find("lock-on validity ON, lunge within reach ON, arcing at spot ON;") != std::string::npos);
        std::filesystem::remove(off);
        const auto bad = scratch("creature-ai-lock-on-grace-bad.json",
                                 R"({"attacks": {"lock_on_max_grace_cm": -50}})");
        const auto v = CreatureAiTuning::load(bad);
        assert(v.problems.size() == 1 && v.attacks.lock_on_max_grace_cm == 400);
        std::filesystem::remove(bad);
        std::printf("  [ok] lock_on_max_grace_cm reads 0 or positive cm, malformed keeps default\n");
    }
    {
        // Retail-default optional switches: notice.ignore_zero_spawn_override (default false)
        // and leash.spawn_override (default true) toggle cleanly without affecting other keys.
        const auto on = scratch("creature-ai-wave-a-switches.json",
                                R"({"notice": {"ignore_zero_spawn_override": true}, "leash": {"spawn_override": false}})");
        const auto t = CreatureAiTuning::load(on);
        assert(t.problems.empty() && t.notice.ignore_zero_spawn_override && !t.leash.spawn_override);
        assert(t.describe().find("spawn's own radius ON (ignore zero)") != std::string::npos);
        assert(t.describe().find("class distance ON, spawn override OFF (cap none)") != std::string::npos);
        std::filesystem::remove(on);
        std::printf("  [ok] notice.ignore_zero_spawn_override and leash.spawn_override toggle cleanly\n");
    }
    {
        // #2001: leash.min_spawn_override_cm accepts 0 (strict retail) or positive cm,
        // and rejects negative/non-number values back to default 4000.
        const auto zero = scratch("creature-ai-leash-min-zero.json",
                                  R"({"leash": {"min_spawn_override_cm": 0}})");
        const auto z = CreatureAiTuning::load(zero);
        assert(z.problems.empty() && z.leash.min_spawn_override_cm == 0.0);
        assert(z.describe().find("class distance ON, spawn override ON (cap none),") != std::string::npos);
        std::filesystem::remove(zero);
        const auto custom = scratch("creature-ai-leash-min-custom.json",
                                    R"({"leash": {"min_spawn_override_cm": 5000}})");
        const auto c = CreatureAiTuning::load(custom);
        assert(c.problems.empty() && c.leash.min_spawn_override_cm == 5000.0);
        assert(c.describe().find("class distance ON, spawn override ON (cap none, min override 5000 cm),") !=
               std::string::npos);
        std::filesystem::remove(custom);
        for (const char* bad : {R"({"leash": {"min_spawn_override_cm": -100}})",
                                R"({"leash": {"min_spawn_override_cm": "four thousand"}})"}) {
            const auto path = scratch("creature-ai-leash-min-bad.json", bad);
            const auto b = CreatureAiTuning::load(path);
            assert(b.problems.size() == 1 && b.leash.min_spawn_override_cm == 4000.0);
            std::filesystem::remove(path);
        }
        std::printf("  [ok] leash.min_spawn_override_cm reads 0 or positive cm, malformed keeps default\n");
    }
    {
        // notice.ignore_zero_override_regions: a list of strings, read whole; one that is not a list of strings
        // keeps the default (empty, retail) and is a problem; an empty list is retail's, none. (The global
        // switch beside the default list: the case above.)
        const auto listed = scratch("creature-ai-zero-regions.json",
                                    R"({"notice": {"ignore_zero_override_regions": ["RVR_Aelan_Ruins_Upper", "ANV_X"]}})");
        const auto t = CreatureAiTuning::load(listed);
        assert(t.problems.empty() && !t.notice.ignore_zero_spawn_override);
        assert((t.notice.ignore_zero_override_regions == std::vector<std::string>{"RVR_Aelan_Ruins_Upper", "ANV_X"}));
        assert(t.describe().find("spawn's own radius ON (ignore zero in RVR_Aelan_Ruins_Upper, ANV_X)") !=
               std::string::npos);
        std::filesystem::remove(listed);
        const auto none = scratch("creature-ai-zero-regions-none.json", R"({"notice": {"ignore_zero_override_regions": []}})");
        const auto r = CreatureAiTuning::load(none);
        assert(r.problems.empty() && r.notice.ignore_zero_override_regions.empty());
        assert(r.describe().find("spawn's own radius ON, level curve") != std::string::npos);
        std::filesystem::remove(none);
        for (const char* bad : {R"({"notice": {"ignore_zero_override_regions": "ANV_X"}})",
                                R"({"notice": {"ignore_zero_override_regions": ["ANV_X", 3]}})"}) {
            const auto path = scratch("creature-ai-zero-regions-bad.json", bad);
            const auto u = CreatureAiTuning::load(path);
            assert(u.problems.size() == 1);
            assert(u.notice.ignore_zero_override_regions.empty());
            std::filesystem::remove(path);
        }
        std::printf("  [ok] notice.ignore_zero_override_regions reads a list of strings, malformed keeps the default\n");
    }
    {
        // The chase rule carries the straight-without-walked-way switch and
        // the detour ratio.
        CreatureAiTuning t;
        assert(t.chase_rule().straight_without_walked_way);
        assert(t.chase_rule().max_detour_ratio == 2.0);
        t.trail_chase.straight_without_walked_way = false;
        t.trail_chase.max_detour_ratio = 3.5;
        assert(!t.chase_rule().straight_without_walked_way);
        assert(t.chase_rule().max_detour_ratio == 3.5);
    }
    {
        // Malformed JSON: the defaults, no throw.
        const auto path = scratch("creature-ai-bad.json", "{ \"grounding\": { \"enabled\": tru");
        const auto t = CreatureAiTuning::load(path);
        the_defaults(t);
        std::filesystem::remove(path);
        // A key of the wrong kind keeps its default and is named.
        const auto typed = scratch("creature-ai-typed.json",
                                   R"({"grounding": {"step_height_cm": "fifty", "blind_grade": -1},
                                       "evade": {"enabled": 1}, "heal": []})");
        const auto u = CreatureAiTuning::load(typed);
        the_defaults(u);
        assert(u.problems.size() == 4);
        std::filesystem::remove(typed);
        std::printf("  [ok] malformed JSON or a wrongly typed key is the default, never a throw\n");
    }
    {
        // Each rule carries its numbers through to the module that uses it.
        CreatureAiTuning t;
        t.grounding.step_height_cm = 45;
        t.grounding.blind_grade = 0.1;
        t.grounding.blind_rise_max_cm = 200;
        t.grounding.mounted_band_cm = 150;
        t.trail_chase.enabled = false;
        t.trail_chase.direct_cm = 250;
        t.trail_chase.blind_hop_cm = 1200;
        t.trail_chase.corridor_cm = 55;
        t.trail_chase.waypoint_reached_cm = 40;
        t.trail_chase.walk_grade = 0.9;
        t.trail_chase.lookahead_points = 32;
        t.trail_chase.spacing_cm = 40;
        t.trail_chase.rise_cm = 15;
        t.trail_chase.break_drop_cm = 60;
        t.trail_chase.break_gap_cm = 1000;
        t.trail_chase.limit_points = 300;
        t.evade.unreachable_seconds = 4;
        t.evade.unreachable_decay_per_second = 0.5;
        t.evade.no_contact_enabled = false;
        t.evade.no_contact_seconds = 12;
        t.evade.ignore_after_seconds = 20;
        t.leash_walk.footstep_spacing_cm = 80;
        t.leash_walk.footstep_limit = 128;
        const auto chase = t.chase_rule();
        assert(chase.step_cm == 45 && chase.blind_grade == 0.1 && chase.blind_rise_max_cm == 200);
        assert(chase.mounted_band_cm == 150 && !chase.follow_trail && chase.direct_cm == 250);
        assert(chase.blind_hop_cm == 1200 && chase.corridor_cm == 55 && chase.waypoint_cm == 40);
        assert(chase.walk_grade == 0.9 && chase.lookahead == 32);
        const auto trail = t.trail_rule();
        assert(trail.spacing_cm == 40 && trail.rise_cm == 15 && trail.walk_grade == 0.9);
        assert(trail.break_drop_cm == 60 && trail.break_gap_cm == 1000 && trail.limit == 300);
        const auto evade = t.evade_rule();
        assert(evade.unreachable && evade.unreachable_seconds == 4 && evade.decay_per_second == 0.5);
        assert(!evade.no_contact && evade.no_contact_seconds == 12 && evade.ignore_seconds == 20);
        t.evade.enabled = false;
        assert(!t.evade_rule().unreachable && !t.evade_rule().no_contact);
        const auto steps = t.footstep_rule();
        assert(steps.spacing_cm == 80 && steps.limit == 128);
        t.grounding.airborne_grace_seconds = 1.2;
        t.grounding.standing_match_cm = 250;
        t.grounding.rider_by_movement_mode = false;
        t.ignore_airborne = false;
        const auto ground = t.ground_rule();
        assert(ground.airborne_grace_seconds == 1.2 && ground.standing_match_cm == 250);
        assert(ground.mounted_band_cm == 150 && !ground.rider_by_movement_mode && !ground.ignore_airborne);
        assert(CreatureAiTuning{}.ground_rule().rider_by_movement_mode && CreatureAiTuning{}.ground_rule().ignore_airborne);
        std::printf("  [ok] chase_rule, trail_rule, ground_rule, evade_rule and footstep_rule carry the numbers through\n");
    }
    std::printf("test_creature_ai_tuning: ok\n");
    return 0;
}
