#include "abilities/commander_kit.h"

#include "abilities/ability_catalog.h"
#include "abilities/ability_hit_catalog.h"
#include "abilities/cast_section_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/timing_catalog.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <stdexcept>

#include <fmt/format.h>

namespace aoc::abilities {
namespace {

using Clock = world::NpcFight::Clock;
using Doing = world::NpcKitState::Doing;

Clock::duration seconds(double value) {
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(value));
}

bool has_swing(const NpcPlannedRotation& planned, size_t option) {
    return option < planned.swings.size() && planned.swings[option].has_value();
}

bool gcd_ready(const world::NpcFight& fight, Clock::time_point now) {
    const auto ready = fight.cooldown_ready.find(kKitGlobalCooldown);
    return ready == fight.cooldown_ready.end() || !(now < ready->second);
}

void arm_gcd(world::NpcFight& fight, const world::NpcKitRules& rules, Clock::time_point from) {
    fight.cooldown_ready[kKitGlobalCooldown] = from + seconds(rules.global_cooldown_s);
}

/// An STT Wait under a state that stops it: it picks nothing, standing, until `until`.
void hold(world::NpcFight& fight, Clock::time_point until) {
    fight.hold_until = until;
    fight.hold_stands = true;
}

bool holding(const world::NpcFight& fight, Clock::time_point now) {
    return fight.hold_until.time_since_epoch().count() && now < fight.hold_until;
}

bool odd(int phase) { return phase % 2 != 0; }

constexpr size_t kOpener = kit_option(KitRole::Opener), kBasic = kit_option(KitRole::Basic),
                 kTankBuster = kit_option(KitRole::TankBuster), kAoe = kit_option(KitRole::Aoe),
                 kUltimate = kit_option(KitRole::Ultimate), kWhispers = kit_option(KitRole::Whispers),
                 kMassDominion = kit_option(KitRole::MassDominion), kPulse = kit_option(KitRole::Pulse),
                 kRain = kit_option(KitRole::Rain), kBarrage = kit_option(KitRole::Barrage),
                 kWarp = kit_option(KitRole::Warp);

/// Each role's state in ST_Ancient_One, by its path under Combat and its index (the tree's own numbering).
struct RoleState {
    const char* state;
    size_t index;
};
constexpr RoleState kRoleStates[kKitRoles] = {
    {"Combat Initialization", 3},
    {"Normal Phase/Basic Attacks/Void Arc", 94},
    {"Normal Phase/Special Abilities/Tank Buster", 73},
    {"Normal Phase/Special Abilities/AOE/Unique", 69},
    {"Normal Phase/Ultimate Ability", 57},
    {"Normal Phase/Special Abilities/Void Barrage & Whisper/Whispers from the One", 85},
    {"Normal Phase/Special Abilities/AOE/Mass Dominion", 68},
    {"Normal Phase/Special Abilities/Mass Repulsion & Rain of Void/Mass Repulsion", 80},
    {"Normal Phase/Special Abilities/Mass Repulsion & Rain of Void/Rain of Void", 81},
    {"Normal Phase/Special Abilities/Void Barrage & Whisper/Void Barrage", 84},
    {"Normal Phase/Special Abilities/Haunting Warp", 89},
};

/// `swing` with nothing to land: its montage, release and lunges kept (`NpcSwing::motion_only`).
NpcSwing as_motion(NpcSwing swing) {
    swing.landings.clear();
    swing.unresolved_landings.clear();
    swing.motion_only = true;
    return swing;
}

void read_rules(const nlohmann::json& block, world::NpcKitRules& rules) {
    const auto number = [&](const char* key, double& into) {
        if (const auto it = block.find(key); it != block.end()) into = it->get<double>();
    };
    const auto whole = [&](const char* key, int& into) {
        if (const auto it = block.find(key); it != block.end()) into = it->get<int>();
    };
    const auto list = [&](const char* key, std::vector<double>& into) {
        if (const auto it = block.find(key); it != block.end()) into = it->get<std::vector<double>>();
    };
    const auto counts = [&](const char* key, std::vector<int>& into) {
        if (const auto it = block.find(key); it != block.end()) into = it->get<std::vector<int>>();
    };
    number("global_cooldown_s", rules.global_cooldown_s);
    number("basic_within_cm", rules.basic_within_cm);
    number("basic_angle_deg", rules.basic_angle_deg);
    number("tank_buster_within_cm", rules.tank_buster_within_cm);
    number("tank_buster_angle_deg", rules.tank_buster_angle_deg);
    list("special_cooldown_s", rules.special_cooldown_s);
    number("first_special_s", rules.first_special_s);
    number("after_ultimate_s", rules.after_ultimate_s);
    number("ultimate_wait_s", rules.ultimate_wait_s);
    list("health_steps", rules.health_steps);
    number("step_wait_s", rules.step_wait_s);
    number("after_step_s", rules.after_step_s);
    whole("ultimate_rotations", rules.ultimate_rotations);
    whole("rotation_phase", rules.rotation_phase);
    whole("mass_dominion_phase", rules.mass_dominion_phase);
    whole("rain_phase", rules.rain_phase);
    whole("whispers_phase", rules.whispers_phase);
    whole("warp_after_aoe_phase", rules.warp_after_aoe_phase);
    whole("warp_after_tank_buster_phase", rules.warp_after_tank_buster_phase);
    whole("sequence_max", rules.sequence_max);
    whole("sequence_after_phase", rules.sequence_after_phase);
    number("warp_min_cm", rules.warp_min_cm);
    number("warp_max_cm", rules.warp_max_cm);
    number("arrival_cm", rules.arrival_cm);
    number("arrival_no_los_cm", rules.arrival_no_los_cm);
    const auto text = [&](const char* key, std::string& into) {
        if (const auto it = block.find(key); it != block.end()) into = it->get<std::string>();
    };
    text("essence_effect", rules.essence_effect);
    whole("ultimate_essence_stacks", rules.ultimate_essence_stacks);
    text("essence_clear_hit", rules.essence_clear_hit);
    counts("warden_counts", rules.warden_counts);
    number("warden_distance_cm", rules.warden_distance_cm);
    number("warden_health_scale", rules.warden_health_scale);
    number("white_noise_cooldown_s", rules.white_noise_cooldown_s);
}

}  // namespace

const char* kit_role_key(KitRole role) {
    switch (role) {
    case KitRole::Opener: return "opener";
    case KitRole::Basic: return "basic";
    case KitRole::TankBuster: return "tank_buster";
    case KitRole::Aoe: return "aoe";
    case KitRole::Ultimate: return "ultimate";
    case KitRole::Whispers: return "whispers";
    case KitRole::MassDominion: return "mass_dominion";
    case KitRole::Pulse: return "pulse";
    case KitRole::Rain: return "rain";
    case KitRole::Barrage: return "barrage";
    case KitRole::Warp: return "warp";
    }
    return "?";
}

CommanderKitCatalog CommanderKitCatalog::load(const std::filesystem::path& file) {
    std::ifstream input(file);
    if (!input) return {};
    const auto document = nlohmann::json::parse(input, nullptr, false);
    if (document.is_discarded() || !document.is_object()) {
        CommanderKitCatalog catalog;
        catalog.problem_ = "it is not a JSON object";
        return catalog;
    }
    return from_json(document);
}

CommanderKitCatalog CommanderKitCatalog::from_json(const nlohmann::json& document) {
    CommanderKitCatalog catalog;
    const auto block = document.find("commander_kits");
    if (block == document.end()) return catalog;
    try {
        if (!block->is_object()) throw std::runtime_error("\"commander_kits\" is not an object");
        catalog.tree_ = block->value("tree", std::string{});
        world::NpcKitRules shared;
        if (const auto rules = block->find("rules"); rules != block->end()) read_rules(*rules, shared);
        // Complete Special Abilities' cooldown is read by the index the special was chosen at, 0 to the wrap.
        if (shared.sequence_max < 1 || shared.special_cooldown_s.size() != static_cast<size_t>(shared.sequence_max) + 1)
            throw std::runtime_error("rules.special_cooldown_s does not hold one cooldown for each sequence index 0.." +
                                     std::to_string(shared.sequence_max));
        // Harbinger H5b2: one Warden count for each health step, the Summon at step i standing warden_counts[i].
        if (shared.warden_counts.size() != shared.health_steps.size())
            throw std::runtime_error("rules.warden_counts does not hold one count for each of the " +
                                     std::to_string(shared.health_steps.size()) + " health steps");
        for (const auto& entry : block->at("kits")) {
            CommanderKit kit;
            kit.class_path = entry.at("class").get<std::string>();
            kit.rules = shared;
            kit.rules.commander = entry.at("commander").get<std::string>();
            kit.warden = entry.value("warden", std::string{});
            const auto& abilities = entry.at("abilities");
            for (size_t role = 0; role < kKitRoles; ++role)
                kit.abilities[role] = abilities.at(kit_role_key(static_cast<KitRole>(role))).get<std::string>();
            catalog.kits_.push_back(std::move(kit));
        }
    } catch (const std::exception& ex) {
        catalog.kits_.clear();
        catalog.problem_ = std::string("commander_kits was not read: ") + ex.what();
    }
    return catalog;
}

const CommanderKit* CommanderKitCatalog::for_lineage(const std::vector<std::string>& lineage) const {
    for (auto step = lineage.rbegin(); step != lineage.rend(); ++step)
        for (const auto& kit : kits_)
            if (kit.class_path == *step) return &kit;
    return nullptr;
}

std::vector<std::string> CommanderKitCatalog::foreign(const CommanderKit& kit) const {
    std::vector<std::string> out;
    for (const auto& other : kits_) {
        if (other.class_path == kit.class_path) continue;
        for (const auto role : {KitRole::TankBuster, KitRole::Aoe, KitRole::Ultimate, KitRole::Whispers}) {
            const auto& theirs = other.ability(role);
            if (std::find(kit.abilities.begin(), kit.abilities.end(), theirs) != kit.abilities.end() &&
                std::find(out.begin(), out.end(), theirs) == out.end())
                out.push_back(theirs);
        }
    }
    return out;
}

world::NpcCombatPlan kit_plan(const CommanderKit& kit, const AbilityCatalog& abilities,
                              const world::NpcCombatPlan* tree_plan) {
    world::NpcCombatPlan plan;
    plan.id = (tree_plan ? tree_plan->id : std::string("ST_Ancient_One")) + " kit " + kit.rules.commander;
    if (tree_plan) {
        plan.tree = tree_plan->tree;
        plan.container = tree_plan->container;
        plan.leash = tree_plan->leash;
        plan.reset = tree_plan->reset;
    }
    plan.kit = kit.rules;
    plan.kit->warden_class = kit.warden;
    world::NpcPlanChase chase;
    chase.state = "Combat/Normal Phase/MoveTo";
    chase.arrival_cm = kit.rules.arrival_cm;
    chase.min_distance_if_no_los_cm = kit.rules.arrival_no_los_cm;
    plan.chase = chase;
    for (size_t role = 0; role < kKitRoles; ++role) {
        world::NpcPlanOption option;
        option.state = std::string("Combat/") + kRoleStates[role].state;
        option.state_index = kRoleStates[role].index;
        option.ability = kit.abilities[role];
        if (const auto* definition = abilities.find_by_name(option.ability)) option.ability_id = definition->id;
        option.stop_movement = true;
        option.via = world::NpcPlanOption::Via::Child;
        if (role == kBasic) {
            option.within_cm = kit.rules.basic_within_cm;
            option.angle_deg = kit.rules.basic_angle_deg;
        } else if (role == kTankBuster) {
            option.within_cm = kit.rules.tank_buster_within_cm;
            option.angle_deg = kit.rules.tank_buster_angle_deg;
        }
        plan.options.push_back(std::move(option));
    }
    return plan;
}

NpcSwing resolve_scripted_motion(const std::string& ability, double reach_cm, const AbilityCatalog& abilities,
                                 const TimingCatalog& timing, const CastSectionCatalog& sections,
                                 const EffectRecordCatalog& records, const AbilityHitCatalog& hits,
                                 std::vector<std::string>* left_out) {
    // ApplicableTargets (EffectHit::targets): a hit for its caster alone lands on nobody else.
    constexpr uint8_t kSelf = 1, kEnemy = 2;
    const auto lands_something = [](const EffectHit& hit) {
        return !hit.stat_mods.empty() || !hit.effects.empty() || !hit.recursive.empty() || !hit.projectiles.empty() ||
               !hit.self_effects.empty() || !hit.removes.empty() || !hit.modifies.empty();
    };
    const auto self_only = [](const EffectHit& hit) { return (hit.targets & kSelf) && !(hit.targets & kEnemy); };
    NpcSwing swing;
    swing.ability = ability;
    swing.reach_cm = reach_cm;
    swing.motion_only = true;
    const auto* definition = abilities.find_by_name(ability);
    if (!definition) {
        swing.refused = "no ability record called " + ability;
        return swing;
    }
    swing.ability_id = definition->id;
    const auto* record = timing.find(ability);
    if (!record) {
        swing.refused = "no montage timing for " + ability;
        return swing;
    }
    const auto step = record->for_step(0);
    if (!step.fires.empty() || !step.spawns.empty()) {
        swing.refused = ability + "'s montage fires a projectile: it is a shot, not a motion";
        return swing;
    }
    // A hit for its caster alone that only takes effects off it: nothing else it applies, moves or fires.
    const auto only_removes = [&](const EffectHit& hit) {
        return self_only(hit) && !hit.removes.empty() && hit.stat_mods.empty() && hit.effects.empty() &&
               hit.recursive.empty() && hit.projectiles.empty() && hit.self_effects.empty() && hit.modifies.empty();
    };
    const auto named = [](const EffectHit& hit) {
        return hit.name.empty() ? fmt::format("0x{:016x}", hit.id) : hit.name;
    };
    // Every hit its montage fires, by key and moment, must land nothing this server reads, or land on the caster.
    const auto* keys = hits.find(definition->id);
    std::vector<std::pair<int, double>> fired;
    for (const auto& hit : step.hits)
        if (hit.at >= 0) fired.emplace_back(hit.key, hit.at);
    for (const auto& window : step.windows) fired.emplace_back(window.key, window.at);
    std::vector<NpcSwingLanding> on_self;
    for (const auto& [key, at] : fired) {
        uint64_t hit_id = 0;
        if (keys)
            if (const auto it = keys->hits.find(key); it != keys->hits.end()) hit_id = it->second;
        if (!hit_id) continue;   // a key that names no hit fires nothing
        const auto* hit = records.hit_by_id(hit_id);
        if (!hit) {
            swing.refused = fmt::format("{}'s key {} names hit 0x{:016x}, which the effect records do not hold",
                                        ability, key, hit_id);
            return swing;
        }
        if (!lands_something(*hit)) continue;
        // A hit for the caster alone -- the Siren's Vigor from the Ocean heals her and clears her Abundant Essence
        // (Ancient_One_Siren_VigorFromTheOcean_Hit, ApplicableTargets 1, and the RemoveAllAbundantEssence it fires)
        // -- strikes nobody. Anything else that lands is a blow.
        bool own = self_only(*hit) && hit->projectiles.empty();
        for (const auto& next : hit->recursive) {
            const auto* then = records.hit_by_id(next.hit_id);
            own = own && then && self_only(*then) && then->recursive.empty() && then->projectiles.empty();
        }
        if (!own) {
            swing.refused = fmt::format("{}'s key {} lands {} (a magnitude, an effect, a hit in turn or a "
                                        "projectile): it is a blow, not a motion", ability, key, named(*hit));
            return swing;
        }
        // What of it only takes effects off the caster lands on it, at the hit's moment: the hit itself, or a hit it
        // fires in turn (Vigor's Ancient_One_RemoveAllAbundantEssence_Hit, removes Ancient_One_AbundantEssence, max
        // 20). The rest -- Vigor's heal -- is left out, and named in `left_out`.
        const auto land = [&](const EffectHit& one) {
            NpcSwingLanding landing;
            landing.at = at;
            landing.hit_key = key;
            landing.hit_id = one.id;
            landing.kind = NpcLandingKind::Self;
            on_self.push_back(landing);
        };
        if (only_removes(*hit)) {
            land(*hit);
            continue;
        }
        std::string rest = named(*hit);
        std::string parts;
        for (const auto& mod : hit->stat_mods) parts += (parts.empty() ? "" : ", ") + mod;
        for (const auto& applied : hit->effects) parts += (parts.empty() ? "" : ", ") + applied.effect;
        for (const auto& next : hit->recursive) {
            const auto* then = records.hit_by_id(next.hit_id);
            if (then && only_removes(*then)) land(*then);
            else if (then) parts += (parts.empty() ? "" : ", ") + named(*then);
        }
        if (!parts.empty()) rest += ": " + parts;
        if (left_out) left_out->push_back(rest);
    }
    std::stable_sort(on_self.begin(), on_self.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
    swing.landings = std::move(on_self);
    swing.motion_only = swing.landings.empty();
    swing.montage = sections.montage(ability, 0);
    if (!swing.montage.exportable()) {
        swing.refused = "no montage path for " + ability + ", so the client could not be shown it";
        return swing;
    }
    if (swing.montage.name != step.montage) {
        swing.refused = ability + " is timed on " + step.montage + " but plays " + swing.montage.name;
        return swing;
    }
    swing.frees_at = step.anim_end;
    if (!(swing.frees_at > 0)) {
        swing.refused = ability + "'s montage has no usable AoCAnimEnd";
        return swing;
    }
    if (definition->held) swing.releases_at = sections.resume_at(ability, 0);
    constexpr int kVelRelativeTarget = 2, kTargetSelf = 0;
    for (const auto& window : step.lunges)
        if (window.location_type == kVelRelativeTarget && window.affected == kTargetSelf) swing.lunges.push_back(window);
    return swing;
}

KitPlan build_kit_plan(const CommanderKit& kit, const world::NpcCombatPlan* tree_plan, const ClassPlanInputs& inputs,
                       const ClassPlanData& data, const std::vector<std::string>& foreign, bool warp_lands,
                       bool wardens) {
    KitPlan out;
    out.plan = kit_plan(kit, data.abilities, tree_plan);
    out.planned.swings.resize(out.plan.options.size());
    const auto& who = kit.rules.commander;
    // Abundant Essence by its records: what the Ultimates count (STC_EffectCount) and what the fight's start and its
    // leash take off (STT_RemoveEffect, done by its removal hit).
    auto& rules = *out.plan.kit;
    // Harbinger H5b2: its Wardens stand, by the switch; a kit that names no Warden class owes none.
    rules.wardens = wardens && !kit.warden.empty();
    if (wardens && kit.warden.empty())
        out.approximations.push_back(fmt::format(
            "Approximation: {}'s kit names no Warden class (`warden`): its health steps stand no Void Warden, and its "
            "Warden phase's Ultimate comes on its next global cooldown, as with harbinger_wardens off", who));
    if (const auto* effect = data.records.find(rules.essence_effect)) rules.essence_effect_id = effect->id;
    else
        out.approximations.push_back(fmt::format(
            "Approximation: {}'s Abundant Essence ({}) is in no effect record: its Ultimate never comes at {} stacks "
            "of it", who, rules.essence_effect, rules.ultimate_essence_stacks));
    if (const auto* hit = data.records.hit(rules.essence_clear_hit)) rules.essence_clear_hit_id = hit->id;
    else
        out.approximations.push_back(fmt::format(
            "Approximation: {}'s Abundant Essence removal hit ({}) is in no hit record: nothing takes the essence off "
            "at its fight's start or its leash", who, rules.essence_clear_hit));
    const auto hit_name = [&](uint64_t id) {
        const auto* hit = data.records.hit_by_id(id);
        return hit && !hit->name.empty() ? hit->name : fmt::format("0x{:016x}", id);
    };
    for (size_t role = 0; role < kKitRoles; ++role) {
        const auto& option = out.plan.options[role];
        const auto key = kit_role_key(static_cast<KitRole>(role));
        if (option.ability.empty()) {
            out.planned.unresolved.push_back(std::string(key) + ": the kit names no ability");
            continue;
        }
        std::string why;
        std::optional<NpcSwing> swing;
        if (inputs.resolve) swing = inputs.resolve(option, why);
        if (swing && role == kWarp && !warp_lands) {
            out.motions.push_back(option.ability);
            out.approximations.push_back(fmt::format(
                "Approximation: {}'s Haunting Warp ({}) plays its montage where it stands and lands nothing: retail "
                "teleports it to a player 20-40 m away (STC_CircleAOETargetSelector) and strikes there, and this "
                "server does not move a creature on a teleport", who, option.ability));
            swing = as_motion(std::move(*swing));
        }
        if (!swing) {
            std::optional<NpcSwing> motion;
            if (inputs.motion) motion = inputs.motion(option.ability);
            std::string scripted_why;
            std::vector<std::string> left_out;
            if (!motion) {
                auto scripted = resolve_scripted_motion(option.ability, data.attacks.default_reach(), data.abilities,
                                                        data.timing, data.sections, data.records, data.hits,
                                                        &left_out);
                if (scripted.complete()) motion = std::move(scripted);
                else scripted_why = scripted.refused;
            }
            if (motion) {
                if (motion->motion_only) out.motions.push_back(option.ability);
                std::string own;
                for (const auto& one : left_out) own += (own.empty() ? "" : ", ") + one;
                std::string landed;
                for (const auto& landing : motion->landings)
                    landed += (landed.empty() ? "" : ", ") + hit_name(landing.hit_id);
                const auto because = why.empty() ? std::string() : " (" + why + ")";
                if (left_out.empty())
                    out.approximations.push_back(fmt::format("Approximation: {}'s {} ({}) only plays its montage: its "
                                                             "hits land nothing this server reads{}",
                                                             who, key, option.ability, because));
                else if (landed.empty())
                    out.approximations.push_back(fmt::format("Approximation: {}'s {} ({}) only plays its montage: "
                                                             "what its hits do to it alone ({}) is left out{}",
                                                             who, key, option.ability, own, because));
                else
                    out.approximations.push_back(fmt::format(
                        "Approximation: {}'s {} ({}) plays its montage and lands only {} on itself: the rest of what "
                        "its hits do to it alone ({}) is left out{}", who, key, option.ability, landed, own, because));
                swing = std::move(motion);
            } else {
                const auto reason = why.empty() ? scripted_why : why + "; " + scripted_why;
                out.planned.unresolved.push_back(option.ability + ": " + reason);
                // The tree goes on past it, as past a UseAbility that fails (`kit_choose` passes it).
                out.approximations.push_back(fmt::format(
                    "Approximation: {}'s {} ({}) is never cast and its turn in the tree passes: {}", who, key,
                    option.ability, reason));
            }
        }
        out.planned.swings[role] = std::move(swing);
    }
    if (!foreign.empty()) {
        std::string names;
        for (const auto& one : foreign) names += (names.empty() ? "" : ", ") + one;
        out.refused = "its kit names another commander's own " + names;
    } else if (!has_swing(out.planned, kBasic)) {
        out.refused = "its Void Arc (" + kit.ability(KitRole::Basic) + ") does not resolve";
    }
    return out;
}

void kit_complete(world::NpcFight& fight, const world::NpcKitRules& rules, Clock::time_point now) {
    auto& kit = fight.kit;
    switch (kit.doing) {
    case Doing::Nothing:
    case Doing::Opener:
        break;
    case Doing::Basic:
        arm_gcd(fight, rules, now);
        break;
    case Doing::Special: {
        // Complete Special Abilities (#96): the cooldown by the index it was chosen at, then the index on.
        const auto& cooldowns = rules.special_cooldown_s;
        const int last = static_cast<int>(cooldowns.size()) - 1;
        const double cooldown = cooldowns.empty() ? 6.0 : cooldowns[static_cast<size_t>(std::clamp(kit.special_at, 0, last))];
        kit.special_ready = now + seconds(cooldown);
        kit.sequence = kit.special_at + 1 > rules.sequence_max ? 1 : kit.special_at + 1;
        if (kit.counts_rotation) ++kit.rotations;
        // Special Abilities' own AoCSTT_Base: the GCD, armed as the state completes.
        arm_gcd(fight, rules, now);
        break;
    }
    case Doing::Ultimate:
        if (odd(kit.phase)) {
            // Post Ult Wait (#61): the special cooldown set, then the wait.
            kit.special_ready = now + seconds(rules.after_ultimate_s);
            hold(fight, now + seconds(rules.ultimate_wait_s));
        } else {
            // The Warden phase's Post Ult Wait (#43), then Proceed Phase (#44), then Combat Actions' GCD.
            const auto proceed = now + seconds(rules.ultimate_wait_s);
            hold(fight, proceed);
            ++kit.phase;
            kit.sequence = rules.sequence_after_phase;
            kit.special_ready = proceed + seconds(rules.after_ultimate_s);
            arm_gcd(fight, rules, proceed);
        }
        break;
    case Doing::Step: {
        // Summon (#65): its Void Wardens (Harbinger H5b2, `harbinger_wardens`: the step's count, owed to the server,
        // which stands them), Phase + 1, the special cooldown. The step at Phase 1 is the first, at Phase 3 the second.
        const auto step = static_cast<size_t>(std::max(0, (kit.phase - 1) / 2));
        if (rules.wardens && step < rules.warden_counts.size()) kit.summon_owed = std::max(0, rules.warden_counts[step]);
        ++kit.phase;
        kit.special_ready = now + seconds(rules.after_step_s);
        break;
    }
    case Doing::WhiteNoise:
        // Complete White Noise (#54): the special cooldown, 5 s (its GenerateFloat, bound over the task's literal 10);
        // then Combat Actions' own AoCSTT_Base arms the GCD.
        kit.special_ready = now + seconds(rules.white_noise_cooldown_s);
        arm_gcd(fight, rules, now);
        break;
    }
    kit.doing = Doing::Nothing;
    kit.chain.clear();
    kit.counts_rotation = false;
}

std::optional<size_t> kit_choose(const world::NpcCombatPlan& plan, const NpcPlannedRotation& planned,
                                 world::NpcFight& fight, const PlanContext& context) {
    if (!plan.kit || plan.options.size() < kKitRoles) return std::nullopt;
    const auto& rules = *plan.kit;
    auto& kit = fight.kit;
    const auto now = context.now;
    kit.stationary = false;   // #53 Stationary is chosen afresh each tick, as its OnTick transition asks Combat again
    if (!kit.begun) {
        // Combat Initialization: SetSpecialAbilityCooldowns at its class default, and its RemoveEffect of 20 Abundant
        // Essence (the tree's task 14), owed to the server.
        kit.begun = true;
        kit.special_ready = now + seconds(rules.first_special_s);
        kit.clear_essence = true;
    }
    if (holding(fight, now)) return std::nullopt;
    const auto castable = [&](size_t option) {
        if (!has_swing(planned, option)) return false;
        if (option == kWarp) {
            const bool ringed = context.someone_between
                                    ? (*context.someone_between)(rules.warp_min_cm, rules.warp_max_cm)
                                    : context.edge_cm >= rules.warp_min_cm && context.edge_cm <= rules.warp_max_cm;
            if (!ringed) return false;
        }
        return !context.usable || (*context.usable)(plan.options[option]);
    };
    const auto pass_uncastable = [&] {
        while (!kit.chain.empty() && !castable(kit.chain.front())) kit.chain.erase(kit.chain.begin());
    };
    // 0. The state in progress: its next link.
    pass_uncastable();
    if (!kit.chain.empty()) return kit.chain.front();
    if (kit.doing != Doing::Nothing) {
        kit_complete(fight, rules, now);
        if (holding(fight, now)) return std::nullopt;
    }
    const auto begin = [&](Doing doing, std::vector<size_t> chain) -> std::optional<size_t> {
        kit.doing = doing;
        kit.chain = std::move(chain);
        pass_uncastable();
        if (!kit.chain.empty()) return kit.chain.front();
        // Nothing of it can be cast: it completes at once, as its failed UseAbility would.
        kit_complete(fight, rules, now);
        return std::nullopt;
    };
    // 1. Combat Initialization's Teleport.
    if (!kit.opened) {
        kit.opened = true;
        if (auto first = begin(Doing::Opener, {kOpener})) return first;
    }
    const bool gcd = gcd_ready(fight, now);
    // Its own Abundant Essence at 20 stacks or more: the OR on both Ultimates (STC_EffectCount_C_1 and _C_2,
    // Ancient_One_AbundantEssence >= 20). None while Combat Initialization's removal of 20 is still owed: what stands
    // now is going (at most 20 ever stand).
    const bool essence_full = !kit.clear_essence && rules.ultimate_essence_stacks > 0 &&
                              kit_essence(rules, context.own_effects, now) >= rules.ultimate_essence_stacks;
    // The Warden phase (#36), with `harbinger_wardens` off (H5b1): on Combat Actions' GCD, its Ultimate (#38) -- no
    // Warden stands -- or, should one be said to stand, at 20 Abundant Essence; between, it chases.
    if (!odd(kit.phase) && !rules.wardens) {
        if (!gcd) return std::nullopt;
        if (kit.warden_stands && !essence_full) return std::nullopt;
        return begin(Doing::Ultimate, {kUltimate});
    }
    // Harbinger H5b2: Combat Actions (#37) on the GCD, its children in order; else #53 Stationary -- it stands where it
    // is, and asks again next tick. A Warden of its stands (the server's `warden_stands`, from its run's spawn book) or
    // is on its way (`summon_owed`: the Summon the server has not served yet).
    if (!odd(kit.phase)) {
        kit.stationary = true;
        if (!gcd) return std::nullopt;
        const bool warden = kit.warden_stands || kit.summon_owed > 0;
        // #38 Ultimate: no Warden of its stands (STC_Ancient_One_HasWarden, inverted), or 20 Abundant Essence.
        if (!warden || essence_full) {
            kit.stationary = false;
            return begin(Doing::Ultimate, {kUltimate});
        }
        // #45 AOE needs Ancient_One_CanUseAoEInWardenPhase on it, which only the Warden's Blueprint grants: never here.
        // #49 Basic Attacks: Void Arc within 500 cm (an AoC Distance Check alone: no angle in this phase).
        if (context.edge_cm <= rules.basic_within_cm && castable(kBasic)) {
            kit.stationary = false;
            return kBasic;
        }
        // #51 White Noise: the special cooldown out. #52 Void Barrage, then #54 Complete White Noise.
        if (!(now < kit.special_ready)) {
            const auto first = begin(Doing::WhiteNoise, {kBarrage});
            if (first) kit.stationary = false;
            return first;
        }
        return std::nullopt;
    }
    // The Normal phase. 1. Ultimate Ability (#57): Phase >= 5 and Rotation Count >= 3, or 20 Abundant Essence; no GCD
    // asked. Its own task (STT Set BBInt: Rotation Count, 0) resets the count on either path.
    if ((kit.phase >= rules.rotation_phase && kit.rotations >= rules.ultimate_rotations) || essence_full) {
        kit.rotations = 0;
        return begin(Doing::Ultimate, {kUltimate});
    }
    // 2. Summon Warden (#62): under the step's health at its phase, and no Warden of its standing (HasWarden, inverted:
    // the 30% step waits for the 65% step's Wardens to fall). It stops, waits, then teleports.
    for (size_t step = 0; step < rules.health_steps.size(); ++step)
        if (kit.phase == static_cast<int>(2 * step + 1) && context.health_fraction < rules.health_steps[step] &&
            !kit.warden_stands) {
            kit.doing = Doing::Step;
            kit.chain = {kOpener};
            hold(fight, now + seconds(rules.step_wait_s));
            return std::nullopt;
        }
    // 3. Special Abilities (#66): the special cooldown out, and the GCD.
    if (gcd && !(now < kit.special_ready)) {
        const int index = kit.sequence;
        const bool faces_buster = !context.facing_gate || context.facing_off_deg < rules.tank_buster_angle_deg;
        std::vector<size_t> chain;
        bool counts = false;
        if (index == 0 || index == 5) {
            if (kit.phase >= rules.mass_dominion_phase) chain.push_back(kMassDominion);
            chain.push_back(kAoe);
            if (kit.phase >= rules.warp_after_aoe_phase) chain.push_back(kWarp);
        } else if (index == 2 && context.edge_cm <= rules.tank_buster_within_cm && faces_buster) {
            chain.push_back(kTankBuster);
            if (kit.phase >= rules.warp_after_tank_buster_phase) chain.push_back(kWarp);
        } else if (index == 3 || index == 6) {
            chain.push_back(kPulse);
            if (kit.phase >= rules.rain_phase) chain.push_back(kRain);
            counts = kit.phase >= rules.rotation_phase;
        } else {
            chain.push_back(kBarrage);
            if (kit.phase >= rules.whispers_phase) chain.push_back(kWhispers);
        }
        kit.special_at = index;
        kit.counts_rotation = counts;
        return begin(Doing::Special, std::move(chain));
    }
    // 4. Basic Attacks (#93): asked afresh every tick, so it is no state held in progress.
    const bool faces_basic = !context.facing_gate || context.facing_off_deg < rules.basic_angle_deg;
    if (gcd && context.edge_cm <= rules.basic_within_cm && faces_basic && castable(kBasic)) return kBasic;
    // 5. MoveTo.
    return std::nullopt;
}

void kit_finished(world::NpcFight& fight, const world::NpcCombatPlan& plan, size_t option, Clock::time_point now) {
    if (!plan.kit) return;
    auto& kit = fight.kit;
    if (!kit.chain.empty() && kit.chain.front() == option) {
        kit.chain.erase(kit.chain.begin());
        if (kit.chain.empty()) kit_complete(fight, *plan.kit, now);
        return;
    }
    // Basic Attacks' Void Arc: its AoCSTT_Base arms the GCD as it completes.
    if (option == kBasic) arm_gcd(fight, *plan.kit, now);
}

int kit_essence(const world::NpcKitRules& rules, const std::vector<world::StatusEffect>* effects,
                Clock::time_point now) {
    if (!rules.essence_effect_id || !effects) return 0;
    int stacks = 0;
    for (const auto& on : *effects) {
        if (on.removed || (on.expires.time_since_epoch().count() && on.expires <= now)) continue;
        if (on.record == rules.essence_effect_id) stacks += on.stacks;
    }
    return stacks;
}

int kit_essence_to_clear(const world::NpcKitRules& rules, const std::vector<world::StatusEffect>* effects,
                         Clock::time_point now) {
    // STT_RemoveEffect's NumStacks, 20 at both Combat Initialization and Move to Leash Location: the removal hit's own
    // max_removed (Ancient_One_RemoveAllAbundantEssence_Hit, 20) is what the server lands.
    constexpr int kRemoveEffectStacks = 20;
    if (!rules.essence_clear_hit_id) return 0;
    return std::min(kit_essence(rules, effects, now), kRemoveEffectStacks);
}

std::string describe_kit(const world::NpcKitState& kit, Clock::time_point now) {
    const double special = std::max(0.0, std::chrono::duration<double>(kit.special_ready - now).count());
    return fmt::format("phase {} ({}), sequence {}, {} rotation(s), special {}", kit.phase,
                       odd(kit.phase) ? "Normal" : "Warden", kit.sequence, kit.rotations,
                       special > 0 ? fmt::format("in {:.1f} s", special) : std::string("ready"));
}

std::vector<KitWardenSpot> warden_spots(const world::NpcKitRules& rules, int count, double x_cm, double y_cm,
                                        double z_cm, double facing_deg) {
    constexpr double kPi = 3.14159265358979323846;
    std::vector<KitWardenSpot> out;
    for (int i = 0; i < count; ++i) {
        // Evenly round it, the first straight ahead of it (INFERRED: GetWardenSpawnLocation's directions are its
        // caller's, in no export).
        const double bearing = facing_deg + 360.0 * i / count;
        const double radians = bearing * kPi / 180.0;
        KitWardenSpot spot;
        spot.x_cm = x_cm + rules.warden_distance_cm * std::cos(radians);
        spot.y_cm = y_cm + rules.warden_distance_cm * std::sin(radians);
        spot.z_cm = z_cm;
        // Facing the commander: the way back along its bearing, in (-180, 180].
        double back = bearing + 180.0;
        back = std::fmod(back, 360.0);
        if (back > 180.0) back -= 360.0;
        if (back <= -180.0) back += 360.0;
        spot.yaw_deg = back;
        out.push_back(spot);
    }
    return out;
}

namespace {
std::string steps_text(const world::NpcKitRules& rules) {
    std::string steps;
    for (const auto step : rules.health_steps)
        steps += fmt::format("{}{:.0f}%", steps.empty() ? "" : " and ", 100.0 * step);
    return steps;
}
}  // namespace

std::vector<std::string> warden_approximations(const world::NpcKitRules& rules) {
    std::string counts;
    for (const auto count : rules.warden_counts) counts += fmt::format("{}{}", counts.empty() ? "" : " and ", count);
    std::vector<std::string> lines;
    lines.push_back(fmt::format(
        "Approximation: a commander's Summon (ST_Ancient_One #65) stands its Void Wardens without its cast: at its {} "
        "health steps {} of its own Warden class stand {:.0f} m round it, evenly from the way it faces, through its "
        "run's spawn book; the Summon's own ability (Ancient_One_VoidWarden, its SpawnWardens_Hit) is not cast, the "
        "counts are the tree's Warden Spawn Number and the directions are in no export (both INFERRED)",
        steps_text(rules), counts, rules.warden_distance_cm / 100.0));
    lines.push_back(fmt::format(
        "Approximation: a Void Warden fights by the server's ordinary plan of its class, notices players as any creature "
        "of its class does, and has its class's ordinary health: its own StatInitializerList3 (Ancient_One_Warden_Health,"
        " {:g} of the chain's health) is not read, and its Void Field, its Deliver and Lose Abundant Essence, the "
        "WardenProtection it puts on its commander and the Ancient_One_CanUseAoEInWardenPhase it grants (so the Warden "
        "phase's AOE, #45, is never fought) are not built",
        rules.warden_health_scale));
    lines.push_back(
        "Approximation: a commander's Wardens go with its leash and with its death (INFERRED: the tree's Move to Leash "
        "Location and Death name no Warden), and are not kept over a restart: the commander stands again afresh, at "
        "Phase 1");
    lines.push_back(
        "Approximation: the Siren's Warden-phase adds are not built: they are INFERRED (Vigor from the Ocean's), and "
        "Ancient_One_Siren_Add has no Blueprint this server opens");
    return lines;
}

std::vector<std::string> kit_approximations(const world::NpcKitRules& rules, bool wardens) {
    const auto steps = steps_text(rules);
    std::vector<std::string> lines;
    // Abundant Essence stands as the tree stacks it: the own Tank Buster's and AOE's Ancient_One_GetAbundantEssence_1_
    // Hit lands on the commander (`land_npc_on_self`), and `kit_choose` casts the Ultimate at its stacks.
    lines.push_back(fmt::format(
        "Approximation: Abundant Essence is fought as ST_Ancient_One fights it but for the Void Warden: a commander's "
        "own Tank Buster and AOE stack {} (0x5429e8d6c9450001, +5% damage a stack, at most 20) on it, both its "
        "Ultimates come at {} stacks and take them off, and its fight's start and its leash take 20 off by landing {} "
        "on it (the tree's STT_RemoveEffect, NumStacks 20); the Warden's Deliver and Lose Abundant Essence (H5b2) and "
        "Combat Initialization's Initial Abundant Essence (an ApplyEffect of NumStacks 0, ahead of the same state's "
        "RemoveEffect) are not built",
        rules.essence_effect, rules.ultimate_essence_stacks, rules.essence_clear_hit));
    if (!wardens) {
        lines.push_back(fmt::format(
            "Approximation: no Void Warden stands at a commander's {} health steps (H5b2): it stops, teleports and "
            "steps its phase, and the Warden phase's Ultimate is cast on its next global cooldown, as if the Warden had "
            "already fallen; that phase's AOE, Void Arc and White Noise (#45, #49, #51), which only a standing Warden "
            "reaches, are not fought (config/world-events.json harbinger_wardens is off)",
            steps));
    } else {
        for (auto& line : warden_approximations(rules)) lines.push_back(std::move(line));
    }
    lines.push_back(
        "Approximation: a commander's Teleport plays where it stands: retail moves it (SetTeleportLocation, "
        "InitialTeleportOffset 3000-4000 cm), and this server does not move a creature on a teleport");
    // ST_Ancient_One #70 (the Normal phase's AOE) and #46 (the Warden phase's): the Rotate on Direction task's Speed
    // and Duration are bound to its Speed and Duration GenerateFloats (20 -> 25, 9 -> 14.4 at Phase >= 4); its Delay
    // (5) is its own. The disabled "#6 Test" branch's 14 s at Phase >= 5 is never run.
    lines.push_back(
        "Approximation: Horror of the Pall does not sweep: retail turns the Pall 20 deg/s for 9 s after a 5 s delay, "
        "and from Phase 4 25 deg/s for 14.4 s (ST_Ancient_One #70, and #46 in the Warden phase), and here it faces its "
        "target");
    // design/ability-hits.json: Loss of Speech's and Doomed Eruption's montages fire Ancient_One_TriggerUltimateAOE_Hit
    // (key 1) and Ancient_One_RemoveAllAbundantEssence_Hit (key 2); the Tide's fires Ancient_One_GetAbundantEssence_1_
    // Hit (key 2) and names its six SummonAdd effects (keys 7-12).
    lines.push_back(
        "Approximation: Loss of Speech and Doomed Eruption strike nobody: their TriggerUltimateAOE_Hit calls the "
        "Blueprint's UltimateAOEHit (Pall 0x5429e8f1082e2519, Oracle 0x5429e8dc0ba90b4a), whose targets and blow are "
        "unknown; only their essence removal lands, on the commander");
    lines.push_back(
        "Approximation: Tide of the Siren stands none of its adds (Ancient_One_Siren_SummonAdd_01-06): this server "
        "stands no creature from an ability's effect, so the Tide lands only its Abundant Essence stack, on the Siren");
    // design/lingering-zones.json: Ancient_One_RainOfVoid_SpawnLingeringEffect_Hit stands the Ancient_One_RainOfVoid
    // zone (60 s, radius 1000 cm, a 2 s tick of Ancient_One_RainOfVoid_Hit on enemies). A creature leaves ground only
    // where one of its landings falls (the server's `leave_creature_zones`), and Rain of Void, a motion, has none.
    lines.push_back(
        "Approximation: Rain of Void leaves no ground: retail's Ancient_One_RainOfVoid_SpawnLingeringEffect_Hit stands "
        "the Ancient_One_RainOfVoid zone (Ancient_One_RainOfVoid_Damage and Ancient_One_VoidCurse on enemies, "
        "design/lingering-zones.json), and here it only plays its montage, with no landing to leave a zone at");
    // Combat Initialization's (#3) SetSpecialAbilityCooldowns sets no Cooldown and has none bound (its PropertyBindings
    // copy batch binds only Agent and TimeStamp), so it runs at the task class's default, which no export carries.
    lines.push_back(fmt::format(
        "Approximation: a commander's first special comes {} s into its fight (first_special_s): Combat "
        "Initialization's SetSpecialAbilityCooldowns sets no Cooldown and has none bound, so retail runs it at the "
        "task class's default, which no export carries (INFERRED)",
        rules.first_special_s));
    return lines;
}

std::string kit_switch_note(bool kits_on, bool tree_plans) {
    if (!kits_on) return "false: unused";
    if (!kits_fought(kits_on, tree_plans))
        return "true, but config/creature-ai.json attacks.tree_plans is false: no creature fights by a plan, so no "
               "commander fights by its kit";
    return "true: they fight by them";
}

}  // namespace aoc::abilities
