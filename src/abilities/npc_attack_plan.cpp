#include "abilities/npc_attack_plan.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include <fmt/format.h>

namespace aoc::abilities {
namespace {

using Clock = world::NpcFight::Clock;

Clock::duration seconds(double value) {
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(value));
}

bool rolls_under(double p, std::mt19937& rolls) {
    return std::uniform_real_distribution<double>(0.0, 1.0)(rolls) < p;
}

/// The option's random gates (`random` and W41 `missing_health_chance`), rolled once.
bool random_passes(const world::NpcPlanOption& option, const PlanContext& context, std::mt19937& rolls) {
    if (option.random && !rolls_under(*option.random, rolls)) return false;
    if (option.missing_health_chance) {
        const double fraction = option.missing_health_chance->of_target ? context.target_health_fraction
                                                                         : context.health_fraction;
        const double p = missing_health_probability(*option.missing_health_chance, fraction);
        if (!(p >= 1.0) && !rolls_under(p, rolls)) return false;
    }
    return true;
}

bool resolved(const NpcPlannedRotation& planned, size_t index) {
    return index < planned.swings.size() && planned.swings[index].has_value();
}

/// Whether something the plan reads holds an option back: a distance, a
/// cooldown, a clock, or an effect gate (`plan_unsound`'s own test); or its
/// end moving the fight into another phase, whose options it is not one of
/// (W39: the Cyclops shaman's EnragedRoar, under 30% health, once).
bool held(const world::NpcPlanOption& option) {
    return option.within_cm || option.beyond_cm || !option.cooldown_checks.empty() || option.min_combat_s ||
           option.min_combat_roll || option.min_tree_s || option.min_phase_s || !option.effects.empty() ||
           option.enters_phase || option.hated_near || !option.flags.empty() || option.adds_at_most;
}

/// What a kept legacy timer is checked and armed under: `legacy:<task>`
/// (`keep_legacy_timers`).
constexpr std::string_view kLegacyTaskPrefix = "legacy:";

/// The cooldown a kept ability's own turn on its legacy timer is stamped
/// under, beside the timer's: `legacy:<task>#<ability>`. Never checked; only
/// its time is read, to see which of a timer's abilities waited longest
/// (`next_turn`).
std::string legacy_turn_key(const std::string& task, const std::string& ability) {
    return task + "#" + ability;
}

/// The `legacy:<task>` a kept legacy timer's option is checked under, or
/// nothing for any other option.
const std::string* legacy_task(const world::NpcPlanOption& option) {
    if (!option.legacy_timer) return nullptr;
    for (const auto& check : option.cooldown_checks)
        if (check.rfind(kLegacyTaskPrefix, 0) == 0) return &check;
    return nullptr;
}

/// When `option`'s turn on its legacy timer `task` was last stamped
/// (`legacy_turn_key`), or nothing where it never had one.
std::optional<Clock::time_point> turn_stamp(const world::NpcFight& fight, const std::string& task,
                                            const world::NpcPlanOption& option) {
    const auto stamp = fight.cooldown_ready.find(legacy_turn_key(task, option.ability));
    if (stamp == fight.cooldown_ready.end()) return std::nullopt;
    return stamp->second;
}

/// Which open option goes, `first` being the first open one in tree order:
/// `first` itself, unless it is a kept legacy timer that shares its timer
/// with later kept abilities. The legacy rotation cycles a timer's abilities
/// (`NpcRotation::NpcTimerRotation`); kept on one `legacy:<task>`, the first
/// in tree order would take every turn and the others none (#1329: the
/// Dunir Mage's ChainEnfeeble and LightningOrb are both kept on its legacy
/// rotation's `LightningOrb` timer, and LightningOrb was never cast). So the
/// one of them that is open and waited longest goes: one never cast before
/// one cast, else the earlier stamp; tree order between equals.
size_t next_turn(const world::NpcCombatPlan& plan, const world::NpcFight& fight, size_t first,
                 const std::function<bool(size_t)>& open) {
    const auto* task = legacy_task(plan.options[first]);
    if (!task) return first;
    size_t chosen = first;
    auto waited = turn_stamp(fight, *task, plan.options[first]);
    for (size_t other = first + 1; waited && other < plan.options.size(); ++other) {
        const auto* shared = legacy_task(plan.options[other]);
        if (!shared || *shared != *task) continue;
        const auto stamp = turn_stamp(fight, *task, plan.options[other]);
        if (stamp && *stamp >= *waited) continue;
        if (!open(other)) continue;
        chosen = other;
        waited = stamp;
    }
    return chosen;
}

bool flag_holds(const world::NpcFight& fight, const world::NpcPlanFlagGate& gate) {
    const auto it = fight.flags.find(gate.name);
    const int value = it == fight.flags.end() ? 0 : it->second;
    switch (gate.op) {
        case world::NpcPlanFlagGate::Op::Eq: return value == gate.value;
        case world::NpcPlanFlagGate::Op::Neq: return value != gate.value;
        case world::NpcPlanFlagGate::Op::Lt: return value < gate.value;
        case world::NpcPlanFlagGate::Op::Lte: return value <= gate.value;
        case world::NpcPlanFlagGate::Op::Gt: return value > gate.value;
        case world::NpcPlanFlagGate::Op::Gte: return value >= gate.value;
    }
    return false;
}

}  // namespace

void apply_sets(world::NpcFight& fight, const world::NpcPlanOption& option) {
    for (const auto& set : option.sets) {
        auto& value = fight.flags[set.name];
        value = set.add ? value + set.value : set.value;
    }
}

bool option_open(const world::NpcPlanOption& option, const world::NpcFight& fight, const PlanContext& context) {
    for (const auto& gate : option.flags)
        if (!flag_holds(fight, gate)) return false;
    if (option.adds_at_most && (context.adds_alive ? (*context.adds_alive)() : 0) > *option.adds_at_most)
        return false;
    // An option that aims by its selector asks its distances of the pick (`aim_found`), not of the target.
    const bool aimed = option.aim && context.aim_found;
    if (!aimed && option.within_cm && !(context.edge_cm <= *option.within_cm)) return false;
    if (!aimed && option.beyond_cm && !(context.edge_cm > *option.beyond_cm)) return false;
    if (context.facing_gate) {
        if (option.angle_deg && !(context.facing_off_deg < *option.angle_deg)) return false;
        if (option.angle_beyond_deg && !(context.facing_off_deg > *option.angle_beyond_deg)) return false;
    }
    for (const auto& task : option.cooldown_checks) {
        const auto ready = fight.cooldown_ready.find(task);
        if (ready != fight.cooldown_ready.end() && context.now < ready->second) return false;
    }
    if (option.min_combat_s && !(context.combat_s >= *option.min_combat_s)) return false;
    if (option.min_combat_roll) {
        const auto rolled = fight.rolls.find(option.min_combat_roll->key);
        if (rolled == fight.rolls.end() || !(context.combat_s >= rolled->second)) return false;
    }
    if (option.min_tree_s && !(context.tree_s >= *option.min_tree_s)) return false;
    if (option.min_phase_s && !(context.phase_s >= *option.min_phase_s)) return false;
    if (option.health) {
        const double fraction = option.health->of_target ? context.target_health_fraction : context.health_fraction;
        if ((fraction < option.health->threshold) == option.health->inverse) return false;
    }
    for (const auto& gate : option.effects)
        if (!effect_gate_holds(gate.of_target ? context.target_effects : context.own_effects, gate, context.now))
            return false;
    if (option.elite_rank) {
        const bool holds = option.elite_rank->gte ? (context.elite_rank >= option.elite_rank->threshold)
                                                  : (context.elite_rank <= option.elite_rank->threshold);
        if (!holds) return false;
    }
    if (option.season && (context.season && *context.season == option.season->season) != option.season->is)
        return false;
    if (option.hated_near &&
        !(context.hated_within &&
          (*context.hated_within)(option.hated_near->within_cm) >= option.hated_near->at_least))
        return false;
    // Line of sight last: the one gate that may trace.
    if (option.line_of_sight) {
        const bool seen = context.sees ? (*context.sees)(option.los_world_static_only) : true;
        if (seen == option.los_inverse) return false;
    }
    if (aimed && !(*context.aim_found)(option)) return false;
    return true;
}

double missing_health_probability(const world::NpcPlanMissingHealthChance& gate, double health_fraction) {
    if (!(gate.max_chance_threshold < 1.0)) return 1.0;
    const double clamped = std::clamp(health_fraction, 0.0, 1.0);
    if (!(clamped > gate.max_chance_threshold)) return 1.0;
    const float missing = static_cast<float>(1.0 - clamped);
    const double p = static_cast<double>(stats::rich_curve_eval(gate.keys, missing));
    return std::clamp(p, 0.0, 1.0);
}

bool post_effect_ready(const world::NpcPlanOption& option, const std::vector<world::StatusEffect>* own_effects,
                       Clock::time_point now, bool swing_over, bool dropped, bool interrupted) {
    if (!option.post_effect || interrupted) return false;
    const auto& post = *option.post_effect;
    if (post.when_effect_id != 0) {
        world::NpcPlanEffectGate gate;
        gate.effect_id = post.when_effect_id;
        gate.effect = post.when_effect;
        gate.of_target = false;
        gate.present = true;
        return effect_stands(own_effects, gate, now);
    }
    return swing_over && !dropped;
}

bool effect_stands(const std::vector<world::StatusEffect>* on, const world::NpcPlanEffectGate& gate,
                   Clock::time_point now) {
    return effect_stacks(on, gate, now) > 0;
}

int effect_stacks(const std::vector<world::StatusEffect>* on, const world::NpcPlanEffectGate& gate,
                  Clock::time_point now) {
    if (!on) return 0;
    int total = 0;
    for (const auto& effect : *on) {
        if (effect.removed) continue;
        const bool same = gate.effect_id && effect.record ? effect.record == gate.effect_id
                                                          : !gate.effect.empty() && effect.name == gate.effect;
        if (!same) continue;
        if (!effect.expires.time_since_epoch().count() || now < effect.expires)
            total += std::max(1, effect.stacks);
    }
    return total;
}

bool effect_gate_holds(const std::vector<world::StatusEffect>* on, const world::NpcPlanEffectGate& gate,
                       Clock::time_point now) {
    if (gate.remaining_below_s) {
        // GetEffectRemainingDuration: the longest standing entry's time left, an endless one never under; none
        // standing is 0 (INFERRED).
        double left = 0;
        if (on)
            for (const auto& effect : *on) {
                if (effect.removed) continue;
                const bool same = gate.effect_id && effect.record ? effect.record == gate.effect_id
                                                                  : !gate.effect.empty() && effect.name == gate.effect;
                if (!same) continue;
                if (!effect.expires.time_since_epoch().count()) return false;
                if (now < effect.expires) left = std::max(left, std::chrono::duration<double>(effect.expires - now).count());
            }
        return left < *gate.remaining_below_s;
    }
    const int stacks = effect_stacks(on, gate, now);
    switch (gate.count_op) {
        case world::NpcPlanEffectGate::CountOp::Present: return (stacks > 0) == gate.present;
        case world::NpcPlanEffectGate::CountOp::Eq: return stacks == gate.count;
        case world::NpcPlanEffectGate::CountOp::Neq: return stacks != gate.count;
        case world::NpcPlanEffectGate::CountOp::Lt: return stacks < gate.count;
        case world::NpcPlanEffectGate::CountOp::Lte: return stacks <= gate.count;
        case world::NpcPlanEffectGate::CountOp::Gt: return stacks > gate.count;
        case world::NpcPlanEffectGate::CountOp::Gte: return stacks >= gate.count;
    }
    return false;
}

double roll_value(const world::NpcPlanRoll& roll, std::mt19937& rolls) {
    return roll_branches(roll.branches, rolls);
}

double roll_branches(const std::vector<world::NpcPlanRollBranch>& branches, std::mt19937& rolls) {
    if (branches.empty()) return 0.0;
    double pick = std::uniform_real_distribution<double>(0.0, 1.0)(rolls);
    const world::NpcPlanRollBranch* branch = &branches.back();
    for (const auto& one : branches) {
        if (pick < one.p) {
            branch = &one;
            break;
        }
        pick -= one.p;
    }
    if (!(branch->high > branch->low)) return branch->low;
    return std::uniform_real_distribution<double>(branch->low, branch->high)(rolls);
}

void roll_fight(world::NpcFight& fight, const world::NpcCombatPlan& plan, std::mt19937& rolls, world::Season now) {
    if (!fight.season) fight.season = now;
    for (const auto& option : plan.options)
        if (option.min_combat_roll && !fight.rolls.count(option.min_combat_roll->key))
            fight.rolls[option.min_combat_roll->key] = roll_value(*option.min_combat_roll, rolls);
}

std::string plan_unsound(const world::NpcCombatPlan& plan, const NpcPlannedRotation& planned) {
    bool asks_distance = false;
    bool has_resolved = false;
    bool all_self = true;
    for (size_t index = 0; index < plan.options.size(); ++index) {
        const auto& option = plan.options[index];
        if (option.action || option.via == world::NpcPlanOption::Via::FollowUp || !resolved(planned, index)) continue;
        has_resolved = true;
        if (!option.at_self) all_self = false;
        if (!held(option))
            return fmt::format("its {} ({}) is held by no distance, cooldown or clock: it would be thrown on "
                               "every free tick at any range", option.ability, option.state);
        // Only the tree's own: a plan whose one distance-gated swing is a
        // legacy timer it keeps is the legacy rotation's, whole.
        if (option.within_cm && !option.legacy_timer) asks_distance = true;
    }
    // A stationary self-only construct (no chase; e.g. ST_CyclopsShamanTotemTree, whose resolved options are all
    // self-targeted and gated by cooldown/flags) never closes in on a target and needs no `within_cm`.
    if (!asks_distance && !(has_resolved && all_self && !plan.chase.has_value()))
        return "none of the options it swings asks how near its target is";
    return {};
}

PlanWithLegacyTimers keep_legacy_timers(const world::NpcCombatPlan& plan, const std::vector<LegacyTimerSwing>& keep) {
    PlanWithLegacyTimers out;
    out.plan = plan;
    out.plan.options.clear();
    std::vector<world::NpcPlanOption> added;
    std::vector<long> added_from;   // which of `keep` each of `added` is
    for (size_t k = 0; k < keep.size(); ++k) {
        const auto& one = keep[k];
        if (one.drop >= plan.unmodelled.size()) continue;
        const auto& drop = plan.unmodelled[one.drop];
        world::NpcPlanOption option = drop.partial ? *drop.partial : world::NpcPlanOption{};
        option.state = drop.state + " (legacy timer)";
        option.state_index = drop.state_index;
        option.ability_id = drop.ability_id;
        option.ability = drop.ability;
        option.at_self = false;
        option.via = world::NpcPlanOption::Via::Child;
        option.follow_ups.clear();
        option.stop_movement = true;
        option.legacy_timer = true;
        if (!option.within_cm && !option.beyond_cm) option.within_cm = std::max(0.0, one.reach_edge_cm);
        if (one.threshold_s > 0) {
            const auto task = std::string(kLegacyTaskPrefix) + one.task;
            option.cooldown_checks.push_back(task);
            // Its own turn on the timer, stamped beside it: the timer's
            // abilities take turns (`next_turn`), as the legacy rotation
            // cycles them.
            option.arms.push_back({legacy_turn_key(task, option.ability), one.threshold_s});
            option.arms.push_back({task, one.threshold_s});
            option.min_combat_s = std::max(option.min_combat_s.value_or(0.0), one.threshold_s);
        }
        added.push_back(std::move(option));
        added_from.push_back(static_cast<long>(k));
    }
    // Merged in tree order: an added option goes before the first original
    // option the fight state chooses whose state comes after its own, and
    // after every original option where none does.
    std::vector<bool> placed(added.size(), false);
    std::vector<size_t> renumber(plan.options.size(), 0);
    const auto place_before = [&](size_t state_index) {
        for (size_t k = 0; k < added.size(); ++k)
            if (!placed[k] && added[k].state_index < state_index) {
                placed[k] = true;
                out.plan.options.push_back(added[k]);
                out.source.push_back(-1 - added_from[k]);
            }
    };
    for (size_t index = 0; index < plan.options.size(); ++index) {
        const auto& option = plan.options[index];
        if (option.via != world::NpcPlanOption::Via::FollowUp) place_before(option.state_index);
        renumber[index] = out.plan.options.size();
        out.plan.options.push_back(option);
        out.source.push_back(static_cast<long>(index));
    }
    for (size_t k = 0; k < added.size(); ++k)
        if (!placed[k]) {
            out.plan.options.push_back(added[k]);
            out.source.push_back(-1 - added_from[k]);
        }
    for (auto& option : out.plan.options)
        for (auto& up : option.follow_ups) up.option = renumber.at(up.option);
    return out;
}

ClassPlanInputs class_plan_inputs(const std::string& class_path, const NpcRotation* legacy, double radii_cm,
                                  const ClassPlanData& data, const NpcResolveRules& option_rules,
                                  bool motion_only, bool legacy_timers, NpcShotResolver shot) {
    ClassPlanInputs inputs;
    inputs.legacy = legacy;
    inputs.radii_cm = radii_cm;
    inputs.motion_only = motion_only;
    inputs.legacy_timers = legacy_timers;
    if (!shot)
        shot = [data, option_rules](const NpcAttack& attack, const std::string& name, std::string& why) {
            return NpcAttackCatalog::resolve_shot(attack, name, data.abilities, data.records, data.timing,
                                                  data.sections, data.targeting, data.hits, why, nullptr,
                                                  option_rules.recursive_damage, data.zones);
        };
    inputs.resolve = [class_path, legacy, data, option_rules, shot](const world::NpcPlanOption& option,
                                                                   std::string& why) -> std::optional<NpcSwing> {
        // The tree's own state may name the travel its ability's name does not: ST_Goblin's RollingHeadbutt rolls
        // Goblin_Headbutt at its target, released within 300 cm (#1770). Marked as `charge_marked` marks a name --
        // INFERRED as that is; the only plan option it changes.
        const auto marked = [&option](NpcSwing swing) {
            if (swing.lunges.empty() && !swing.landings.empty() && NpcAttackCatalog::charge_marked(option.state))
                swing.charges = true;
            return swing;
        };
        // The legacy rotation's swing is the ability's step 0 (npc-rotations.json
        // names the tank's HammerCrashCombo1): a later step of a chain is resolved.
        if (legacy && option.step == 0) {
            for (const auto& swing : legacy->swings)
                if (swing.ability_id == option.ability_id) return marked(swing);
            for (const auto& timer : legacy->timers)
                for (const auto& swing : timer.swings)
                    if (swing.ability_id == option.ability_id) return marked(swing);
        }
        NpcAttack synthetic;
        synthetic.class_path = class_path;
        synthetic.abilities = {option.ability};
        synthetic.reach_cm = data.attacks.default_reach();
        synthetic.from_tree = true;
        auto resolved = NpcAttackCatalog::resolve(synthetic, 0, data.abilities, data.records, data.timing,
                                                  data.sections, &data.targeting, &data.hits, option_rules, option.step,
                                                  data.zones);
        // A swing that deals damage first; a shot before one that only
        // lands effects (round 2, stage 2.6: the AnimatedArmor's
        // ArcaneBlast goes into blast mode on itself at 0.0 s and fires
        // its bolt at 1.6451).
        if (resolved.complete() && resolved.lands_damage()) return marked(std::move(resolved));
        if (auto one = shot(synthetic, option.ability, why)) return one;
        if (resolved.complete()) return marked(std::move(resolved));
        if (why.empty()) why = resolved.refused;
        return std::nullopt;
    };
    inputs.motion = [data](const std::string& ability) -> std::optional<NpcSwing> {
        auto motion = NpcAttackCatalog::resolve_motion(ability, data.attacks.default_reach(), data.abilities,
                                                       data.timing, data.sections, &data.records, &data.hits);
        if (!motion.complete()) return std::nullopt;
        return motion;
    };
    inputs.stuck = [data](const NpcSwing& swing, const world::NpcCombatPlan& plan) {
        return stuck_stance(swing, plan, data.records, data.hits);
    };
    return inputs;
}

std::string stuck_stance(const NpcSwing& swing, const world::NpcCombatPlan& plan, const EffectRecordCatalog& records,
                         const AbilityHitCatalog& hits) {
    if (swing.lands_damage() || plan.by_transition.empty()) return {};
    const auto takes_off = [&](uint64_t ability, const std::string& effect) {
        const auto* keys = hits.find(ability);
        if (!keys) return false;
        return std::any_of(keys->hits.begin(), keys->hits.end(), [&](const auto& entry) {
            const auto* hit = entry.second ? records.hit_by_id(entry.second) : nullptr;
            return hit && std::find(hit->removes.begin(), hit->removes.end(), effect) != hit->removes.end();
        });
    };
    for (const auto& landing : swing.landings) {
        if (landing.kind != NpcLandingKind::Self) continue;
        const auto* hit = records.hit_by_id(landing.hit_id);
        if (!hit) continue;
        for (const auto& applied : hit->effects) {
            const auto* effect = applied.effect_id ? records.find_by_id(applied.effect_id) : records.find(applied.effect);
            if (!effect || !effect->infinite_duration) continue;
            const bool an_option_ends_it = std::any_of(plan.options.begin(), plan.options.end(), [&](const auto& one) {
                return takes_off(one.ability_id, effect->name);
            });
            if (an_option_ends_it) continue;
            std::string enders;
            for (const auto ability : plan.by_transition) {
                if (!takes_off(ability, effect->name)) continue;
                const auto* keys = hits.find(ability);
                enders += (enders.empty() ? "" : " and ") +
                          (keys && !keys->name.empty() ? keys->name : fmt::format("{:#x}", ability));
            }
            if (!enders.empty())
                return fmt::format("it puts {} on its creature with no end, and only {}, cast in a state a transition "
                                   "enters that this server does not run, takes it off",
                                   effect->name, enders);
        }
    }
    return {};
}

bool is_unconditional_death(const std::string& ability) {
    // Forgelord Zammer's The Curse of Atrax (#1781): ST_DunirFighter_Forgelord_Zammer casts it in Root/Dead/Predeath/
    // Effect Check [90] while Dunir_OvercurseExplosion_Effect (0x5429e740c51203d1) stands on him, and his Spawn [3]
    // puts that on him under no condition (Apply Overcurse Effect Ability [6]). The effect has no end, is not
    // dispellable and persists through death (design/effect-records.json); its requirement, HasAlignment
    // 6064632734999710073, is one of Dunir_Fighter_C's StartingAlignments (config/monsters/blueprints/
    // Dunir_Fighter.json:347), which he inherits. So every death of his casts it. The other Dunir's own Curse of
    // Atrax is not here: their Overcurse is a roll at spawn (ChanceOnSpawn_OvercurseEffect).
    static const std::set<std::string> kUnconditional{
        "Mycellion_Kid_SporeRelease", "Mycellion_Kid_SporeRelease_Blind", "Mycellion_Kid_SporeRelease_Paralyze",
        "Scorpion_DeathExplosion",    "Hoarder_ToxicExplosion",           "CrawlerAutomata_Destruct",
        "Dunir_ForgelordZammer_TheCurseOfAtrax"};
    return kUnconditional.count(ability) != 0;
}

NpcDeathSwings death_swings(const world::NpcCombatPlan& plan, const std::string& class_path,
                            const ClassPlanData& data, const NpcResolveRules& rules) {
    NpcDeathSwings out;
    std::set<uint64_t> seen;
    std::set<std::string> variant_of;
    for (const auto& death : plan.death) {
        if (!seen.insert(death.ability_id).second) continue;
        // Only the deaths the design shows to be unconditional burst. A Resurrect, a Black Lung variant, a
        // curse's explosion or a howl are cast under a check on the creature (an effect it carries, a roll)
        // that the plan does not read: bursting them on every death would make every skeleton explode.
        if (!is_unconditional_death(death.ability)) {
            out.why.push_back(death.ability + ": cast under a check the plan does not read, not fired");
            continue;
        }
        // `.../Spore Explosion (Blind)` is a variant of `.../Spore Explosion (Poison)`: the same state, one
        // trailing parenthesis apart.
        const auto open = death.state.rfind(" (");
        const auto family = open == std::string::npos || death.state.back() != ')' ? death.state
                                                                                   : death.state.substr(0, open);
        if (!variant_of.insert(family).second) {
            out.why.push_back(death.ability + ": a variant of " + family + ", chosen by what the tree does not name");
            continue;
        }
        NpcAttack synthetic;
        synthetic.class_path = class_path;
        synthetic.abilities = {death.ability};
        synthetic.reach_cm = data.attacks.default_reach();
        synthetic.from_tree = true;
        auto resolved = NpcAttackCatalog::resolve(synthetic, 0, data.abilities, data.records, data.timing,
                                                  data.sections, &data.targeting, &data.hits, rules, 0, data.zones);
        if (!resolved.complete()) {
            out.why.push_back(death.ability + ": does not resolve (" + resolved.refused + ")");
            continue;
        }
        const bool strikes = std::any_of(resolved.landings.begin(), resolved.landings.end(), [](const auto& l) {
            return l.kind != NpcLandingKind::Self;
        });
        if (!strikes) {
            out.why.push_back(death.ability + ": lands on its caster alone, not a burst");
            continue;
        }
        out.swings.push_back(std::move(resolved));
    }
    return out;
}

ClassPlan build_class_plan(const world::NpcCombatPlan& tree_plan, const ClassPlanInputs& inputs) {
    const auto& plan = tree_plan;
    NpcPlannedRotation planned;
    planned.swings.resize(plan.options.size());
    // 1.
    for (size_t index = 0; index < plan.options.size(); ++index) {
        const auto& option = plan.options[index];
        if (option.action) continue;   // no ability: its effects, flags, aim, arms, and wait are the server's (W42)
        if (option.ability.empty()) {
            planned.unresolved.push_back(option.state + ": its ability has no name in the design data");
            continue;
        }
        std::string why;
        if (inputs.resolve)
            if (auto swing = inputs.resolve(option, why)) {
                // A stance only a transition this server does not run would
                // end (#1545, `stuck_stance`): never thrown.
                if (const auto stuck = inputs.stuck ? inputs.stuck(*swing, plan) : std::string(); !stuck.empty()) {
                    planned.unresolved.push_back(option.ability + ": " + stuck);
                    continue;
                }
                // A swing that deals no damage -- a roar, a buff, a debuff
                // (round 2, stage 2.6) -- is thrown only where the tree holds
                // it back by something this server reads: a rage or an aura
                // its tree gates on health or a one-off transition would
                // otherwise be thrown on every free tick, and the plan
                // refused for it (`plan_unsound`).
                // Nor one that lands only through a hit window (stage 2.2): a
                // plan sound before windows were read stays sound -- the
                // warbeast's EarthshakingLow, held by nothing its generator
                // reads, would have refused its whole plan.
                const bool through_windows =
                    !swing->landings.empty() &&
                    std::all_of(swing->landings.begin(), swing->landings.end(),
                                [](const NpcSwingLanding& landing) { return landing.window || !landing.deals_damage(); });
                if (swing->motion_only || option.via == world::NpcPlanOption::Via::FollowUp || held(option) ||
                    (swing->lands_damage() && !through_windows)) {
                    planned.swings[index] = std::move(*swing);
                    continue;
                }
                why = swing->lands_damage()
                          ? "it lands only through a hit window, and nothing this server reads holds it back"
                          : "it deals no damage, and nothing this server reads holds it back";
            }
        // A state that puts an effect on the creature beside an ability that lands nothing (W42, Skla'Risha's
        // SplitTailPhaseChange and its Boast) plays that ability as a motion: the effect is what it does.
        if (!option.self_effects.empty() && inputs.motion)
            if (auto motion = inputs.motion(option.ability)) {
                planned.swings[index] = std::move(*motion);
                continue;
            }
        planned.unresolved.push_back(option.ability + ": " + (why.empty() ? std::string("no swing") : why));
    }
    ClassPlan built;
    // 2.
    if (inputs.motion_only && inputs.motion)
        for (size_t index = 0; index < plan.options.size(); ++index) {
            const auto& option = plan.options[index];
            // One whose end moves the fight into another phase (W39) plays all the same: the Cyclops shaman's
            // TreePickup fires no hit, and its phase is how its fight goes on.
            if (planned.swings[index] || option.ability.empty() || (option.follow_ups.empty() && !option.enters_phase))
                continue;
            const bool leads_to_a_blow = option.enters_phase.has_value() ||
                std::any_of(option.follow_ups.begin(), option.follow_ups.end(), [&](const auto& up) {
                    return up.option < planned.swings.size() && planned.swings[up.option] &&
                           !planned.swings[up.option]->motion_only;
                });
            if (!leads_to_a_blow) continue;
            auto motion = inputs.motion(option.ability);
            if (!motion) continue;
            planned.swings[index] = std::move(*motion);
            built.motions.push_back(option.ability);
            const auto said = std::find_if(planned.unresolved.begin(), planned.unresolved.end(),
                                           [&](const auto& line) { return line.rfind(option.ability + ": ", 0) == 0; });
            if (said != planned.unresolved.end()) planned.unresolved.erase(said);
        }
    // 3.
    std::vector<const NpcSwing*> kept_swings;
    if (inputs.legacy_timers && inputs.legacy) {
        std::vector<uint64_t> swinging;
        for (size_t index = 0; index < plan.options.size(); ++index)
            if (planned.swings[index]) swinging.push_back(plan.options[index].ability_id);
        for (size_t drop = 0; drop < plan.unmodelled.size(); ++drop) {
            const auto& dropped = plan.unmodelled[drop];
            if (std::find(swinging.begin(), swinging.end(), dropped.ability_id) != swinging.end()) continue;
            for (const auto& timer : inputs.legacy->timers) {
                const auto swing = std::find_if(timer.swings.begin(), timer.swings.end(),
                                                [&](const auto& one) { return one.ability_id == dropped.ability_id; });
                if (swing == timer.swings.end()) continue;
                built.kept.push_back({drop, timer.task_identifier, timer.threshold_seconds,
                                      std::max(0.0, swing->reach_cm - std::max(0.0, inputs.radii_cm))});
                kept_swings.push_back(&*swing);
                swinging.push_back(dropped.ability_id);
                break;
            }
        }
    }
    if (built.kept.empty()) {
        built.plan = plan;
        built.planned = std::move(planned);
    } else {
        auto merged = keep_legacy_timers(plan, built.kept);
        built.planned.unresolved = std::move(planned.unresolved);
        built.planned.swings.resize(merged.plan.options.size());
        for (size_t index = 0; index < merged.source.size(); ++index) {
            const long from = merged.source[index];
            if (from >= 0) built.planned.swings[index] = std::move(planned.swings[static_cast<size_t>(from)]);
            else built.planned.swings[index] = *kept_swings[static_cast<size_t>(-1 - from)];
        }
        built.plan = std::move(merged.plan);
    }
    // 4.
    built.unsound = plan_unsound(built.plan, built.planned);
    return built;
}

std::optional<size_t> choose_option(const world::NpcCombatPlan& plan, const NpcPlannedRotation& planned,
                                    const world::NpcFight& fight, const PlanContext& context, std::mt19937& rolls) {
    // The swing that just ended waits (`NpcPlanOption::hold_s`): nothing is
    // picked until then.
    if (fight.hold_until.time_since_epoch().count() && context.now < fight.hold_until) return std::nullopt;
    const std::function<bool(size_t)> open = [&](size_t index) {
        const auto& option = plan.options[index];
        if (option.via == world::NpcPlanOption::Via::FollowUp || (!option.action && !resolved(planned, index)))
            return false;
        if (option.phase && *option.phase != fight.phase) return false;
        if (!option_open(option, fight, context)) return false;
        if (!random_passes(option, context, rolls)) return false;
        return !context.usable || (*context.usable)(option);
    };
    for (size_t index = 0; index < plan.options.size(); ++index)
        if (open(index)) return next_turn(plan, fight, index, open);
    return std::nullopt;
}

std::vector<size_t> roll_follow_ups(const world::NpcCombatPlan& plan, size_t finished, std::mt19937& rolls) {
    std::vector<size_t> offered;
    if (finished >= plan.options.size()) return offered;
    const auto& ups = plan.options[finished].follow_ups;
    // One transition is one group (`NpcPlanFollowUp::transition`): its chance
    // rolled once, for all of its options.
    for (size_t i = 0; i < ups.size();) {
        size_t end = i + 1;
        while (end < ups.size() && ups[end].transition == ups[i].transition) ++end;
        if (rolls_under(ups[i].p, rolls))
            for (size_t j = i; j < end; ++j) offered.push_back(ups[j].option);
        i = end;
    }
    return offered;
}

std::optional<size_t> choose_follow_up(const world::NpcCombatPlan& plan, const NpcPlannedRotation& planned,
                                       const std::vector<size_t>& candidates, const world::NpcFight& fight,
                                       const PlanContext& context, std::mt19937& rolls) {
    for (const auto index : candidates) {
        if (index >= plan.options.size() || !resolved(planned, index)) continue;
        const auto& option = plan.options[index];
        if (option.phase && *option.phase != fight.phase) continue;
        if (!option_open(option, fight, context) || !random_passes(option, context, rolls)) continue;
        if (context.usable && !(*context.usable)(option)) continue;
        return index;
    }
    return std::nullopt;
}

bool follow_up_keeps_turn(const world::NpcCombatPlan& plan, const world::NpcFight& fight, size_t next) {
    if (fight.follow_up.empty() || !fight.follow_up_of || *fight.follow_up_of >= plan.options.size()) return false;
    for (const auto& up : plan.options[*fight.follow_up_of].follow_ups)
        if (up.option == next) return up.keeps_turn;
    return false;
}

void arm_cooldowns(world::NpcFight& fight, const world::NpcPlanOption& option, Clock::time_point now,
                   std::mt19937* rolls) {
    for (const auto& arm : option.arms) {
        if (arm.task.empty() || !(arm.seconds > 0)) continue;
        const double length = rolls && !arm.roll.empty() ? roll_branches(arm.roll, *rolls) : arm.seconds;
        fight.cooldown_ready[arm.task] = now + seconds(length);
    }
}

void finish_swing(world::NpcFight& fight, const world::NpcCombatPlan& plan, size_t option, Clock::time_point now,
                  bool dropped, bool arm, std::mt19937& rolls, bool rolled_cooldowns, bool interrupted) {
    fight.follow_up.clear();
    fight.follow_up_of.reset();
    fight.hold_until = {};
    fight.hold_stands = false;
    if (option >= plan.options.size()) return;
    // W39: its state's completion leads into another phase -- on any end, as the tree's OnStateCompleted
    // transitions do (Treeplacement -> TreePlacementWait -> TreePhase).
    if (const auto next = plan.options[option].enters_phase; next && *next < plan.phases.size()) {
        fight.phase = *next;
        fight.phase_began = now;
    }
    if (interrupted) {
        // The UseAbility's tick (protocol-ref) ends an ability that is over
        // Succeeded when (bSucceedIfInterrupted or not interrupted) and the
        // creature is under no override velocity whose origin is not valid
        // (protocol-ref), Failed otherwise; on Failed its StateCompleted
        // (protocol-ref) writes FailureCooldown under its own TaskIdentifier at
        // the tree's time (FNPCTaskTimeInfo +0x10/+0x14). The third term is
        // not modelled: whether a lunge window (VelocityToLocation) the cut
        // stopped still holds its override at that tick is not settled
        // (docs/creature-ai.md, "Cadence").
        if (!plan.options[option].succeed_if_interrupted) {
            const auto& failure = plan.options[option].failure_arm;
            if (!failure.task.empty()) fight.cooldown_ready[failure.task] = now + seconds(failure.seconds);
            return;
        }
    } else if (dropped) {
        return;
    }
    if (arm) arm_cooldowns(fight, plan.options[option], now, rolled_cooldowns ? &rolls : nullptr);
    fight.follow_up = roll_follow_ups(plan, option, rolls);
    if (!fight.follow_up.empty()) fight.follow_up_of = option;
    if (const auto& hold = plan.options[option].hold_s; hold && *hold > 0) {
        fight.hold_until = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(*hold));
        fight.hold_stands = plan.options[option].hold_stands;
    }
}

bool holds_still(const world::NpcFight& fight, Clock::time_point now) {
    return fight.hold_stands && fight.hold_until.time_since_epoch().count() && now < fight.hold_until;
}

bool waits_out_hold(const world::NpcCombatPlan& plan, const world::NpcFight& fight, Clock::time_point now) {
    return !plan.stands.empty() && fight.hold_until.time_since_epoch().count() && now < fight.hold_until;
}

const world::NpcPlanStand* stands_at(const world::NpcCombatPlan& plan, std::optional<size_t> chosen,
                                     const world::NpcFight& fight, const PlanContext& context) {
    if (fight.hold_until.time_since_epoch().count() && context.now < fight.hold_until) return nullptr;
    for (const auto& stand : plan.stands) {
        if (chosen && *chosen < stand.after_option) return nullptr;
        if (!option_open(stand.gates, fight, context)) continue;
        // A stand waits for an option before it to come off cooldown (e.g.
        // ST_AshenHauntMage's NoRangeAttackAvailable). When crowd control
        // (such as Status_Silenced) disables every non-follow-up option before
        // the stand, holding at range leaves the creature idle for the silence
        // duration; skip the stand so it closes into melee to swing (#1895).
        if (context.cc_disabled) {
            const size_t limit = std::min(stand.after_option, plan.options.size());
            bool saw_option = false;
            bool all_cc_disabled = true;
            for (size_t i = 0; i < limit; ++i) {
                if (plan.options[i].via == world::NpcPlanOption::Via::FollowUp) continue;
                saw_option = true;
                if (!(*context.cc_disabled)(plan.options[i])) {
                    all_cc_disabled = false;
                    break;
                }
            }
            if (saw_option && all_cc_disabled) continue;
        }
        return &stand;
    }
    return nullptr;
}

namespace {
/// The farthest an option the fight state chooses swings from, among those
/// with no minimum distance: what "close enough" is for the plan.
double farthest_plain_reach(const world::NpcCombatPlan& plan) {
    // A legacy timer kept for a dropped ability (`keep_legacy_timers`) is
    // not the tree's: it neither moves where the chase stops nor what counts
    // as in reach.
    double farthest = 0;
    for (const auto& option : plan.options)
        if (option.via != world::NpcPlanOption::Via::FollowUp && !option.legacy_timer && !option.beyond_cm &&
            option.within_cm)
            farthest = std::max(farthest, *option.within_cm);
    return farthest;
}
}  // namespace

const world::NpcPlanChase* phase_chase(const world::NpcCombatPlan& plan, const world::NpcFight* fight) {
    if (fight && fight->phase > 0 && fight->phase < plan.phases.size() && plan.phases[fight->phase].chase)
        return &*plan.phases[fight->phase].chase;
    return plan.chase ? &*plan.chase : nullptr;
}

std::optional<double> chase_arrival_edge_cm(const world::NpcCombatPlan& plan, const world::NpcFight* fight) {
    if (const auto* chase = phase_chase(plan, fight)) return std::max(0.0, chase->arrival_cm);
    const double farthest = farthest_plain_reach(plan);
    if (farthest > 0) return 0.8 * farthest;
    return std::nullopt;
}

double plan_reach_edge_cm(const world::NpcCombatPlan& plan, const world::NpcFight* fight) {
    const auto* chase = phase_chase(plan, fight);
    return std::max(chase ? chase->arrival_cm : 0.0, farthest_plain_reach(plan));
}

double landing_edge_cm(const world::NpcPlanOption& option, const NpcSwing& swing, double radii_cm) {
    if (option.within_cm) return *option.within_cm;
    return std::max(0.0, swing.reach_cm - std::max(0.0, radii_cm));
}

std::optional<double> lock_on_max_distance_cm(const world::NpcPlanOption* option, double landing_edge,
                                              double radii_cm, double max_grace_cm, bool check_validity,
                                              double valid_distance_cm) {
    const bool has_gate_cap = option && option->within_cm && *option->within_cm > 0 && landing_edge > 0 &&
                              max_grace_cm > 0;
    const double grace_cap = has_gate_cap ? landing_edge + std::max(0.0, radii_cm) + max_grace_cm : 0.0;
    if (check_validity && valid_distance_cm > 0)
        return has_gate_cap ? std::min(valid_distance_cm, grace_cap) : valid_distance_cm;
    if (has_gate_cap) return grace_cap;
    return std::nullopt;
}

double volume_start_edge_cm(const world::NpcPlanOption& option, const NpcSwing& swing, double radii_cm) {
    const double gate = landing_edge_cm(option, swing, radii_cm);
    // Only a gate the record itself allows (at or inside its `valid_distance`) is a start inside the swing's
    // own reach. A gate beyond it (CrawlerAutomata_Vault 1600, Bear_Ravage 1800-2400) is
    // where root motion carries the creature, and stays a landing by distance.
    if (!swing.reach_from_record || !(swing.usage_range_cm > 0) || gate > swing.usage_range_cm) return gate;
    return std::min(gate, std::max(0.0, swing.reach_cm - std::max(0.0, radii_cm)));
}

std::string describe_arms(const world::NpcPlanOption& option) {
    std::string out;
    for (const auto& arm : option.arms) {
        if (!out.empty()) out += ", ";
        if (arm.roll.size() == 1 && arm.roll.front().high > arm.roll.front().low)
            out += fmt::format("{} {:.1f}-{:.1f} s", arm.task, arm.roll.front().low, arm.roll.front().high);
        else if (!arm.roll.empty())
            out += fmt::format("{} {:.1f} s rolled", arm.task, arm.seconds);
        else
            out += fmt::format("{} {:.1f} s", arm.task, arm.seconds);
    }
    return out.empty() ? std::string("no cooldown") : out;
}

}  // namespace aoc::abilities
