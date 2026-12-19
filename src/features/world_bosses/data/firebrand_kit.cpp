#include "features/world_bosses/data/firebrand_kit.h"

#include "abilities/ability_catalog.h"
#include "abilities/commander_kit.h"
#include "world/npc.h"

#include <algorithm>
#include <chrono>

#include <fmt/format.h>

namespace aoc::world_bosses {
namespace {

using Clock = world::NpcFight::Clock;
using Link = world::NpcDragonState::Link;
using Role = FirebrandRole;

Clock::duration seconds(double value) {
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(value));
}

// A link's step: a role below kCast, else what the tree does around a cast.
constexpr int kCast = 64;
enum Step : int {
    BreathOpener = kCast,   // #8 Breath: L or R by Breath Left, no selector (the opener)
    BreathTree,             // #164 Ground Breath ST
    BreathNoJump,           // #159 Ground Breath ST - No Jump Back
    BreathChoice,           // #167 / #161: L when Breath Left, else R
    PounceTree,             // #155 Bursting Pounce ST
    PounceNoJump,           // #152 Bursting Pounce ST - No Jump Back
    PounceOrBreath,         // after Flame Barrage (#47 #67 #90): #48 Bursting Pounce on its leverage, else #49 Ground Breath
    AirBreathOne,           // #126 Single Air Breath ST
    AirGambit,              // #132 Air Breath Gambit ST
    AirRepeat,              // #137 Repeated Air Breath
    AirEnd,                 // #144 Return to takeoff + Flame Absorption on its strategy
    AbsorbCheck,            // #150 Absorption: five flame patches within 4500 cm
    WhiteNoise,             // #183 White Noise ST
    WhiteNoiseSecond,       // #187 Second: Phase 3 and a coin
    WhiteNoiseCooldown,     // #76 #99 #116: Global Cooldown 0 at T1 >= value, else WhiteNoiseCooldown
    TailCheck,              // #179 TailSwipe
    Wait,                   // a DelayTask / STT Wait of `value` seconds
    RecordTime,             // #122: Global Cooldown Time Stamp = now
    ResetPounce,            // #53 #73 #96: Pounce Breath Leverage = 0
    ResetAoe,               // #113: AOE Leverage = 0
};

Link cast(Role role) { return {static_cast<int>(role), 0}; }
Link step(Step what, double value = 0) { return {what, value}; }

bool coin(std::mt19937& rolls) { return std::uniform_real_distribution<double>(0.0, 1.0)(rolls) < 0.5; }

/// `(Random 0.5 && leverage < 2) || leverage <= -2`: the coin the tree's L/R and Heat Wave/Stomp choices toss, which a
/// run of two one way turns (#172, #185, #48: the leverage counts the run).
bool leans(int leverage, std::mt19937& rolls) { return (coin(rolls) && leverage < 2) || leverage <= -2; }

bool has_swing(const abilities::NpcPlannedRotation& planned, size_t option) {
    return option < planned.swings.size() && planned.swings[option].has_value();
}

bool gcd_out(const world::NpcDragonState& d, Clock::time_point now) {
    // STC_FloatDifference_C: StateTreeElapsedTime - "Global Cooldown Time Stamp" >= "Global Cooldown".
    return std::chrono::duration<double>(now - d.gcd_stamp).count() >= d.gcd_s;
}

int hated_within(const FirebrandSense& sense, double cm) {
    return static_cast<int>(std::count_if(sense.hated.begin(), sense.hated.end(),
                                          [&](const HatedSpot& one) { return one.centre_cm < cm; }));
}

int owned(const FirebrandSense& sense, double range_cm, bool patches) {
    return sense.owned_zones ? (*sense.owned_zones)(range_cm, patches) : 0;
}

/// A target selector's pick: its target when `fits` holds, else the first hated character matching `fits`. Null for none.
template <typename Pred>
const HatedSpot* pick_if(const FirebrandSense& sense, Pred fits) {
    for (const auto& one : sense.hated)
        if (one.key == sense.target && fits(one)) return &one;
    for (const auto& one : sense.hated)
        if (fits(one)) return &one;
    return nullptr;
}

/// A target selector's pick: its target where it stands in the window, else the first hated character who does. Null for none.
const HatedSpot* pick(const FirebrandSense& sense, double min_cm, double max_cm) {
    return pick_if(sense, [&](const HatedSpot& one) { return one.centre_cm >= min_cm && one.centre_cm <= max_cm; });
}

void aim_at(world::NpcDragonState& d, const FirebrandSense& sense, const HatedSpot& spot) {
    d.aim = spot.key == sense.target ? std::string() : spot.key;
}

void hold(world::NpcFight& fight, Clock::time_point until) {
    fight.hold_until = until;
    fight.hold_stands = true;
}

/// Pushes `links` in front of the chain, in their order.
void then(world::NpcDragonState& d, std::initializer_list<Link> links) {
    d.chain.insert(d.chain.begin(), links.begin(), links.end());
}

/// The AOE gambit's children of Phase 3 and 4 (#42 #46 #50) and of Phase 2 (#86 #89 #93), the first that holds.
void aoe_children(world::NpcDragonState& d, const FirebrandSense& sense, const FirebrandRules& rules, std::mt19937& rolls,
                  bool late) {
    const int near = hated_within(sense, rules.point_blank_cm);
    const bool point_blank = !sense.hated.empty() &&
                             static_cast<double>(near) / static_cast<double>(sense.hated.size()) > rules.point_blank_share &&
                             (d.aoe_leverage >= 3 || (d.aoe_leverage >= 2 && coin(rolls)));
    if (point_blank) {
        d.aoe_leverage = 0;
        if (late) then(d, {cast(Role::FuryFlame), step(AirBreathOne), step(PounceNoJump)});
        else then(d, {cast(Role::FuryFlame), step(BreathTree)});
        return;
    }
    // STC_ElderDragon_Fire_FlameBarrageChance: its own zones within 4000 cm, n clamped to 8..16, true on a roll under
    // 1 - (n - 8) / 8 (bytecode, SEEN): always with fewer than nine.
    const int zones = std::clamp(owned(sense, rules.flame_patch_radius_cm, false), rules.flame_patch_min, rules.flame_patch_max);
    const double chance = 1.0 - static_cast<double>(zones - rules.flame_patch_min) /
                                    static_cast<double>(std::max(1, rules.flame_patch_max - rules.flame_patch_min));
    if (std::uniform_real_distribution<double>(0.0, 1.0)(rolls) <= chance) {
        ++d.aoe_leverage;
        then(d, {cast(Role::FlameBarrage), step(PounceOrBreath)});
        return;
    }
    ++d.aoe_leverage;
    then(d, {step(PounceTree), step(BreathNoJump), step(ResetPounce)});
}

/// The Combat state reselects (#12): the first of its phase's children that holds. False: Basic Attacks or the chase.
bool reselect(world::NpcFight& fight, const abilities::PlanContext& context, const FirebrandSense& sense,
              const FirebrandRules& rules, std::mt19937& rolls) {
    auto& d = fight.dragon;
    const auto now = context.now;
    const bool near = hated_within(sense, rules.near_cm) > 0;
    const bool gcd = gcd_out(d, now);
    const auto significant = [&] { d.gcd_s = rules.cooldown_after_significance_s; };
    const auto step_down = [&](size_t index) {
        return index < rules.phase_steps.size() && context.health_fraction < rules.phase_steps[index];
    };
    switch (d.phase) {
    case 4:
        if (d.t2 >= 3) {   // #39 Phase 4 Air Gambits, #40: Rain of Fire, five breaths
            d.t1 = d.t2 = 0;
            d.strategy = 3;
            d.air_max = 5;
            then(d, {step(AirGambit), step(RecordTime)});
            return true;
        }
        if (d.t1 >= 2 && near) {   // #41 Phase 4 AOE
            d.t1 = 0;
            ++d.t2;
            aoe_children(d, sense, rules, rolls, true);
            d.chain.push_back(step(RecordTime));
            return true;
        }
        if (near) {   // #54 Phase 4 White Noise: no Global Cooldown asked, none set
            then(d, {step(WhiteNoise)});
            return true;
        }
        return false;   // #55 MoveTo
    case 3:
        if (step_down(2)) {   // #57 Go To Phase 4: Final Phase Roar (5 stacks of Enrage on itself)
            d.phase = 4;
            d.t1 = d.t2 = 0;
            significant();
            then(d, {cast(Role::FinalRoar), step(RecordTime)});
            return true;
        }
        if (d.t2 >= 4 && gcd) {   // #59 #60: Rain of Fire, five breaths
            d.t1 = d.t2 = 0;
            significant();
            d.strategy = 3;
            d.air_max = 5;
            then(d, {step(AirGambit), step(RecordTime)});
            return true;
        }
        if (d.t1 >= 1 && near && gcd) {   // #61 Phase 3 AOE
            d.t1 = 0;
            ++d.t2;
            significant();
            aoe_children(d, sense, rules, rolls, true);
            d.chain.push_back(step(RecordTime));
            return true;
        }
        if (near && gcd) {   // #74 Phase 3 White Noise, #76
            then(d, {step(WhiteNoise), step(WhiteNoiseCooldown, 2), step(RecordTime)});
            return true;
        }
        return false;   // #75 Filler
    case 2:
        if (step_down(1)) {   // #80 Go To Phase 3, #81 #82: the Roar, then Rain of Fire and five breaths
            d.phase = 3;
            d.t1 = d.t2 = 0;
            significant();
            d.strategy = 3;
            d.air_max = 5;
            then(d, {cast(Role::PhaseRoar), step(AirGambit), step(RecordTime)});
            return true;
        }
        // #83 Phase 2 Air Gambits, entered only through #84, which asks ten of its flame patches within 4500 cm.
        if (d.t2 >= 2 && gcd && owned(sense, rules.minion_patches_range_cm, true) >= rules.minion_patches_min) {
            d.t1 = d.t2 = 0;
            significant();
            d.strategy = 2;
            d.air_max = 3;
            then(d, {step(AirGambit), step(RecordTime)});
            return true;
        }
        if (d.t1 >= 2 && near && gcd) {   // #85 Phase 2 AOE
            d.t1 = 0;
            ++d.t2;
            significant();
            aoe_children(d, sense, rules, rolls, false);
            d.chain.push_back(step(RecordTime));
            return true;
        }
        if (near && gcd) {   // #97 Phase 2 White Noise, #99
            then(d, {step(WhiteNoise), step(WhiteNoiseCooldown, 2), step(RecordTime)});
            return true;
        }
        return false;   // #98 Filler
    default:
        if (step_down(0)) {   // #103 Go To Phase 2: the Roar, Fury Flame, Ground Breath
            d.phase = 2;
            d.t1 = d.t2 = d.aoe_leverage = 0;
            significant();
            then(d, {cast(Role::PhaseRoar), cast(Role::FuryFlame), step(BreathTree), step(RecordTime)});
            return true;
        }
        if (d.t2 >= 2 && d.t1 >= d.p1_threshold && gcd) {   // #107 #108: two breaths
            d.t1 = d.t2 = 0;
            significant();
            d.strategy = 0;
            d.air_max = 2;
            then(d, {step(AirGambit), step(RecordTime)});
            return true;
        }
        if (d.t1 >= d.p1_threshold && near && gcd) {   // #109 Phase 1 AOE
            d.t1 = 0;
            significant();
            d.p1_threshold = std::uniform_int_distribution<int>(2, 3)(rolls);
            ++d.t2;
            const int zones = std::clamp(owned(sense, rules.flame_patch_radius_cm, false), rules.flame_patch_min,
                                         rules.flame_patch_max);
            const double chance = 1.0 - static_cast<double>(zones - rules.flame_patch_min) /
                                            static_cast<double>(std::max(1, rules.flame_patch_max - rules.flame_patch_min));
            if (d.aoe_leverage < 2 && std::uniform_real_distribution<double>(0.0, 1.0)(rolls) <= chance) {
                ++d.aoe_leverage;   // #110 Flame Barrage
                then(d, {cast(Role::FlameBarrage)});
            } else if (leans(d.pounce_leverage, rolls)) {
                then(d, {step(PounceTree), step(ResetAoe)});   // #111
            } else {
                then(d, {step(BreathTree), step(ResetAoe)});   // #112
            }
            d.chain.push_back(step(RecordTime));
            return true;
        }
        if (near && gcd) {   // #114 Phase 1 White Noise, #116
            then(d, {step(WhiteNoise), step(WhiteNoiseCooldown, d.p1_threshold), step(RecordTime)});
            return true;
        }
        return false;   // #115 Filler
    }
}

/// Basic Attack ST (#170): a claw within reach and 20 deg, then its wait and the Tail Swipe check; else nothing.
std::optional<size_t> basic_attack(const world::NpcCombatPlan& plan, world::NpcFight& fight,
                                   const abilities::NpcPlannedRotation& planned, const abilities::PlanContext& context,
                                   const FirebrandRules& rules, std::mt19937& rolls) {
    auto& d = fight.dragon;
    const bool facing = !context.facing_gate || context.facing_off_deg <= rules.basic_angle_deg;
    if (!facing) return std::nullopt;
    Role left, right;
    if (context.edge_cm <= rules.basic_range_cm) {
        left = Role::ClawLeft;
        right = Role::ClawRight;
    } else if (context.edge_cm <= rules.basic_far_range_cm) {
        left = Role::ClawFarLeft;
        right = Role::ClawFarRight;
    } else {
        return std::nullopt;
    }
    Role chosen;
    if (leans(d.basic_leverage, rolls)) {
        chosen = right;
        d.basic_leverage = std::max(d.basic_leverage + 1, 1);
    } else {
        chosen = left;
        d.basic_leverage = std::min(d.basic_leverage - 1, -1);
    }
    const auto option = firebrand_option(chosen);
    if (!has_swing(planned, option) || (context.usable && !(*context.usable)(plan.options[option]))) return std::nullopt;
    then(d, {step(Wait, rules.basic_wait_s), step(TailCheck)});
    d.aim.clear();
    return option;
}

}  // namespace

const char* firebrand_ability(FirebrandRole role) {
    switch (role) {
    case Role::PhaseRoar: return "Elderdragon_PhaseTransitionRoar";
    case Role::FinalRoar: return "ElderDragon_Fire_FinalPhaseRoar";
    case Role::BreathLeft: return "Elderdragon_Fire_GroundBreath_L";
    case Role::BreathRight: return "Elderdragon_Fire_GroundBreath_R";
    case Role::JumpBack: return "Elderdragon_JumpBack";
    case Role::Pounce: return "Elderdragon_Fire_BurstingPounce";
    case Role::PounceJumpBack: return "Elderdragon_Fire_BurstingPounce_JumpBack";
    case Role::FuryFlame: return "Elderdragon_Fire_FuryFlame";
    case Role::FlameBarrage: return "Elderdragon_Fire_FlameBarrage";
    case Role::HeatWave: return "Elderdragon_Fire_HeatWave";
    case Role::HeavyStomp: return "Elderdragon_Fire_HeavyStomp";
    case Role::ClawLeft: return "ElderDragon_Fire_ClawStrike_L";
    case Role::ClawRight: return "ElderDragon_Fire_ClawStrike_R";
    case Role::ClawFarLeft: return "ElderDragon_Fire_ClawStrike_RM_L";
    case Role::ClawFarRight: return "ElderDragon_Fire_ClawStrike_RM_R";
    case Role::TailLeft: return "ElderDragon_Fire_TailSwipe_L";
    case Role::TailRight: return "ElderDragon_Fire_TailSwipe_R";
    case Role::AirBreath: return "Elderdragon_Fire_AirMobileStraightBreath";
    case Role::MinionSummon: return "Elderdragon_Fire_MinionSummon";
    case Role::RainOfFire: return "Elderdragon_Fire_RainofFire";
    case Role::FlameAbsorption: return "Elderdragon_Fire_FlameAbsorption";
    case Role::Count: break;
    }
    return "?";
}

world::NpcCombatPlan firebrand_plan(const abilities::AbilityCatalog& abilities, const world::NpcCombatPlan* tree_plan) {
    world::NpcCombatPlan plan;
    plan.id = (tree_plan ? tree_plan->id : std::string("ST_ElderDragon_Fire")) + " kit Firebrand";
    if (tree_plan) {
        plan.tree = tree_plan->tree;
        plan.container = tree_plan->container;
        plan.leash = tree_plan->leash;
        plan.reset = tree_plan->reset;
    }
    plan.firebrand = true;
    world::NpcPlanChase chase;
    chase.state = "Combat/Phase 4/MoveTo";   // #55, as Basic Attack ST's #177: ArrivalDistance 50
    chase.arrival_cm = 50;
    plan.chase = chase;
    const FirebrandRules rules{};
    for (size_t role = 0; role < kFirebrandRoles; ++role) {
        const auto kind = static_cast<Role>(role);
        world::NpcPlanOption option;
        option.state = std::string("Combat/") + firebrand_ability(kind);
        option.state_index = role;
        option.ability = firebrand_ability(kind);
        if (const auto* definition = abilities.find_by_name(option.ability)) option.ability_id = definition->id;
        option.stop_movement = true;
        // ElderDragon_Fire.json sets CharMoveComp.RotationRate.Yaw = 180.0. Enable tracking during windup on
        // directional abilities while holding TailSwipe's facing so Firebrand never spins 180 deg away from rear targets.
        switch (kind) {
        case Role::ClawLeft:
        case Role::ClawRight:
            option.within_cm = rules.basic_range_cm;
            option.turn_deg_s = rules.rotation_rate_deg_s;
            break;
        case Role::ClawFarLeft:
        case Role::ClawFarRight:
            option.within_cm = rules.basic_far_range_cm;
            option.beyond_cm = rules.basic_range_cm;
            option.turn_deg_s = rules.rotation_rate_deg_s;
            break;
        case Role::BreathLeft:
        case Role::BreathRight:
            option.turn_deg_s = rules.rotation_rate_deg_s;
            option.turn_for_s = rules.breath_turn_for_s;
            break;
        case Role::HeatWave:
        case Role::HeavyStomp:
            option.turn_deg_s = rules.rotation_rate_deg_s;
            option.turn_for_s = rules.white_noise_turn_for_s;
            break;
        case Role::AirBreath:
        case Role::RainOfFire:
        case Role::JumpBack:
        case Role::PounceJumpBack:
        case Role::TailLeft:
        case Role::TailRight:
            option.turn_deg_s = 0.0;
            break;
        default:
            option.turn_deg_s = rules.rotation_rate_deg_s;
            break;
        }
        plan.options.push_back(std::move(option));
    }
    return plan;
}

FirebrandPlan build_firebrand_plan(const world::NpcCombatPlan* tree_plan, const abilities::ClassPlanInputs& inputs,
                                   const abilities::ClassPlanData& data) {
    FirebrandPlan out;
    out.plan = firebrand_plan(data.abilities, tree_plan);
    out.planned.swings.resize(out.plan.options.size());
    for (size_t role = 0; role < out.plan.options.size(); ++role) {
        const auto& option = out.plan.options[role];
        std::string why;
        std::optional<abilities::NpcSwing> swing;
        if (inputs.resolve) swing = inputs.resolve(option, why);
        if (!swing) {
            if (inputs.motion) swing = inputs.motion(option.ability);
            if (!swing) {
                auto scripted = abilities::resolve_scripted_motion(option.ability, data.attacks.default_reach(), data.abilities,
                                                                   data.timing, data.sections, data.records, data.hits);
                if (scripted.complete()) swing = std::move(scripted);
                else why += (why.empty() ? "" : "; ") + scripted.refused;
            }
            if (swing && swing->motion_only) out.motions.push_back(option.ability);
        }
        if (!swing) out.planned.unresolved.push_back(option.ability + ": " + why);
        // `ElderDragon_Fire_TailSwipe_Targeting` (`0x5429e650c9fa028e`) attaches its 350 cm sphere to skeletal bone
        // `tail_03` (`OFFSET_Bone`), which the server does not simulate in world space; evaluated at actor centre it
        // only reaches 350 * 2.25 + 22 = 809.5 cm (missing rear targets in 810..1100 cm that triggered `TailCheck`
        // while clipping the front tank). Replace the unpositioned bone sphere with the swept rear arc from
        // ST_ElderDragon_Fire #179 (`tail_within_cm = 1100`, `tail_behind_deg = 120`, rear 120 deg cone along -X).
        if (swing && (static_cast<Role>(role) == Role::TailLeft || static_cast<Role>(role) == Role::TailRight)) {
            const FirebrandRules rules{};
            constexpr double kElderDragonCapsuleRadiusCm = 250.0;
            const double raw_scale = inputs.radii_cm > world::kPlayerCapsuleRadiusCm
                                         ? (inputs.radii_cm - world::kPlayerCapsuleRadiusCm) / kElderDragonCapsuleRadiusCm
                                         : rules.default_scale;
            const double scale = raw_scale > 0.1 ? raw_scale : rules.default_scale;
            const float rear_reach = static_cast<float>(rules.tail_within_cm / scale);
            const float rear_arc_deg = static_cast<float>(2.0 * (180.0 - rules.tail_behind_deg));
            for (auto& landing : swing->landings) {
                for (auto& vol : landing.volumes) {
                    if (vol.has_volume && vol.shape == 2 && vol.offset_x == 0.0f && vol.offset_y == 0.0f) {
                        vol.shape = 4;  // SHAPE_Cone
                        vol.rotation_yaw = 180.0f;
                        vol.angle = rear_arc_deg;
                        vol.min_reach = 0.0f;
                        vol.max_reach = rear_reach;
                        vol.volume_reach = rear_reach;
                    }
                }
            }
        }
        out.planned.swings[role] = std::move(swing);
    }
    return out;
}

std::optional<size_t> firebrand_choose(const world::NpcCombatPlan& plan, const abilities::NpcPlannedRotation& planned,
                                       world::NpcFight& fight, const abilities::PlanContext& context,
                                       const FirebrandSense& sense, std::mt19937& rolls, const FirebrandRules& rules) {
    auto& d = fight.dragon;
    const auto now = context.now;
    if (fight.hold_until.time_since_epoch().count() && now < fight.hold_until) return std::nullopt;
    if (!d.begun) {
        // #3 Idle: Phase 1, T1 = T2 = 0; #4 Combat Initialization: the Global Cooldown, the threshold, Breath Left,
        // T2 = 1; #5 Combat Starter: the Roar (#6), the turn (#7), the Breath (#8), the stamp (#11).
        d = {};
        d.begun = true;
        d.t2 = 1;
        d.gcd_s = rules.initial_cooldown_s;
        d.p1_threshold = std::uniform_int_distribution<int>(2, 3)(rolls);
        d.breath_left = coin(rolls);
        then(d, {cast(Role::PhaseRoar), step(BreathOpener), step(RecordTime)});
    }
    const auto usable = [&](size_t option) {
        return has_swing(planned, option) && (!context.usable || (*context.usable)(plan.options[option]));
    };
    // Bounded: every pass either casts, waits, or takes a link off; a reselect puts at most a dozen on.
    for (int guard = 0; guard < 64; ++guard) {
        if (d.chain.empty()) {
            d.aim.clear();
            if (!reselect(fight, context, sense, rules, rolls)) {
                if (d.phase >= 4) return std::nullopt;   // #55 MoveTo: no Basic Attacks in Phase 4
                return basic_attack(plan, fight, planned, context, rules, rolls);
            }
            continue;
        }
        const Link link = d.chain.front();
        d.chain.erase(d.chain.begin());
        if (link.step < kCast) {
            const auto option = static_cast<size_t>(link.step);
            if (!usable(option)) continue;   // a UseAbility that fails completes its state
            if (link.step == static_cast<int>(Role::MinionSummon)) d.summon_owed = true;
            return option;
        }
        switch (static_cast<Step>(link.step)) {
        case BreathOpener:
        case BreathChoice:
            if (d.breath_left) {
                d.breath_left = false;   // #9 / #162: Breath Left false
                then(d, {cast(Role::BreathLeft)});
            } else {
                d.breath_left = true;    // #10 / #163
                then(d, {cast(Role::BreathRight)});
            }
            break;
        case BreathTree: {   // #164: its cone selector within 4000 cm; a jump back under 1500 cm, then the breath
            const auto* spot = pick(sense, 0, rules.breath_max_cm);
            if (!spot) break;
            aim_at(d, sense, *spot);
            d.pounce_leverage = std::min(-1, d.pounce_leverage - 1);
            if (spot->edge_cm > rules.breath_optimal_min_cm) then(d, {step(BreathChoice)});
            else then(d, {cast(Role::JumpBack), step(BreathChoice)});
            break;
        }
        case BreathNoJump: {   // #159: 700-4000 cm; pick within the optimal 1500..3000 cm edge band so a melee tank does not swallow it
            const auto* spot = pick_if(sense, [&](const HatedSpot& one) {
                return one.centre_cm >= rules.breath_min_cm && one.centre_cm <= rules.breath_max_cm &&
                       one.edge_cm > rules.breath_optimal_min_cm && one.edge_cm <= rules.breath_optimal_max_cm;
            });
            if (!spot) break;
            aim_at(d, sense, *spot);
            d.pounce_leverage = std::min(-1, d.pounce_leverage - 1);
            then(d, {step(BreathChoice)});
            break;
        }
        case PounceTree: {   // #155: its circle selector within 3300 cm; beyond 1800 the pounce, else the jump-back pounce
            const auto* spot = pick(sense, 0, rules.pounce_max_cm);
            if (!spot) break;
            aim_at(d, sense, *spot);
            d.pounce_leverage = std::max(1, d.pounce_leverage + 1);
            then(d, {cast(spot->edge_cm > rules.pounce_min_cm ? Role::Pounce : Role::PounceJumpBack)});
            break;
        }
        case PounceNoJump: {   // #152: 1800-3300 cm, the pounce beyond 1800
            const auto* spot = pick(sense, rules.pounce_min_cm, rules.pounce_max_cm);
            if (!spot) break;
            aim_at(d, sense, *spot);
            d.pounce_leverage = std::max(1, d.pounce_leverage + 1);
            if (spot->edge_cm > rules.pounce_min_cm) then(d, {cast(Role::Pounce)});
            break;
        }
        case PounceOrBreath:   // #48: (a coin and Pounce Breath Leverage < 2) or <= -2; else #49
            then(d, {step(leans(d.pounce_leverage, rolls) ? PounceTree : BreathTree)});
            break;
        case AirBreathOne: {   // #126: its line selector, then the breath (stays where it lands; swing.frees_at covers Release)
            const auto* spot = pick(sense, 0, rules.air_breath_reach_cm);
            if (!spot) break;
            aim_at(d, sense, *spot);
            then(d, {cast(Role::AirBreath)});
            break;
        }
        case AirGambit:   // #132: counts 0; #133 Flame Minions (strategy 2); #135 Rain of Fire (3); #137
            d.air_count = 0;
            d.has_takeoff = false;
            if (d.strategy == 2) then(d, {cast(Role::MinionSummon), step(AirRepeat)});
            else if (d.strategy == 3) then(d, {cast(Role::RainOfFire), step(AirRepeat)});
            else then(d, {step(AirRepeat)});
            break;
        case AirRepeat: {   // #137: Air Breath Count + 1, a breath (#138-#142), #143's wait; again under the max
            ++d.air_count;
            const auto* spot = pick(sense, 0, rules.air_breath_reach_cm);
            if (spot) aim_at(d, sense, *spot);
            const Link after = d.air_count < d.air_max ? step(AirRepeat) : step(AirEnd);
            if (spot)
                then(d, {cast(Role::AirBreath), step(Wait, rules.air_post_wait_s), after});
            else
                then(d, {step(Wait, rules.air_post_wait_s), after});
            break;
        }
        case AirEnd:   // #144: return to saved takeoff coordinates (#146), then strategy 2 or 3 waits (#149) and checks #150
            d.return_to_takeoff_owed = true;
            if (d.strategy == 2 || d.strategy == 3) then(d, {step(Wait, rules.absorb_delay_s), step(AbsorbCheck)});
            break;
        case AbsorbCheck:
            if (owned(sense, rules.absorb_patches_range_cm, true) >= rules.absorb_patches_min)
                then(d, {cast(Role::FlameAbsorption)});
            break;
        case WhiteNoise: {   // #183: T1 + 1; #184 First: Heat Wave on its leverage, else Heavy Stomp; #187 Second
            ++d.t1;
            const bool heat = leans(d.white_noise_leverage, rolls);
            d.white_noise_leverage = heat ? std::max(d.white_noise_leverage + 1, 1) : std::min(d.white_noise_leverage - 1, -1);
            then(d, {cast(heat ? Role::HeatWave : Role::HeavyStomp), step(WhiteNoiseSecond)});
            break;
        }
        case WhiteNoiseSecond:
            if (d.phase == 3 && coin(rolls)) {
                const bool heat = leans(d.white_noise_leverage, rolls);
                d.white_noise_leverage =
                    heat ? std::max(d.white_noise_leverage + 1, 1) : std::min(d.white_noise_leverage - 1, -1);
                then(d, {cast(heat ? Role::HeatWave : Role::HeavyStomp)});
            }
            break;
        case WhiteNoiseCooldown:   // #77 No Cooldown at T1 >= its threshold, else #78 WhiteNoiseCooldown
            d.gcd_s = d.t1 >= static_cast<int>(link.value) ? 0.0 : rules.white_noise_cooldown_s;
            break;
        case TailCheck: {   // #179: the cooldown, two it hates within 1100 cm behind it (> 120 deg), a coin
            const bool ready = !d.tail_ready.time_since_epoch().count() || now >= d.tail_ready;
            const int behind = static_cast<int>(std::count_if(sense.hated.begin(), sense.hated.end(), [&](const HatedSpot& one) {
                return one.centre_cm < rules.tail_within_cm && one.off_deg > rules.tail_behind_deg;
            }));
            if (ready && behind >= rules.tail_behind_count && coin(rolls)) {
                d.tail_ready = now + seconds(rules.tail_cooldown_s);
                then(d, {cast(coin(rolls) ? Role::TailRight : Role::TailLeft)});
            }
            break;
        }
        case Wait:
            hold(fight, now + seconds(link.value));
            return std::nullopt;
        case RecordTime:
            d.gcd_stamp = now;
            break;
        case ResetPounce:
            d.pounce_leverage = 0;
            break;
        case ResetAoe:
            d.aoe_leverage = 0;
            break;
        }
    }
    return std::nullopt;
}

std::vector<uint64_t> FirebrandKit::preload_hit_records() {
    return {
        0x5429e650cf40054aULL,  // ElderDragon_Fire_FlameBarrage_FXPDisplay_Hit (NS_FlameBarrage + LivingBomb chain)
    };
}

std::string describe_firebrand(const world::NpcDragonState& dragon, world::NpcFight::Clock::time_point now) {
    const double left = std::max(0.0, dragon.gcd_s - std::chrono::duration<double>(now - dragon.gcd_stamp).count());
    return fmt::format("Phase {}, T1 {}, T2 {}, global cooldown {:.1f} s, {} step(s) owed", dragon.phase, dragon.t1, dragon.t2,
                       left, dragon.chain.size());
}

}  // namespace aoc::world_bosses
