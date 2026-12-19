#include "world/creature_ai_tuning.h"

#include <algorithm>
#include <cmath>
#include <fstream>

#include <fmt/format.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {
namespace {

using json = nlohmann::json;

/// One section's keys, read one at a time: a key that is missing keeps its
/// default, and one of the wrong kind -- a string, a negative number, a
/// NaN -- keeps it too and is named in `problems`.
class Section {
public:
    Section(const json& document, const char* name, std::vector<std::string>& problems)
        : name_(name), problems_(problems) {
        const auto it = document.find(name);
        if (it == document.end()) return;
        if (!it->is_object()) {
            problems_.push_back(fmt::format("\"{}\" is not an object", name));
            return;
        }
        section_ = &*it;
    }

    void flag(const char* key, bool& out) const {
        const json* value = find(key);
        if (!value) return;
        if (value->is_boolean()) out = value->get<bool>();
        else problems_.push_back(fmt::format("{}.{} is not true or false", name_, key));
    }

    void number(const char* key, double& out) const {
        const json* value = find(key);
        if (!value) return;
        if (value->is_number()) {
            const double read = value->get<double>();
            if (std::isfinite(read) && read >= 0) {
                out = read;
                return;
            }
        }
        problems_.push_back(fmt::format("{}.{} is not a number of zero or more", name_, key));
    }

    void text(const char* key, std::string& out) const {
        const json* value = find(key);
        if (!value) return;
        if (value->is_string()) out = value->get<std::string>();
        else problems_.push_back(fmt::format("{}.{} is not a string", name_, key));
    }

    /// A list of strings, read whole: one entry that is not a string keeps
    /// the default list.
    void texts(const char* key, std::vector<std::string>& out) const {
        const json* value = find(key);
        if (!value) return;
        if (value->is_array() && std::all_of(value->begin(), value->end(),
                                             [](const json& one) { return one.is_string(); })) {
            out = value->get<std::vector<std::string>>();
            return;
        }
        problems_.push_back(fmt::format("{}.{} is not a list of strings", name_, key));
    }

    void count(const char* key, std::size_t& out) const {
        const json* value = find(key);
        if (!value) return;
        if (value->is_number()) {
            const double read = value->get<double>();
            if (std::isfinite(read) && read >= 1 && read <= 1e6) {
                out = static_cast<std::size_t>(read);
                return;
            }
        }
        problems_.push_back(fmt::format("{}.{} is not a count from 1 to 1000000", name_, key));
    }

private:
    const json* find(const char* key) const {
        if (!section_) return nullptr;
        const auto it = section_->find(key);
        return it == section_->end() ? nullptr : &*it;
    }

    const char* name_;
    std::vector<std::string>& problems_;
    const json* section_ = nullptr;
};

const char* on_off(bool on) { return on ? "ON" : "OFF"; }

}  // namespace

CreatureAiTuning CreatureAiTuning::load(const std::filesystem::path& path) {
    CreatureAiTuning tuning;
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) {
        spdlog::info("[Movement] No creature AI file at {}: every switch ON at its default", path.string());
        return tuning;
    }
    json document;
    try {
        std::ifstream stream(path);
        if (!stream) throw std::runtime_error("cannot open it");
        stream >> document;
        if (!document.is_object()) throw std::runtime_error("its top level is not an object");
    } catch (const std::exception& ex) {
        spdlog::warn("[Movement] {} was not read: {} -- every switch ON at its default", path.string(), ex.what());
        return CreatureAiTuning{};
    }
    auto& problems = tuning.problems;

    const Section grounding(document, "grounding", problems);
    grounding.flag("enabled", tuning.grounding.enabled);
    grounding.number("step_height_cm", tuning.grounding.step_height_cm);
    grounding.number("blind_grade", tuning.grounding.blind_grade);
    grounding.number("blind_rise_max_cm", tuning.grounding.blind_rise_max_cm);
    grounding.number("airborne_grace_seconds", tuning.grounding.airborne_grace_seconds);
    grounding.number("standing_match_cm", tuning.grounding.standing_match_cm);
    grounding.number("mounted_band_cm", tuning.grounding.mounted_band_cm);
    grounding.flag("rider_by_movement_mode", tuning.grounding.rider_by_movement_mode);

    const Section trail(document, "trail_chase", problems);
    trail.flag("enabled", tuning.trail_chase.enabled);
    trail.number("spacing_cm", tuning.trail_chase.spacing_cm);
    trail.number("rise_cm", tuning.trail_chase.rise_cm);
    trail.number("walk_grade", tuning.trail_chase.walk_grade);
    trail.number("break_drop_cm", tuning.trail_chase.break_drop_cm);
    trail.number("break_gap_cm", tuning.trail_chase.break_gap_cm);
    trail.count("limit_points", tuning.trail_chase.limit_points);
    trail.number("direct_cm", tuning.trail_chase.direct_cm);
    trail.number("blind_hop_cm", tuning.trail_chase.blind_hop_cm);
    trail.number("corridor_cm", tuning.trail_chase.corridor_cm);
    trail.number("waypoint_reached_cm", tuning.trail_chase.waypoint_reached_cm);
    trail.count("lookahead_points", tuning.trail_chase.lookahead_points);
    trail.flag("straight_without_walked_way", tuning.trail_chase.straight_without_walked_way);
    trail.number("max_detour_ratio", tuning.trail_chase.max_detour_ratio);

    Section(document, "reach_3d", problems).flag("enabled", tuning.reach_3d);

    const Section notice(document, "notice", problems);
    notice.flag("ignore_airborne", tuning.ignore_airborne);
    notice.flag("retail_senses", tuning.notice.retail_senses);
    notice.flag("spawn_override", tuning.notice.spawn_override);
    notice.flag("ignore_zero_spawn_override", tuning.notice.ignore_zero_spawn_override);
    notice.texts("ignore_zero_override_regions", tuning.notice.ignore_zero_override_regions);
    notice.flag("level_curve", tuning.notice.level_curve);
    notice.flag("use_set_level", tuning.notice.use_set_level);
    notice.flag("detection_interval", tuning.notice.detection_interval);
    notice.flag("gather_perceives", tuning.notice.gather_perceives);
    notice.flag("not_while_fighting", tuning.notice.not_while_fighting);
    notice.number("cap_cm", tuning.notice.cap_cm);

    Section(document, "targeting", problems).flag("soft_claim", tuning.targeting.soft_claim);
    Section(document, "social", problems).flag("enabled", tuning.social.enabled);
    Section(document, "alert", problems).flag("enabled", tuning.alert.enabled);

    const Section attacks(document, "attacks", problems);
    attacks.flag("tree_plans", tuning.attacks.tree_plans);
    attacks.flag("facing_gate", tuning.attacks.facing_gate);
    attacks.flag("cooldown_after_swing", tuning.attacks.cooldown_after_swing);
    attacks.flag("stop_per_ability", tuning.attacks.stop_per_ability);
    attacks.flag("motion_only", tuning.attacks.motion_only);
    attacks.flag("legacy_timers", tuning.attacks.legacy_timers);
    attacks.flag("refuse_unsound", tuning.attacks.refuse_unsound);
    attacks.flag("refuse_stuck_stances", tuning.attacks.refuse_stuck_stances);
    attacks.flag("rolled_cooldowns", tuning.attacks.rolled_cooldowns);
    attacks.flag("recursive_damage", tuning.attacks.recursive_damage);
    attacks.flag("hit_windows", tuning.attacks.hit_windows);
    attacks.flag("hit_volumes", tuning.attacks.hit_volumes);
    attacks.number("volume_slack_cm", tuning.attacks.volume_slack_cm);
    attacks.texts("dealt_in_place", tuning.attacks.dealt_in_place);
    attacks.flag("multi_target", tuning.attacks.multi_target);
    attacks.flag("charge_travel", tuning.attacks.charge_travel);
    attacks.flag("release_held", tuning.attacks.release_held);
    attacks.flag("root_motion_wire", tuning.attacks.root_motion_wire);
    attacks.flag("zone_shots", tuning.attacks.zone_shots);
    attacks.flag("lock_on_validity", tuning.attacks.lock_on_validity);
    attacks.number("lock_on_max_grace_cm", tuning.attacks.lock_on_max_grace_cm);
    attacks.flag("lunge_within_reach", tuning.attacks.lunge_within_reach);
    attacks.flag("arcing_at_spot", tuning.attacks.arcing_at_spot);

    const Section creature_effects(document, "creature_effects", problems);
    creature_effects.flag("on_hit", tuning.creature_effects.on_hit);
    creature_effects.flag("self", tuning.creature_effects.self);
    creature_effects.flag("dots", tuning.creature_effects.dots);
    creature_effects.flag("cc_on_players", tuning.creature_effects.cc_on_players);
    creature_effects.flag("aura_ticks", tuning.creature_effects.aura_ticks);

    const Section adds(document, "adds", problems);
    adds.number("max_per_chain", tuning.adds.max_per_chain);
    adds.number("uncapped_elite_rank", tuning.adds.uncapped_elite_rank);

    const Section chase(document, "chase", problems);
    chase.flag("tree_arrival", tuning.chase.tree_arrival);
    chase.flag("tree_speed", tuning.chase.tree_speed);
    chase.flag("park_at_arrival", tuning.chase.park_at_arrival);
    chase.number("resume_beyond_cm", tuning.chase.resume_beyond_cm);
    chase.flag("follow", tuning.chase.follow);
    chase.number("follow_settle_s", tuning.chase.follow_settle_s);
    chase.number("turn_rate_deg_s", tuning.chase.turn_rate_deg_s);
    chase.flag("tree_turn_rate", tuning.chase.tree_turn_rate);
    chase.flag("separation", tuning.chase.separation);

    const Section leash_rule(document, "leash", problems);
    leash_rule.flag("class_distance", tuning.leash.class_distance);
    leash_rule.flag("spawn_override", tuning.leash.spawn_override);
    leash_rule.number("min_spawn_override_cm", tuning.leash.min_spawn_override_cm);
    leash_rule.number("cap_cm", tuning.leash.cap_cm);
    leash_rule.flag("tree_delay", tuning.leash.tree_delay);
    leash_rule.flag("nav_abuse_leashes", tuning.leash.nav_abuse_leashes);
    leash_rule.flag("tree_location", tuning.leash.tree_location);
    leash_rule.flag("tree_reset", tuning.leash.tree_reset);

    const Section evade(document, "evade", problems);
    evade.flag("enabled", tuning.evade.enabled);
    evade.number("unreachable_seconds", tuning.evade.unreachable_seconds);
    evade.number("unreachable_decay_per_second", tuning.evade.unreachable_decay_per_second);
    evade.flag("no_contact_enabled", tuning.evade.no_contact_enabled);
    evade.number("no_contact_seconds", tuning.evade.no_contact_seconds);
    evade.number("ignore_after_seconds", tuning.evade.ignore_after_seconds);

    const Section give_up(document, "give_up", problems);
    give_up.flag("enabled", tuning.give_up.enabled);
    give_up.number("seconds", tuning.give_up.seconds);

    const Section leash(document, "leash_walk", problems);
    leash.flag("along_footsteps", tuning.leash_walk.along_footsteps);
    leash.number("footstep_spacing_cm", tuning.leash_walk.footstep_spacing_cm);
    leash.count("footstep_limit", tuning.leash_walk.footstep_limit);
    leash.flag("tree_speed", tuning.leash_walk.tree_speed);
    leash.number("legacy_speed_factor", tuning.leash_walk.legacy_speed_factor);

    Section(document, "ambient_walk", problems).flag("enabled", tuning.ambient_walk.enabled);

    const Section heal(document, "heal", problems);
    heal.flag("on_walk_home", tuning.heal.on_walk_home);
    heal.flag("on_let_go", tuning.heal.on_let_go);
    heal.flag("regeneration", tuning.heal.regeneration);

    Section(document, "smoothing", problems).flag("server_time", tuning.smoothing.server_time);

    const Section damage(document, "damage", problems);
    damage.flag("power_mult", tuning.damage.power_mult);
    damage.flag("school_by_element", tuning.damage.school_by_element);
    damage.flag("rolls", tuning.damage.rolls);
    damage.flag("fractional", tuning.damage.fractional);

    const Section collision(document, "collision", problems);
    collision.flag("enabled", tuning.collision.enabled);
    collision.flag("slide", tuning.collision.slide);
    collision.flag("stuck_unreachable", tuning.collision.stuck_unreachable);
    collision.flag("navmesh_only", tuning.collision.navmesh_only);
    collision.number("spawn_search_cm", tuning.collision.spawn_search_cm);
    collision.number("stuck_home_seconds", tuning.collision.stuck_home_seconds);
    collision.number("exclude_submerged_cm", tuning.collision.exclude_submerged_cm);

    const Section activity(document, "activity", problems);
    activity.flag("near_players_only", tuning.activity.near_players_only);
    activity.number("margin_cm", tuning.activity.margin_cm);

    const Section sight(document, "sight", problems);
    sight.flag("enabled", tuning.sight.enabled);
    sight.flag("notice", tuning.sight.notice);
    sight.flag("social", tuning.sight.social);
    sight.flag("options", tuning.sight.options);
    sight.flag("at_use", tuning.sight.at_use);
    sight.flag("on_hit", tuning.sight.on_hit);
    sight.flag("chase_arrival", tuning.sight.chase_arrival);
    sight.number("cache_s", tuning.sight.cache_s);
    sight.number("cleanup_s", tuning.sight.cleanup_s);
    sight.number("terrain_step_cm", tuning.sight.terrain_step_cm);
    sight.number("terrain_tolerance_cm", tuning.sight.terrain_tolerance_cm);
    sight.number("eye_height_cm", tuning.sight.eye_height_cm);
    sight.number("pawn_retry_cm", tuning.sight.pawn_retry_cm);
    sight.number("capsule_retry_cm", tuning.sight.capsule_retry_cm);
    sight.flag("skip_blocking_volumes", tuning.sight.skip_blocking_volumes);
    // A landscape sampled more often than every 10 cm costs a trace a
    // thousand samples over 100 m.
    if (tuning.sight.terrain_step_cm < 10.0) {
        problems.push_back("sight.terrain_step_cm is under 10");
        tuning.sight.terrain_step_cm = Sight{}.terrain_step_cm;
    }

    const Section respawn(document, "respawn", problems);
    respawn.flag("independent_of_corpse", tuning.respawn.independent_of_corpse);
    respawn.flag("boss_corpse_times", tuning.respawn.boss_corpse_times);
    respawn.flag("redraw_kind", tuning.respawn.redraw_kind);
    respawn.number("spacing_cm", tuning.respawn.spacing_cm);

    const Section guards(document, "guards", problems);
    auto& g = tuning.guards;
    guards.flag("enabled", g.enabled);
    guards.text("scope", g.scope);
    guards.flag("context_walk", g.context_walk);
    guards.flag("notice_creatures", g.notice_creatures);
    guards.flag("npc_detection_intervals", g.npc_detection_intervals);
    guards.flag("protect_players", g.protect_players);
    guards.flag("protect_from_players", g.protect_from_players);
    guards.flag("creatures_notice_guards", g.creatures_notice_guards);
    guards.flag("fight_back", g.fight_back);
    guards.flag("chase_run_speed", g.chase_run_speed);
    guards.flag("lethal", g.lethal);
    guards.text("kill_credit", g.kill_credit);
    guards.flag("credit_loot", g.credit_loot);
    guards.flag("credit_quests", g.credit_quests);
    guards.flag("third_party_hits", g.third_party_hits);
    guards.number("third_party_radius_cm", g.third_party_radius_cm);
    guards.number("third_party_field", g.third_party_field);
    guards.flag("combat_info", g.combat_info);
    guards.flag("combat_info_players", g.combat_info_players);
    guards.text("active", g.active);
    // The words each choice knows; anything else is its default.
    const Guards fresh;
    if (g.scope != "guards" && g.scope != "all") {
        problems.push_back(fmt::format("guards.scope is \"{}\", not \"guards\" or \"all\"", g.scope));
        g.scope = fresh.scope;
    }
    if (g.kill_credit != "none" && g.kill_credit != "top_damager" && g.kill_credit != "damagers") {
        problems.push_back(fmt::format("guards.kill_credit is \"{}\", not \"none\", \"top_damager\" or "
                                       "\"damagers\"", g.kill_credit));
        g.kill_credit = fresh.kill_credit;
    }
    if (g.active != "open" && g.active != "senses") {
        problems.push_back(fmt::format("guards.active is \"{}\", not \"open\" or \"senses\"", g.active));
        g.active = fresh.active;
    }
    if (g.third_party_field != 170 && g.third_party_field != 171) {
        problems.push_back("guards.third_party_field is not 170 or 171");
        g.third_party_field = fresh.third_party_field;
    }

    const Section navmesh(document, "navmesh", problems);
    navmesh.flag("enabled", tuning.navmesh.enabled);
    navmesh.flag("read_ahead", tuning.navmesh.read_ahead);
    navmesh.count("region_byte_budget_mb", tuning.navmesh.region_byte_budget_mb);
    navmesh.number("wade_out_cm", tuning.navmesh.wade_out_cm);

    for (const auto& problem : problems)
        spdlog::warn("[Movement] {}: {} -- its default stands", path.string(), problem);
    return tuning;
}

std::string CreatureAiTuning::describe_sight() const {
    const auto& s = sight;
    if (!s.enabled) return "OFF (creatures see through everything, as before)";
    return fmt::format(
        "notice {}, social {}, options {}, at use {}, on hit {}, chase arrival {}; cache {:.1f} s (swept every "
        "{:.0f} s), eye {:.0f} cm, top retry {:.0f} cm to a pawn and {:.0f} cm to a capsule, landscape every {:.0f} "
        "cm ({:.0f} cm under), BlockingVolumes {} Visibility",
        on_off(s.notice), on_off(s.social), on_off(s.options), on_off(s.at_use), on_off(s.on_hit),
        on_off(s.chase_arrival), s.cache_s, s.cleanup_s, s.eye_height_cm, s.pawn_retry_cm, s.capsule_retry_cm,
        s.terrain_step_cm, s.terrain_tolerance_cm, s.skip_blocking_volumes ? "pass" : "stop");
}

std::string CreatureAiTuning::describe_respawn() const {
    return fmt::format(
        "independent of the corpse {} ({}); boss corpse times {}; redraw kind {}; spacing {:.0f} cm",
        on_off(respawn.independent_of_corpse),
        respawn.independent_of_corpse
            ? "a new actor on a channel and a NetGUID block of its own, its respawn time after the death; the "
              "corpse lies on its own clock and closes Destroyed"
            : "one actor per point, standing back up in place once its corpse has gone, as before",
        respawn.boss_corpse_times ? "ON (20 s emptied, public 120 s, gone 240 s)" : "OFF",
        respawn.redraw_kind ? "ON (a respawn draws over every alternative of its slot)"
                            : "OFF (a slot keeps the kind its load roll gave it, huntable or not)",
        respawn.spacing_cm);
}

std::string CreatureAiTuning::describe_guards() const {
    const auto& g = guards;
    if (!g.enabled) return "OFF (no creature fights another, as before)";
    return fmt::format(
        "scope {}, context walk {}, notice creatures {} ({}), protect players {} (from players {}), creatures "
        "notice guards {}, fight back {}, chase at run speed {}, lethal floor {}, kill credit {} (loot {}, quests "
        "{}), third-party hits {}{}, combat info {}, active {}",
        g.scope, on_off(g.context_walk), on_off(g.notice_creatures),
        g.npc_detection_intervals ? "NPCDetectionInterval, heightened while fighting" : "every scan",
        on_off(g.protect_players), on_off(g.protect_from_players), on_off(g.creatures_notice_guards),
        on_off(g.fight_back), on_off(g.chase_run_speed), on_off(g.lethal), g.kill_credit, on_off(g.credit_loot),
        on_off(g.credit_quests),
        on_off(g.third_party_hits),
        g.third_party_hits ? fmt::format(" (within {:.0f} cm, field {:.0f})", g.third_party_radius_cm,
                                         g.third_party_field)
                           : std::string(),
        on_off(g.combat_info), g.active);
}

std::string CreatureAiTuning::describe_navmesh() const {
    if (!navmesh.enabled) return "OFF (every walk as before)";
    return fmt::format("ON (chase, leash walk and walk home round what stands in the way), read ahead {}, "
                       "region byte budget {} MB, wade out of deep water {:.0f} cm",
                       on_off(navmesh.read_ahead), navmesh.region_byte_budget_mb, navmesh.wade_out_cm);
}

std::string CreatureAiTuning::describe() const {
    const auto& g = grounding;
    const auto& t = trail_chase;
    const auto& e = evade;
    const auto& n = notice;
    std::string evade_part = fmt::format("evade {}", on_off(e.enabled));
    if (e.enabled) {
        evade_part += " (";
        evade_part += e.unreachable_seconds > 0 ? fmt::format("unreachable {:.1f} s", e.unreachable_seconds)
                                                : std::string("unreachable at once");
        evade_part += e.no_contact_enabled ? fmt::format(", no contact {:.1f} s", e.no_contact_seconds)
                                           : std::string(", no contact OFF");
        evade_part += fmt::format(", ignored {:.1f} s after)", e.ignore_after_seconds);
    }
    const auto cap = [](double cm) { return cm > 0 ? fmt::format("{:.0f} cm", cm) : std::string("none"); };
    // The switch of a spawn's override of 0: every spawn's, or those of the listed regions.
    std::string ignore_zero;
    if (n.ignore_zero_spawn_override) {
        ignore_zero = " (ignore zero)";
    } else if (!n.ignore_zero_override_regions.empty()) {
        ignore_zero = " (ignore zero in ";
        for (std::size_t i = 0; i < n.ignore_zero_override_regions.size(); ++i)
            ignore_zero += (i ? ", " : "") + n.ignore_zero_override_regions[i];
        ignore_zero += ")";
    }
    return fmt::format(
        "grounded z {}{}, trail chase {}{}, straight without a walked way {}, trail detour limit {}, 3D reach {}, "
        "airborne not noticed {}, rider grounded by its mount's moves {}, "
        "notice: retail senses {}, spawn's own radius {}{}, level curve {}, set level {}, detection interval {}, "
        "first notice at a gather {}, "
        "not while fighting {}, "
        "cap {}; soft claim {}, social {}, attacks: tree plans {}, facing gate {}, cooldown after swing {}, "
        "motion only {}, legacy timers {}, refuse unsound {}, refuse stuck stances {}, rolled cooldowns {}, "
        "recursive damage {}, "
        "stop per ability {}, hit windows {}, hit volumes {}{}, multi target {}, charge travel {}, "
        "release held {}, root motion wire {}, zone shots {}, lock-on validity {}{}, lunge within reach {}, "
        "arcing at spot {}; "
        "creature effects: on hit {}, self {}, dots {}, cc on players {}, aura ticks {}; "
        "chase: separation {}, tree arrival {}, tree speed {}, follow {}{}, park at arrival {}{}, turn {}; "
        "leash: class distance {}, spawn override {} (cap {}{}), "
        "tree delay {}, nav abuse leashes {}, tree location {}, tree reset {}; {}, give up {}{}, "
        "leash along footsteps {}, leash walk "
        "tree speed {}{}, heal on walk home {}, heal on let go {}, regeneration {}, update timestamps (h31) {}; "
        "damage: power mult {}, school by element {}, rolls {}, fractional {}; "
        "collision {}{}; scan near players only {}{}; line of sight {}; respawn independent of the corpse {}; "
        "guards {}",
        on_off(g.enabled),
        g.enabled ? fmt::format(" (step {:.0f} cm, blind grade {:.2f})", g.step_height_cm, g.blind_grade)
                  : std::string(),
        on_off(t.enabled),
        t.enabled ? fmt::format(" (spacing {:.0f} cm, approach within {:.0f} cm, blind hop {:.0f} cm)",
                                t.spacing_cm, t.direct_cm, t.blind_hop_cm)
                  : std::string(),
        on_off(t.straight_without_walked_way),
        t.max_detour_ratio > 0 ? fmt::format("x{:.1f}", t.max_detour_ratio) : std::string("OFF"), on_off(reach_3d), on_off(ignore_airborne), on_off(g.rider_by_movement_mode), on_off(n.retail_senses),
        on_off(n.spawn_override), ignore_zero, on_off(n.level_curve), on_off(n.use_set_level), on_off(n.detection_interval), on_off(n.gather_perceives),
        on_off(n.not_while_fighting),
        cap(n.cap_cm), on_off(targeting.soft_claim), on_off(social.enabled), on_off(attacks.tree_plans),
        on_off(attacks.facing_gate), on_off(attacks.cooldown_after_swing), on_off(attacks.motion_only),
        on_off(attacks.legacy_timers), on_off(attacks.refuse_unsound), on_off(attacks.refuse_stuck_stances),
        on_off(attacks.rolled_cooldowns),
        on_off(attacks.recursive_damage), on_off(attacks.stop_per_ability), on_off(attacks.hit_windows),
        on_off(attacks.hit_volumes),
        attacks.hit_volumes ? fmt::format(" (slack {:.0f} cm, {} dealt in place)", attacks.volume_slack_cm,
                                          attacks.dealt_in_place.size())
                            : std::string(),
        on_off(attacks.multi_target), on_off(attacks.charge_travel), on_off(attacks.release_held),
        on_off(attacks.root_motion_wire), on_off(attacks.zone_shots), on_off(attacks.lock_on_validity),
        attacks.lock_on_validity && attacks.lock_on_max_grace_cm > 0
            ? fmt::format(" (grace {:.0f} cm)", attacks.lock_on_max_grace_cm)
            : std::string(),
        on_off(attacks.lunge_within_reach), on_off(attacks.arcing_at_spot), on_off(creature_effects.on_hit),
        on_off(creature_effects.self), on_off(creature_effects.dots), on_off(creature_effects.cc_on_players),
        on_off(creature_effects.aura_ticks),
        on_off(chase.separation), on_off(chase.tree_arrival),
        on_off(chase.tree_speed), on_off(chase.follow),
        chase.follow ? fmt::format(" (stops {:.2f} s after its target holds still)", chase.follow_settle_s)
                     : std::string(),
        on_off(chase.park_at_arrival),
        chase.park_at_arrival ? fmt::format(" (runs again {:.0f} cm past its stop)", chase.resume_beyond_cm)
                              : std::string(),
        chase.turn_rate_deg_s > 0
            ? fmt::format("{:.0f} deg/s{}", chase.turn_rate_deg_s,
                          chase.tree_turn_rate ? " (a swing at its tree's own RotateTo speed)" : "")
            : std::string("instant"),
        on_off(leash.class_distance), on_off(leash.spawn_override), cap(leash.class_distance ? leash.cap_cm : 6000.0),
        leash.spawn_override && leash.min_spawn_override_cm > 0
            ? fmt::format(", min override {:.0f} cm", leash.min_spawn_override_cm)
            : std::string(),
        on_off(leash.tree_delay), on_off(leash.nav_abuse_leashes), on_off(leash.tree_location),
        on_off(leash.tree_reset), evade_part, on_off(give_up.enabled),
        give_up.enabled ? fmt::format(" ({:.0f} s)", give_up.seconds) : std::string(),
        on_off(leash_walk.along_footsteps), on_off(leash_walk.tree_speed),
        leash_walk.tree_speed ? std::string() : fmt::format(" (x{:.2f})", leash_walk.legacy_speed_factor),
        on_off(heal.on_walk_home), on_off(heal.on_let_go), on_off(heal.regeneration),
        on_off(smoothing.server_time), on_off(damage.power_mult), on_off(damage.school_by_element),
        on_off(damage.rolls), on_off(damage.fractional), on_off(collision.enabled),
        collision.enabled
            ? fmt::format(" (slide {}, stuck is unreachable {}, {}, spawn search {:.0f} cm, stuck walk home "
                          "{:.1f} s)",
                          on_off(collision.slide), on_off(collision.stuck_unreachable),
                          collision.navmesh_only ? "retail navmesh rocks only" : "every solid rock",
                          collision.spawn_search_cm, collision.stuck_home_seconds)
            : std::string(),
        on_off(activity.near_players_only),
        activity.near_players_only ? fmt::format(" (margin {:.0f} cm)", activity.margin_cm) : std::string(),
        on_off(sight.enabled), on_off(respawn.independent_of_corpse), on_off(guards.enabled));
}

}  // namespace aoc::world
