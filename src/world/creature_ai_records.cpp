// Reads design/creature-ai-records.json; the header says what it holds.
#include "world/creature_ai_records.h"

#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace aoc::world {
namespace {

using Json = nlohmann::json;

struct Bad : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void require(bool ok, const std::string& what) {
    if (!ok) throw Bad(what);
}

/// A number field in [low, high]; nullopt when it is absent or null.
std::optional<double> number(const Json& object, const char* key, double low, double high) {
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return std::nullopt;
    require(it->is_number(), std::string(key) + " is not a number");
    const double value = it->get<double>();
    require(std::isfinite(value) && value >= low && value <= high, std::string(key) + " is out of range");
    return value;
}

double number_or(const Json& object, const char* key, double low, double high, double fallback) {
    return number(object, key, low, high).value_or(fallback);
}

bool flag(const Json& object, const char* key, bool fallback) {
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return fallback;
    require(it->is_boolean(), std::string(key) + " is not a bool");
    return it->get<bool>();
}

std::string text(const Json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return {};
    require(it->is_string(), std::string(key) + " is not a string");
    return it->get<std::string>();
}

std::vector<std::string> texts(const Json& object, const char* key) {
    std::vector<std::string> out;
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return out;
    require(it->is_array(), std::string(key) + " is not an array");
    for (const auto& item : *it) {
        require(item.is_string(), std::string(key) + " holds a non-string");
        out.push_back(item.get<std::string>());
    }
    return out;
}

constexpr double kCm = 1'000'000;   // no distance in a tree comes near 10 km
constexpr double kSeconds = 3600;

/// A 0x-prefixed 64-bit id, or zero for one that is absent or null.
uint64_t hex_id(const Json& object, const char* key) {
    const auto id = text(object, key);
    if (id.empty()) return 0;
    require(id.size() > 2 && id.rfind("0x", 0) == 0 && id.size() <= 18 &&
            id.find_first_not_of("0123456789abcdefABCDEF", 2) == std::string::npos,
            std::string("bad ") + key + " " + id);
    return std::stoull(id.substr(2), nullptr, 16);
}

/// A rolled value's branches (`min_combat_roll.branches`, an arm's `roll`):
/// each a chance in [0, 1] and a range in seconds, the chances adding up to
/// one.
std::vector<NpcPlanRollBranch> read_branches(const Json& branches, const std::string& what) {
    require(branches.is_array() && !branches.empty(), what + " without branches");
    std::vector<NpcPlanRollBranch> out;
    double total = 0;
    for (const auto& item : branches) {
        require(item.is_object(), what + "'s branch is not an object");
        NpcPlanRollBranch branch;
        branch.p = number_or(item, "p", 0, 1, 0);
        branch.low = number_or(item, "low", 0, kSeconds, 0);
        branch.high = number_or(item, "high", 0, kSeconds, 0);
        require(branch.high >= branch.low, what + "'s branch whose high is under its low");
        total += branch.p;
        out.push_back(branch);
    }
    require(std::abs(total - 1.0) < 1e-6, what + " whose chances do not add up to one");
    return out;
}

using CurveMap = std::map<std::string, std::vector<stats::RichKey>>;

/// The gates and arms of an option -- or of a drop's `partial`, which holds
/// only those.
void read_gates(const Json& o, NpcPlanOption& option, const CurveMap& curves) {
    option.within_cm = number(o, "within_cm", 0, kCm);
    option.beyond_cm = number(o, "beyond_cm", 0, kCm);
    option.angle_deg = number(o, "angle_deg", 0, 360);
    option.angle_beyond_deg = number(o, "angle_beyond_deg", 0, 360);
    option.min_combat_s = number(o, "min_combat_s", 0, kSeconds);
    option.min_tree_s = number(o, "min_tree_s", 0, kSeconds);
    option.min_phase_s = number(o, "min_phase_s", 0, kSeconds);
    option.random = number(o, "random", 0, 1);
    if (const auto health = o.find("health"); health != o.end() && !health->is_null()) {
        require(health->is_object(), "health is not an object");
        NpcPlanHealthGate gate;
        gate.threshold = number_or(*health, "threshold", 0, 1, 0);
        gate.inverse = flag(*health, "inverse", false);
        const auto of = text(*health, "of");
        require(of == "self" || of == "target", "health of " + of);
        gate.of_target = of == "target";
        option.health = gate;
    }
    if (const auto mhc = o.find("missing_health_chance"); mhc != o.end() && !mhc->is_null()) {
        require(mhc->is_object(), "missing_health_chance is not an object");
        NpcPlanMissingHealthChance gate;
        gate.curve = text(*mhc, "curve");
        require(!gate.curve.empty(), "missing_health_chance without curve");
        const auto found = curves.find(gate.curve);
        require(found != curves.end() && !found->second.empty(),
                "missing_health_chance references missing curve \"" + gate.curve + "\"");
        gate.keys = found->second;
        gate.max_chance_threshold = number_or(*mhc, "max_chance_threshold", 0, 10, 0.2);
        const auto of = text(*mhc, "of");
        require(of == "self" || of == "target", "missing_health_chance of " + of);
        gate.of_target = of == "target";
        option.missing_health_chance = std::move(gate);
    }
    option.line_of_sight = flag(o, "line_of_sight", false);
    option.los_inverse = flag(o, "los_inverse", false);
    option.los_world_static_only = flag(o, "los_world_static_only", false);
    option.turn_deg_s = number(o, "turn_deg_s", 0, 100000);
    option.turn_for_s = number(o, "turn_for_s", 0, kSeconds);
    option.hold_s = number(o, "hold_s", 0, kSeconds);
    option.hold_stands = flag(o, "hold_stands", false);
    option.cooldown_checks = texts(o, "cooldown_checks");
    if (const auto arms = o.find("arms"); arms != o.end() && !arms->is_null()) {
        require(arms->is_array(), "arms is not an array");
        for (const auto& arm : *arms) {
            require(arm.is_object(), "an arm is not an object");
            NpcPlanArm entry{text(arm, "task"), number_or(arm, "seconds", 0, kSeconds, 0)};
            require(!entry.task.empty() && entry.seconds > 0, "an arm without a task or seconds");
            // A cooldown rolled each time its state is entered (W9, W7):
            // `seconds` is its mean, and stands where the switch is off.
            if (const auto roll = arm.find("roll"); roll != arm.end() && !roll->is_null())
                entry.roll = read_branches(*roll, "an arm's roll");
            option.arms.push_back(std::move(entry));
        }
    }
    if (const auto roll = o.find("min_combat_roll"); roll != o.end() && !roll->is_null()) {
        require(roll->is_object(), "min_combat_roll is not an object");
        NpcPlanRoll read;
        read.key = text(*roll, "key");
        require(!read.key.empty(), "a roll without a key");
        const auto branches = roll->find("branches");
        require(branches != roll->end(), "a roll without branches");
        read.branches = read_branches(*branches, "a roll");
        option.min_combat_roll = std::move(read);
    }
    if (const auto effects = o.find("effects"); effects != o.end() && !effects->is_null()) {
        require(effects->is_array(), "effects is not an array");
        for (const auto& item : *effects) {
            require(item.is_object(), "an effect gate is not an object");
            NpcPlanEffectGate gate;
            gate.effect_id = hex_id(item, "effect_id");
            gate.effect = text(item, "effect");
            require(gate.effect_id != 0 || !gate.effect.empty(), "an effect gate naming no effect");
            const auto of = text(item, "of");
            require(of == "self" || of == "target", "an effect gate of " + of);
            gate.of_target = of == "target";
            gate.present = flag(item, "present", true);
            gate.remaining_below_s = number(item, "remaining_below_s", 0, kSeconds);
            const auto count_op = text(item, "count_op");
            if (!count_op.empty()) {
                if (count_op == "eq") gate.count_op = NpcPlanEffectGate::CountOp::Eq;
                else if (count_op == "neq") gate.count_op = NpcPlanEffectGate::CountOp::Neq;
                else if (count_op == "lt") gate.count_op = NpcPlanEffectGate::CountOp::Lt;
                else if (count_op == "lte") gate.count_op = NpcPlanEffectGate::CountOp::Lte;
                else if (count_op == "gt") gate.count_op = NpcPlanEffectGate::CountOp::Gt;
                else if (count_op == "gte") gate.count_op = NpcPlanEffectGate::CountOp::Gte;
                else require(false, "an effect gate with unknown count_op \"" + count_op + "\"");
                gate.count = static_cast<int>(number_or(item, "count", 0, 100000, 0));
            }
            option.effects.push_back(std::move(gate));
        }
    }
    if (const auto rank = o.find("elite_rank"); rank != o.end() && !rank->is_null()) {
        require(rank->is_object(), "elite_rank is not an object");
        NpcPlanEliteRankGate gate;
        gate.threshold = static_cast<int>(number_or(*rank, "threshold", -100, 100, 0));
        gate.gte = flag(*rank, "gte", true);
        option.elite_rank = gate;
    }
    if (const auto season = o.find("season"); season != o.end() && !season->is_null()) {
        require(season->is_object(), "season is not an object");
        const auto name = text(*season, "season");
        const auto parsed = parse_season(name);
        require(parsed.has_value(), "a season gate naming \"" + name + "\", which is no ESeason");
        option.season = NpcPlanSeasonGate{*parsed, flag(*season, "is", true)};
    }
    if (const auto flags = o.find("flags"); flags != o.end() && !flags->is_null()) {
        require(flags->is_array(), "flags is not an array");
        for (const auto& item : *flags) {
            require(item.is_object(), "a flag gate is not an object");
            NpcPlanFlagGate gate;
            gate.name = text(item, "name");
            require(!gate.name.empty(), "a flag gate naming no flag");
            const auto op = text(item, "op");
            if (op == "eq") gate.op = NpcPlanFlagGate::Op::Eq;
            else if (op == "neq") gate.op = NpcPlanFlagGate::Op::Neq;
            else if (op == "lt") gate.op = NpcPlanFlagGate::Op::Lt;
            else if (op == "lte") gate.op = NpcPlanFlagGate::Op::Lte;
            else if (op == "gt") gate.op = NpcPlanFlagGate::Op::Gt;
            else if (op == "gte") gate.op = NpcPlanFlagGate::Op::Gte;
            else require(false, "a flag gate with op \"" + op + "\"");
            gate.value = static_cast<int>(number_or(item, "value", -1e6, 1e6, 0));
            option.flags.push_back(std::move(gate));
        }
    }
    if (const auto adds = number(o, "adds_at_most", 0, 1000)) option.adds_at_most = static_cast<int>(*adds);
    if (const auto near = o.find("hated_near"); near != o.end() && !near->is_null()) {
        require(near->is_object(), "hated_near is not an object");
        option.hated_near = NpcPlanHatedNear{number_or(*near, "within_cm", 0, kCm, 0),
                                             static_cast<int>(number_or(*near, "at_least", 1, 1000, 1))};
    }
}

/// A plan's or an option's self effects (W42): `{apply|remove, effect, stacks}`.
std::vector<NpcPlanSelfEffect> read_self_effects(const Json& object, const char* key) {
    std::vector<NpcPlanSelfEffect> out;
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return out;
    require(it->is_array(), std::string(key) + " is not an array");
    for (const auto& item : *it) {
        require(item.is_object(), std::string(key) + " holds a non-object");
        NpcPlanSelfEffect one;
        one.remove = item.contains("remove");
        one.effect_id = hex_id(item, one.remove ? "remove" : "apply");
        require(one.effect_id != 0, std::string(key) + " names no effect");
        one.effect = text(item, "effect");
        one.stacks = static_cast<int>(number_or(item, "stacks", 1, 999, 1));
        out.push_back(std::move(one));
    }
    return out;
}

NpcPlanOption read_option(const Json& o, const CurveMap& curves) {
    require(o.is_object(), "an option is not an object");
    NpcPlanOption option;
    option.state = text(o, "state");
    option.state_index = static_cast<size_t>(number_or(o, "state_index", 0, 1e6, 0));
    option.action = flag(o, "action", false);
    option.ability_id = hex_id(o, "ability_id");
    require(option.ability_id != 0 || option.action, "ability_id is zero or absent");
    option.wait_s = number(o, "wait_s", 0, kSeconds);
    if (const auto sets = o.find("sets"); sets != o.end() && !sets->is_null()) {
        require(sets->is_array(), "sets is not an array");
        for (const auto& item : *sets) {
            require(item.is_object(), "a flag write is not an object");
            NpcPlanFlagSet set;
            set.name = text(item, "name");
            require(!set.name.empty(), "a flag write naming no flag");
            set.add = item.contains("add");
            set.value = static_cast<int>(number_or(item, set.add ? "add" : "value", -1e6, 1e6, 0));
            option.sets.push_back(std::move(set));
        }
    }
    if (const auto aim = o.find("aim"); aim != o.end() && !aim->is_null()) {
        require(aim->is_object(), "aim is not an object");
        NpcPlanAim read;
        read.within_cm = number(*aim, "within_cm", 0, kCm);
        read.without_effect = hex_id(*aim, "without_effect");
        read.distance_scale_cm = number(*aim, "distance_scale_cm", 1e-3, kCm);
        read.most_hated_score = number_or(*aim, "most_hated_score", 0, 1000, 1.0);
        read.prefer_beyond_cm = number(*aim, "prefer_beyond_cm", 0, kCm);
        read.prefer_within_cm = number(*aim, "prefer_within_cm", 0, kCm);
        read.random_score = flag(*aim, "random_score", false);
        read.fixate = flag(*aim, "fixate", false);
        option.aim = read;
    }
    option.ability = text(o, "ability");
    const auto target = text(o, "target");
    require(target == "primary" || target == "self", "target is " + target);
    option.at_self = target == "self";
    read_gates(o, option, curves);
    option.self_effects = read_self_effects(o, "self_effects");
    if (const auto post = o.find("post_effect"); post != o.end() && !post->is_null()) {
        require(post->is_object(), "post_effect is not an object");
        NpcPlanPostEffect pe;
        pe.when_effect_id = hex_id(*post, "when_effect_id");
        pe.when_effect = text(*post, "when_effect");
        pe.apply_effect_id = hex_id(*post, "apply_effect_id");
        require(pe.apply_effect_id != 0, "post_effect apply_effect_id is zero or absent");
        pe.apply_effect = text(*post, "apply_effect");
        pe.npc_death = flag(*post, "npc_death", false);
        option.post_effect = std::move(pe);
    }
    if (const auto fails = o.find("fails_if_interrupted"); fails != o.end() && !fails->is_null()) {
        require(fails->is_object(), "fails_if_interrupted is not an object");
        option.succeed_if_interrupted = false;
        option.failure_arm = {text(*fails, "task"), number_or(*fails, "seconds", 0, kSeconds, 0)};
    }
    option.stop_movement = flag(o, "stop_movement", false);
    if (const auto follow = o.find("follow_ups"); follow != o.end() && !follow->is_null()) {
        require(follow->is_array(), "follow_ups is not an array");
        for (const auto& item : *follow) {
            require(item.is_object() && item.contains("option") && item.at("option").is_number_unsigned(),
                    "a follow-up without an option");
            NpcPlanFollowUp up;
            up.option = item.at("option").get<size_t>();
            up.p = number_or(item, "p", 0, 1, 1.0);
            require(up.p > 0, "a follow-up that never happens");
            up.transition = static_cast<int>(number_or(item, "transition", 0, 64, 0));
            up.keeps_turn = flag(item, "keeps_turn", false);
            option.follow_ups.push_back(up);
        }
    }
    const auto via = text(o, "via");
    if (via == "child") option.via = NpcPlanOption::Via::Child;
    else if (via == "follow_up") option.via = NpcPlanOption::Via::FollowUp;
    else if (via == "sequence") option.via = NpcPlanOption::Via::Sequence;
    else require(false, "via is " + via);
    return option;
}

NpcAlertTest read_alert_test(const Json& t) {
    using K = NpcAlertTest::Kind;
    NpcAlertTest test;
    if (t.is_boolean()) {
        test.kind = t.get<bool>() ? K::True : K::False;
        return test;
    }
    require(t.is_object(), "an alert condition is not an object");
    for (const char* both : {"all", "any"})
        if (const auto list = t.find(both); list != t.end()) {
            require(list->is_array(), "an alert all/any is not an array");
            test.kind = std::string(both) == "all" ? K::All : K::Any;
            for (const auto& one : *list) test.of.push_back(read_alert_test(one));
            return test;
        }
    require(!t.contains("unsupported"), "an unsupported alert condition");
    const auto kind = text(t, "kind");
    test.inverse = flag(t, "inverse", false);
    const auto radius = [&] {
        const auto sense = text(t, "radius");
        require(sense.empty() || sense == "HearingRadius" || sense == "SightRadius", "alert radius " + sense);
        test.sense = sense == "HearingRadius" ? 1 : sense == "SightRadius" ? 2 : 0;
        test.value = number_or(t, "cm", 0, 1e9, 0);
    };
    if (kind == "health_below") {
        test.kind = K::HealthBelow;
        test.of_target = text(t, "of") == "target";
        test.value = number_or(t, "threshold", 0, 100, 1);
    } else if (kind == "within_centre") {
        test.kind = K::WithinCentre;
        radius();
    } else if (kind == "within") {
        test.kind = K::WithinEdge;
        radius();
    } else if (kind == "angle") {
        test.kind = K::Angle;
        test.value = number_or(t, "deg", 0, 360, 180);
    } else if (kind == "cooldown") {
        test.kind = K::Cooldown;
        test.identifier = text(t, "identifier");
    } else if (kind == "random") {
        test.kind = K::Random;
        test.value = number_or(t, "p", 0, 1, 1);
    } else if (kind == "elapsed_at_least") {
        test.kind = K::ElapsedAtLeast;
        test.state = static_cast<size_t>(number_or(t, "state", 0, 1e6, 0));
        test.value = number_or(t, "s", 0, 1e6, 0);
    } else if (kind == "dead") {
        test.kind = K::Dead;
        test.of_target = text(t, "of") == "target";
        test.inverse = !flag(t, "is", true);
    } else if (kind == "no_target") {
        test.kind = K::NoTarget;
    } else {
        require(false, "alert condition " + kind);
    }
    return test;
}

NpcAlertTask read_alert_task(const Json& t) {
    using K = NpcAlertTask::Kind;
    require(t.is_object(), "an alert task is not an object");
    NpcAlertTask task;
    const auto kind = text(t, "kind");
    task.completes = flag(t, "completes", true);
    if (const auto arms = t.find("arms"); arms != t.end() && arms->is_object()) {
        task.arms = text(*arms, "identifier");
        task.arms_s = number_or(*arms, "s", 0, 1e6, 0);
    }
    if (kind == "wait") {
        task.kind = K::Wait;
        task.s = number_or(t, "s", 0, 1e6, 0);
        task.spread_s = number_or(t, "spread_s", 0, 1e6, 0);
        task.forever = flag(t, "forever", false);
    } else if (kind == "rotate") {
        task.kind = K::Rotate;
        task.deg_s = number_or(t, "deg_s", 0, 1e6, 360);
        task.s = number_or(t, "s", -1, 1e6, -1);
    } else if (kind == "use_ability") {
        task.kind = K::UseAbility;
        task.ability = text(t, "ability");
        task.ability_id = hex_id(t, "ability_id");
        require(task.ability_id != 0, "an alert ability with no id");
        task.stop_movement = flag(t, "stop_movement", false);
    } else if (kind == "arm") {
        task.kind = K::Arm;
    } else if (kind == "move_to_target") {
        task.kind = K::MoveToTarget;
        task.speed = number_or(t, "speed", 0, 10, 1);
        task.cm = number_or(t, "arrival_cm", 0, 1e6, 0);
    } else if (kind == "backpedal") {
        task.kind = K::Backpedal;
        task.speed = number_or(t, "speed", 0, 10, 1);
        task.cm = number_or(t, "until_cm", 0, 1e6, 0);
    } else if (kind == "orbit") {
        task.kind = K::Orbit;
        task.speed = number_or(t, "speed", 0, 10, 1);
        task.s = number_or(t, "s", -1, 1e6, -1);
        task.cm = number_or(t, "cm", 0, 1e6, 0);
        task.tolerance_cm = number_or(t, "tolerance_cm", 0, 1e6, 0);
        task.adjust_deg = number_or(t, "adjust_deg", 0, 180, 0);
        if (const auto c = t.find("clockwise"); c != t.end() && c->is_boolean()) task.clockwise = c->get<bool>();
    } else if (kind == "stop") {
        task.kind = K::Stop;
    } else if (kind == "clear_threat") {
        task.kind = K::ClearThreat;
    } else if (kind == "idle_reset") {
        task.kind = K::IdleReset;
    } else if (kind == "behaviour_state") {
        task.kind = K::BehaviourState;
        task.behaviour = text(t, "state");
    } else if (kind == "anim_value" || kind == "release_held" || kind == "interrupt_on_cc" || kind == "boss_music") {
        task.kind = K::Quiet;   // the client's own animation, a held ability's release, a CC hook, or boss music: nothing to run here
    } else {
        require(false, "alert task " + kind);
    }
    return task;
}

/// A plan's `alerted` (W34). Throws `Bad` on anything it does not read; the caller leaves the alert out.
NpcAlertProgram read_alert(const Json& a) {
    require(a.is_object(), "alerted is not an object");
    NpcAlertProgram program;
    program.state = text(a, "state");
    program.runnable = flag(a, "runnable", false);
    if (const auto why = a.find("why"); why != a.end() && why->is_array())
        for (const auto& one : *why)
            if (one.is_string()) program.why.push_back(one.get<std::string>());
    if (!program.runnable) return program;
    const auto states = a.find("states");
    require(states != a.end() && states->is_array() && !states->empty(), "alerted has no states");
    static const std::map<std::string, int> priorities{{"None", 0}, {"Low", 1}, {"Normal", 2}, {"Medium", 3},
                                                       {"High", 4}, {"Critical", 5}};
    static const std::map<std::string, NpcAlertTransition::Trigger> triggers{
        {"tick", NpcAlertTransition::Trigger::Tick}, {"completed", NpcAlertTransition::Trigger::Completed},
        {"succeeded", NpcAlertTransition::Trigger::Succeeded}, {"failed", NpcAlertTransition::Trigger::Failed}};
    static const std::map<std::string, NpcAlertExit> exits{{"combat", NpcAlertExit::Combat},
                                                           {"idle", NpcAlertExit::Idle},
                                                           {"leash", NpcAlertExit::Leash},
                                                           {"dead", NpcAlertExit::Dead}};
    for (const auto& s : *states) {
        require(s.is_object(), "an alert state is not an object");
        NpcAlertState state;
        state.name = text(s, "state");
        if (const auto parent = s.find("parent"); parent != s.end() && !parent->is_null())
            state.parent = static_cast<size_t>(parent->get<int64_t>());
        if (const auto children = s.find("children"); children != s.end() && children->is_array())
            for (const auto& child : *children) state.children.push_back(static_cast<size_t>(child.get<int64_t>()));
        state.enter = read_alert_test(s.contains("enter") ? s.at("enter") : Json(true));
        if (const auto tasks = s.find("tasks"); tasks != s.end() && tasks->is_array())
            for (const auto& task : *tasks) state.tasks.push_back(read_alert_task(task));
        if (const auto transitions = s.find("transitions"); transitions != s.end() && transitions->is_array())
            for (const auto& tr : *transitions) {
                NpcAlertTransition transition;
                const auto trigger = triggers.find(text(tr, "trigger"));
                require(trigger != triggers.end(), "an alert trigger");
                transition.trigger = trigger->second;
                const auto priority = priorities.find(text(tr, "priority"));
                transition.priority = priority == priorities.end() ? 0 : priority->second;
                require(number_or(tr, "delay_s", 0, 1e6, 0) == 0, "a delayed alert transition");
                transition.when = read_alert_test(tr.contains("when") ? tr.at("when") : Json(true));
                if (const auto to = tr.find("to"); to != tr.end() && !to->is_null())
                    transition.to = static_cast<size_t>(to->get<int64_t>());
                else {
                    const auto exit = exits.find(text(tr, "exit"));
                    require(exit != exits.end(), "an alert exit");
                    transition.exit = exit->second;
                }
                state.transitions.push_back(std::move(transition));
            }
        program.states.push_back(std::move(state));
    }
    // Every index names a state, a parent comes before its children, and an elapsed clock is a state's.
    const auto n = program.states.size();
    std::function<void(const NpcAlertTest&)> check = [&](const NpcAlertTest& test) {
        require(test.kind != NpcAlertTest::Kind::ElapsedAtLeast || test.state < n, "an alert clock out of range");
        for (const auto& one : test.of) check(one);
    };
    for (size_t i = 0; i < n; ++i) {
        const auto& state = program.states[i];
        require(i == 0 ? !state.parent : (state.parent && *state.parent < i), "an alert state's parent");
        for (const auto child : state.children) require(child > i && child < n, "an alert state's child");
        check(state.enter);
        for (const auto& transition : state.transitions) {
            require(!transition.to || *transition.to < n, "an alert transition out of range");
            check(transition.when);
        }
    }
    return program;
}

NpcCombatPlan read_plan(const std::string& id, const Json& p, const CurveMap& curves) {
    require(p.is_object(), "not an object");
    NpcCombatPlan plan;
    plan.id = id;
    plan.tree = text(p, "tree");
    plan.container = text(p, "container");
    const auto read_chase = [](const Json& chase) {
        require(chase.is_object(), "chase is not an object");
        NpcPlanChase c;
        c.state = text(chase, "state");
        c.arrival_cm = number_or(chase, "arrival_cm", 0, kCm, 0);
        c.speed_multiplier = number_or(chase, "speed_multiplier", 0, 10, 1.0);
        c.check_los_at_arrival = flag(chase, "check_los_at_arrival", true);
        c.min_distance_if_no_los_cm = number_or(chase, "min_distance_if_no_los_cm", 0, kCm, 0);
        return c;
    };
    if (const auto chase = p.find("chase"); chase != p.end() && !chase->is_null()) plan.chase = read_chase(*chase);
    // W39: its phases, and an option's (or a drop's) phase by name.
    if (const auto phases = p.find("phases"); phases != p.end() && !phases->is_null()) {
        require(phases->is_array(), "phases is not an array");
        for (const auto& item : *phases) {
            require(item.is_object(), "a phase is not an object");
            NpcPlanPhase phase{text(item, "name"), text(item, "state"), std::nullopt};
            require(!phase.name.empty(), "a phase without a name");
            if (const auto chase = item.find("chase"); chase != item.end() && !chase->is_null())
                phase.chase = read_chase(*chase);
            plan.phases.push_back(std::move(phase));
        }
    }
    const auto phase_index = [&plan](const std::string& name) {
        for (size_t i = 0; i < plan.phases.size(); ++i)
            if (plan.phases[i].name == name) return i;
        require(false, "no phase named \"" + name + "\"");
        return size_t{0};
    };
    const auto read_phase = [&](const Json& o, NpcPlanOption& option) {
        if (const auto name = text(o, "phase"); !name.empty()) option.phase = phase_index(name);
        if (const auto name = text(o, "enters_phase"); !name.empty()) option.enters_phase = phase_index(name);
    };
    if (const auto leash = p.find("leash"); leash != p.end() && !leash->is_null()) {
        require(leash->is_object(), "leash is not an object");
        NpcPlanLeash l;
        l.state = text(*leash, "state");
        l.delay_s = number_or(*leash, "delay_s", 0, 60, 0.1);
        l.walk_speed_modifier = number_or(*leash, "walk_speed_modifier", 0, 10, 1.0);
        l.arrival_cm = number_or(*leash, "arrival_cm", 0, 10000, 25);
        const auto location = text(*leash, "location");
        require(location.empty() || location == "CombatStart" || location == "SpawnLocation",
                "leash location " + location);
        l.spawn_location = location == "SpawnLocation";
        l.gates = texts(*leash, "gates");
        plan.leash = l;
    }
    if (const auto reset = p.find("reset"); reset != p.end() && !reset->is_null()) {
        require(reset->is_object(), "reset is not an object");
        plan.reset = NpcPlanReset{flag(*reset, "full_health", true), flag(*reset, "clear_hate", true)};
    }
    plan.spawn_effects = read_self_effects(p, "spawn_effects");
    plan.leash_effects = read_self_effects(p, "leash_effects");
    if (const auto options = p.find("options"); options != p.end() && !options->is_null()) {
        require(options->is_array(), "options is not an array");
        for (const auto& option : *options) {
            plan.options.push_back(read_option(option, curves));
            read_phase(option, plan.options.back());
        }
    }
    if (const auto stands = p.find("stands"); stands != p.end() && !stands->is_null()) {
        require(stands->is_array(), "stands is not an array");
        for (const auto& item : *stands) {
            require(item.is_object(), "a stand is not an object");
            NpcPlanStand stand;
            stand.state = text(item, "state");
            stand.after_option = static_cast<size_t>(number_or(item, "after_option", 0, 1e6, 0));
            stand.wait_s = number_or(item, "wait_s", 0, kSeconds, 0);
            read_gates(item, stand.gates, curves);
            require(stand.after_option <= plan.options.size(), "a stand after more options than the plan has");
            require(stand.wait_s > 0, "a stand without a wait");
            require(plan.stands.empty() || plan.stands.back().after_option <= stand.after_option,
                    "stands out of selection order");
            plan.stands.push_back(std::move(stand));
        }
    }
    // A follow-up names an option the tree only ever enters by that
    // transition, and nothing else.
    for (const auto& option : plan.options)
        for (const auto& up : option.follow_ups)
            require(up.option < plan.options.size() &&
                    plan.options[up.option].via == NpcPlanOption::Via::FollowUp,
                    "a follow-up names no follow-up option");
    // A follow-up of the same ability plays its next step (docs/open-defects.md,
    // "A follow-up of the same ability plays step 0"). A state entered again
    // (the AshenHaunt knight's CuttingStrikeSingle follows itself) is the same
    // place in the chain, not the next. Relaxed until nothing moves; a step
    // never reaches the option count, so any other cycle ends too.
    for (bool moved = true; moved;) {
        moved = false;
        for (const auto& option : plan.options)
            for (const auto& up : option.follow_ups) {
                auto& next = plan.options[up.option];
                if (next.ability.empty() || next.ability != option.ability || next.state == option.state) continue;
                const int step = option.step + 1;
                if (step > next.step && static_cast<size_t>(step) < plan.options.size()) {
                    next.step = step;
                    moved = true;
                }
            }
    }
    if (const auto alerted = p.find("alerted"); alerted != p.end() && !alerted->is_null()) {
        try {
            plan.alert = read_alert(*alerted);
        } catch (const std::exception&) {
            plan.alert.reset();   // its fight is read as before
        }
    }
    if (const auto grants = p.find("spawn_grants"); grants != p.end() && grants->is_array()) {
        try {
            std::vector<NpcSpawnGrant> read;
            for (const auto& item : *grants) {
                require(item.is_object(), "a spawn grant is not an object");
                NpcSpawnGrant grant;
                grant.ambusher = flag(item, "ambusher", false);
                if (const auto level = item.find("min_level"); level != item.end() && !level->is_null())
                    grant.min_level = static_cast<int>(number_or(item, "min_level", 0, 1000, 0));
                const auto rolls = item.find("rolls");
                require(rolls != item.end() && rolls->is_array() && !rolls->empty(), "a spawn grant without rolls");
                for (const auto& r : *rolls) {
                    require(r.is_object(), "a spawn roll is not an object");
                    NpcSpawnRoll roll;
                    roll.effect_id = hex_id(r, "effect_id");
                    roll.stacks = static_cast<uint32_t>(number_or(r, "stacks", 1, 1000, 1));
                    require(r.contains("p") && r["p"].is_number(), "a spawn roll without a chance");
                    roll.chance = number_or(r, "p", 0, 1, 0);
                    require(roll.effect_id != 0, "a spawn roll without an effect");
                    grant.rolls.push_back(std::move(roll));
                }
                if (const auto follow = item.find("follow_on"); follow != item.end() && follow->is_object()) {
                    grant.follow_effect = hex_id(*follow, "effect_id");
                    grant.follow_needs = hex_id(*follow, "needs_effect_id");
                    grant.follow_unless = hex_id(*follow, "unless_effect_id");
                    require(grant.follow_effect && grant.follow_needs && grant.follow_unless,
                            "a spawn grant's follow-on is not whole");
                }
                read.push_back(std::move(grant));
            }
            plan.spawn_grants = std::move(read);
        } catch (const std::exception&) {
            plan.spawn_grants.clear();   // its fight is read as before
        }
    }
    if (const auto dropped = p.find("dropped"); dropped != p.end() && dropped->is_array()) {
        plan.dropped = dropped->size();
        for (const auto& item : *dropped) {
            require(item.is_object(), "a drop is not an object");
            // The tree's death casts (`Root/Dead/...`) are kept whatever their kind: a death is not an option.
            if (const auto state = text(item, "state"); state.rfind("Root/Dead", 0) == 0)
                if (const auto id = hex_id(item, "ability_id"))
                    plan.death.push_back(NpcDeathAbility{text(item, "ability"), id, state});
            if (text(item, "kind") == "transition")
                if (const auto id = hex_id(item, "ability_id")) plan.by_transition.push_back(id);
            if (text(item, "kind") != "unmodelled") continue;
            NpcPlanDrop drop;
            drop.ability_id = hex_id(item, "ability_id");
            if (!drop.ability_id) continue;
            drop.state = text(item, "state");
            drop.state_index = static_cast<size_t>(number_or(item, "state_index", 0, 1e6, 0));
            drop.ability = text(item, "ability");
            drop.why = text(item, "why");
            if (const auto partial = item.find("partial"); partial != item.end() && !partial->is_null()) {
                require(partial->is_object(), "a drop's partial is not an object");
                NpcPlanOption gates;
                read_gates(*partial, gates, curves);
                read_phase(*partial, gates);
                drop.partial = std::move(gates);
            }
            plan.unmodelled.push_back(std::move(drop));
        }
    }
    return plan;
}

std::vector<stats::RichKey> read_curve(const Json& c) {
    require(c.is_object() && c.contains("keys") && c.at("keys").is_array(), "a curve without keys");
    std::vector<stats::RichKey> keys;
    for (const auto& k : c.at("keys")) {
        require(k.is_object(), "a key is not an object");
        stats::RichKey key;
        key.time = static_cast<float>(number_or(k, "time", -1e6, 1e6, 0));
        key.value = static_cast<float>(number_or(k, "value", -1e9, 1e9, 0));
        key.arrive = static_cast<float>(number_or(k, "arrive", -1e9, 1e9, 0));
        key.leave = static_cast<float>(number_or(k, "leave", -1e9, 1e9, 0));
        const auto interp = text(k, "interp");
        if (interp == "constant") key.interp = stats::kRichConstant;
        else if (interp == "linear") key.interp = stats::kRichLinear;
        else if (interp == "cubic") key.interp = stats::kRichCubic;
        else require(false, "interp " + interp);
        const auto weight_mode = text(k, "weight_mode");
        if (weight_mode.empty() || weight_mode == "none") key.weight_mode = stats::kRichWeightNone;
        else if (weight_mode == "arrive") key.weight_mode = stats::kRichWeightArrive;
        else if (weight_mode == "leave") key.weight_mode = stats::kRichWeightLeave;
        else if (weight_mode == "both") key.weight_mode = stats::kRichWeightBoth;
        else require(false, "weight_mode " + weight_mode);
        if (key.weight_mode != stats::kRichWeightNone) {
            key.arrive_weight = static_cast<float>(number_or(k, "arrive_weight", -1e9, 1e9, 0));
            key.leave_weight = static_cast<float>(number_or(k, "leave_weight", -1e9, 1e9, 0));
        }
        require(keys.empty() || key.time > keys.back().time, "keys out of time order");
        keys.push_back(key);
    }
    return keys;
}

} // namespace

CreatureAiRecords CreatureAiRecords::load(const std::filesystem::path& path) {
    CreatureAiRecords records;
    try {
        std::ifstream input(path);
        if (!input) {
            records.problem_ = "missing";
            return records;
        }
        Json document;
        input >> document;
        require(document.is_object(), "not a JSON object");
        require(document.value("schema_version", 0) == 1, "schema_version is not 1");
        if (const auto constants = document.find("constants"); constants != document.end() && constants->is_object()) {
            auto& c = records.constants_;
            const auto& j = *constants;
            c.initial_threat = number_or(j, "initial_threat", 0, 1e9, c.initial_threat);
            c.soft_claim_switch_threshold =
                number_or(j, "soft_claim_switch_threshold", 0, 1e6, c.soft_claim_switch_threshold);
            c.soft_claim_end_at_health = number_or(j, "soft_claim_end_at_health", 0, 1, c.soft_claim_end_at_health);
        }
        std::string skipped;
        size_t bad_plans = 0;
        // Curves first so plan options referencing a missing-health curve can resolve its keys at load time (W41).
        if (const auto curves = document.find("curves"); curves != document.end() && curves->is_object())
            for (const auto& [curve_path, curve] : curves->items()) {
                try {
                    records.curves_.emplace(curve_path, read_curve(curve));
                } catch (const std::exception& error) {
                    if (skipped.empty()) skipped = curve_path + ": " + error.what();
                    ++bad_plans;
                }
            }
        if (const auto plans = document.find("plans"); plans != document.end() && plans->is_object())
            for (const auto& [id, plan] : plans->items()) {
                try {
                    records.plans_.emplace(id, read_plan(id, plan, records.curves_));
                } catch (const std::exception& error) {
                    if (bad_plans++ == 0 && skipped.empty()) skipped = id + ": " + error.what();
                }
            }
        if (const auto classes = document.find("classes"); classes != document.end() && classes->is_object())
            for (const auto& [class_path, entry] : classes->items()) {
                if (!entry.is_object()) continue;
                const auto plan = entry.find("plan");
                std::string id = plan != entry.end() && plan->is_string() ? plan->get<std::string>() : std::string{};
                // A class whose plan was refused has none: its legacy rotation.
                if (!id.empty() && !records.plans_.count(id)) id.clear();
                records.classes_.emplace(class_path, std::move(id));
            }
        if (bad_plans)
            records.problem_ = std::to_string(bad_plans) + " plans or curves left out, the first " + skipped;
    } catch (const std::exception& error) {
        CreatureAiRecords empty;
        empty.problem_ = std::string("not read: ") + error.what();
        return empty;
    } catch (...) {
        CreatureAiRecords empty;
        empty.problem_ = "not read";
        return empty;
    }
    return records;
}

const NpcCombatPlan* CreatureAiRecords::plan_for(const std::vector<std::string>& lineage) const {
    for (auto it = lineage.rbegin(); it != lineage.rend(); ++it) {
        const auto found = classes_.find(*it);
        if (found == classes_.end()) continue;
        if (found->second.empty()) return nullptr;
        const auto plan = plans_.find(found->second);
        return plan == plans_.end() ? nullptr : &plan->second;
    }
    return nullptr;
}

const std::vector<stats::RichKey>* CreatureAiRecords::curve(const std::string& path) const {
    const auto found = curves_.find(path);
    return found == curves_.end() ? nullptr : &found->second;
}

size_t CreatureAiRecords::classes_with_plan() const {
    size_t n = 0;
    for (const auto& [_, id] : classes_) n += id.empty() ? 0 : 1;
    return n;
}

size_t CreatureAiRecords::options() const {
    size_t n = 0;
    for (const auto& [_, plan] : plans_) n += plan.options.size();
    return n;
}

size_t CreatureAiRecords::dropped() const {
    size_t n = 0;
    for (const auto& [_, plan] : plans_) n += plan.dropped;
    return n;
}

} // namespace aoc::world
