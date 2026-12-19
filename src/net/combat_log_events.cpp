#include "net/combat_log_events.h"

#include <algorithm>

namespace aoc::net {

CombatEvent effect_event(const ActorEvent& event) {
    CombatEvent line;
    line.actor = event.from;
    line.target = event.actor;
    line.ability = event.ability;
    line.effect = event.effect;
    if (event.kind == "effect_on") {
        line.ev = "effect_apply";
        line.stacks = event.stacks;
        line.duration = event.seconds;
        line.extended_by = event.extended_by;
        line.remaining_before = event.remaining_before;
        line.source_ability = event.ability;
        line.ability.clear();
    } else if (event.kind == "effect_off") {
        line.ev = "effect_expire";
        line.source_ability = event.ability;
        line.ability.clear();
    } else if (event.kind != "cast") {
        line.ev = "effect_recv";
        line.kind = event.kind;
        line.value = event.value;
        line.stacks = event.stacks;
        line.duration = event.seconds;
    }
    return line;
}

CombatEvent cast_event(const CastFacts& cast) {
    CombatEvent line;
    line.ev = "cast";
    line.use = cast.use;
    line.actor_id = cast.client_key;
    line.actor = cast.actor;
    line.weapon = cast.weapon;
    line.ability = cast.ability;
    line.combo_step = cast.combo_step;
    line.chain_press = cast.chain_press;
    line.expect_finisher_press = cast.expect_finisher_press;
    line.expect_extended_press = cast.expect_extended_press;
    line.reason = cast.cost;
    return line;
}

CombatEvent refuse_event(const RefuseFacts& refuse) {
    CombatEvent line;
    line.ev = "refuse";
    line.use = refuse.use;
    line.actor_id = refuse.client_key;
    line.actor = refuse.who;
    line.weapon = refuse.weapon;
    line.ability = refuse.ability;
    line.reason = refuse.reason;
    if (!refuse.detail.empty()) line.reason += ": " + refuse.detail;
    return line;
}

CombatEvent miss_event(const std::string& client_key, std::optional<long long> use, const std::string& ability,
                       const std::string& target, const std::string& why) {
    CombatEvent line;
    line.ev = "miss";
    line.use = use;
    line.actor_id = client_key;
    line.ability = ability;
    line.target_id = target;
    line.target = target;
    line.reason = why;
    return line;
}

CombatEvent points_event(const std::string& client_key, const std::string& name, const std::string& skill,
                         bool bought) {
    CombatEvent line;
    line.ev = "points";
    line.actor_id = client_key;
    line.actor = name;
    line.ability = skill;
    line.reason = bought ? "bought" : "refunded";
    return line;
}

bool is_points_refusal(const std::string& reply) {
    return reply.rfind("Not enough ", 0) == 0 || reply.rfind("No single skill", 0) == 0
           || reply.find(" is not owned") != std::string::npos || reply.find("already at rank") != std::string::npos
           || reply.find("is one of a choice") != std::string::npos;
}

CombatEvent points_refusal_event(const std::string& client_key, const std::string& name, const std::string& reply) {
    CombatEvent line;
    line.ev = "points";
    line.actor_id = client_key;
    line.actor = name;
    line.reason = reply;
    return line;
}

CombatEvent hit_event(const HitFacts& hit) {
    const HitTrace& trace = hit.trace;
    CombatEvent line;
    line.ev = "hit";
    if (trace.use) {
        line.use = trace.use;
        line.actor_id = hit.client_key;
    }
    line.hit = trace.hit;
    line.hit_key = trace.key;
    line.target_id = trace.target;
    line.target = trace.target;
    if (!trace.field.empty()) line.reason = "field:" + trace.field;
    line.ability = hit.ability;
    line.combo_step = hit.combo_step;
    if (hit.record) {
        line.is_finisher = ends_combo(hit.record->tags);
        line.is_extended_finisher = ends_extended_combo(hit.record->tags);
        for (const auto& applied : hit.record->effects)
            if (applied.requirement.empty()
                && std::find(line.expected.begin(), line.expected.end(), applied.effect) == line.expected.end())
                line.expected.push_back(applied.effect);
    }
    if (trace.damage) {
        line.dmg = *trace.damage;
        line.inputs = hit.inputs;
    }
    if (trace.heal) line.heal = *trace.heal;
    line.added = trace.added;
    line.removed = trace.removed;
    if (!hit.after.empty())
        for (const auto& name : line.expected)
            if (std::find(hit.after.begin(), hit.after.end(), name) == hit.after.end()) line.missing.push_back(name);
    return line;
}

}  // namespace aoc::net
