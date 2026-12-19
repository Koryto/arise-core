// The one builder of a quest's variables (field 4 of the QuestConsumerComponent). The header's own file comment explains the
// component and the names.
#include "protocol/emit/quest_codec.h"

namespace aoc::protocol::emit {

QuestVariablesWire QuestCodec::quest_variables(uint64_t quest, const QuestFlags& q,
                                               const std::vector<QuestObjectiveVariables>& objectives,
                                               const std::vector<QuestLocalVariable>& locals, const QuestGuid& key) {
    QuestVariablesWire out;
    out.key = key;
    const auto add = [&](const std::string& name, int32_t value) { out.vars.push_back({cityhash64(name), value}); };
    // The quest's four, then each objective's seven, then the locals (pkt2180's DutyPatrol, 26 variables: the four, three
    // objectives' seven and NumObjectiveCompletions = 3 last; design generator/
    // questcomp_field4_worldentry_joeva_pkt2180.bits, rebuilt whole by test_quest_codec's DutyPatrol case).
    add(variable_name(quest, "Completed"), q.completed);
    add(variable_name(quest, "Active"), q.active);
    add(variable_name(quest, "Failed"), q.failed);
    add(variable_name(quest, "Paused"), q.paused);
    for (const auto& objective : objectives) {
        const auto& o = objective.flags;
        add(variable_name(quest, objective.id, "Completed"), o.completed);
        add(variable_name(quest, objective.id, "Active"), o.active);
        add(variable_name(quest, objective.id, "Failed"), o.failed);
        add(variable_name(quest, objective.id, "Succeeded"), o.succeeded);
        add(variable_name(quest, objective.id, "Hidden"), o.hidden);
        add(variable_name(quest, objective.id, "Count"), o.count);
        add(variable_name(quest, objective.id, "Awake"), o.awake);
    }
    for (const auto& local : locals) add(local.name, local.value);
    return out;
}

}  // namespace aoc::protocol::emit
