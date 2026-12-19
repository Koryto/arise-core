#include "features/destinies/wire/destiny_quest_wire.h"

#include "protocol/emit/cityhash64.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace aoc::destinies {

namespace {

namespace emit = aoc::protocol::emit;
using emit::QuestCodec;
using emit::QuestGuid;

/// A task quest starts one second after its track (frame 47065: 12901184.53 and 12901185.53).
constexpr double kTaskStartAfterTrack = 1.0;

void add(emit::QuestVariablesWire& out, const std::string& name, int32_t value) { out.vars.push_back({emit::cityhash64(name), value}); }

/// The four quest variables and then the seven of every objective, in the order of `objectives`.
struct ObjectiveVariables {
    uint64_t record = 0;
    bool completed = false, active = true, succeeded = false, hidden = false, awake = true;
    int32_t count = 0;
};

emit::QuestVariablesWire variables_of(uint64_t quest, bool quest_completed, const QuestGuid& key, const std::vector<ObjectiveVariables>& objectives) {
    emit::QuestVariablesWire out;
    out.key = key;
    add(out, QuestCodec::variable_name(quest, "Completed"), quest_completed);
    add(out, QuestCodec::variable_name(quest, "Active"), 1);
    add(out, QuestCodec::variable_name(quest, "Failed"), 0);
    add(out, QuestCodec::variable_name(quest, "Paused"), 0);
    for (const auto& o : objectives) {
        add(out, QuestCodec::variable_name(quest, o.record, "Completed"), o.completed);
        add(out, QuestCodec::variable_name(quest, o.record, "Active"), o.active);
        add(out, QuestCodec::variable_name(quest, o.record, "Failed"), 0);
        add(out, QuestCodec::variable_name(quest, o.record, "Succeeded"), o.succeeded);
        add(out, QuestCodec::variable_name(quest, o.record, "Hidden"), o.hidden);
        add(out, QuestCodec::variable_name(quest, o.record, "Count"), o.count);
        add(out, QuestCodec::variable_name(quest, o.record, "Awake"), o.awake);
    }
    return out;
}

emit::QuestInstanceWire quest_of(const QuestGuid& instance, uint64_t record, const QuestGuid& parent, double start) {
    emit::QuestInstanceWire q;
    q.instigator_item_type = DestinyQuestWire::kItemDesignType;
    q.parent = parent;
    q.start = start;
    q.locality = 1;
    q.objective_instigator = DestinyQuestWire::derived(instance, 0);
    q.instance = instance;
    q.record = record;
    return q;
}

emit::QuestObjectiveWire objective_of(const QuestGuid& quest, uint64_t record, double start, bool succeeded) {
    emit::QuestObjectiveWire o;
    o.instance = DestinyQuestWire::derived(quest, record);
    o.record = record;
    o.start = start;
    o.reward_aggregated = succeeded;
    return o;
}

/// The Count variable of a leaf: what is counted, never past the objective's CompletionCount. A player variable counted up to a threshold of
/// its own (ten buy orders: CompletionCount 1, rule ContributeToBuyOrder >= 10) shows its running value while it is short of the threshold, as
/// retail does (Count 6 -> 7 after one turn-in, design generator;
/// docs/crafting.md), and its CompletionCount once met, as a done Custom does (pkt476's 03d, Count 1).
int32_t shown_count(const TaskLeaf& leaf, int32_t count, bool done) {
    if (leaf.rule.type == DestinyRule::Type::Variable) return done ? leaf.count : std::min(count, leaf.rule.min);
    return std::min(count, leaf.count);
}

}  // namespace

QuestGuid DestinyQuestWire::derived(const QuestGuid& base, uint64_t salt) {
    std::string prefix = "destiny-guid.";
    for (const auto word : base) prefix += std::to_string(word) + ".";
    prefix += std::to_string(salt) + ".";
    QuestGuid out{};
    for (size_t half = 0; half < 2; ++half) {
        const auto hash = emit::cityhash64(prefix + std::to_string(half));
        out[half * 2] = static_cast<uint32_t>(hash);
        out[half * 2 + 1] = static_cast<uint32_t>(hash >> 32);
    }
    return out;
}

QuestGuid DestinyQuestWire::milestone_instance(const QuestGuid& track_instance, size_t milestone) {
    constexpr uint64_t kMilestoneSalt = 0x100;   // above any objective index; the salt only has to differ from the track's own (0, 1)
    return derived(track_instance, kMilestoneSalt + milestone);
}

uint64_t DestinyQuestWire::reward_variable() { return emit::cityhash64("Destiny_Reward"); }

DestinyQuestItem DestinyQuestWire::track_quest(const DestinyCatalog&, const DestinyTrack& track, const TrackState& state) {
    DestinyQuestItem item;
    item.instance = state.instance;
    item.quest = quest_of(state.instance, track.track_quest.id, derived(state.instance, 1), state.started_at);
    std::vector<ObjectiveVariables> variables;
    for (const auto& entry : track.objectives) {
        bool succeeded = false;
        double start = state.started_at;
        for (size_t t = 0; t < track.tasks.size(); ++t)
            if (track.tasks[t].objective.id == entry.id) succeeded = state.tasks[t].completed;
        for (size_t m = 0; m < track.milestones.size(); ++m)
            if (track.milestones[m].objective.id == entry.id) {
                succeeded = state.milestone_at[m] >= 0;
                start = succeeded ? state.milestone_at[m] : -1.0;
            }
        item.quest.objectives.push_back(objective_of(state.instance, entry.id, start, succeeded));
        // A milestone's objective is not active until it is reached; a task's is active until it succeeds.
        const bool milestone = std::any_of(track.milestones.begin(), track.milestones.end(), [&](const DestinyMilestone& m) { return m.objective.id == entry.id; });
        variables.push_back({entry.id, succeeded, !succeeded && !milestone, succeeded, entry.hidden, entry.awake, 0});
    }
    item.variables = variables_of(track.track_quest.id, state.complete(), state.instance, variables);
    item.variables.vars.push_back({reward_variable(), state.reward});
    return item;
}

DestinyQuestItem DestinyQuestWire::task_quest(const DestinyCatalog& catalog, const DestinyTask& task, const TrackState& track_state, const TaskState& state,
                                              const RewardFor& reward) {
    DestinyQuestItem item;
    item.instance = state.instance;
    const double start = track_state.started_at + kTaskStartAfterTrack;
    item.quest = quest_of(state.instance, task.quest.id, track_state.instance, start);
    if (reward) item.quest.reward = reward(task, state);
    if (task.reward_table.id && item.quest.reward.source_tables.empty())
        item.quest.reward.source_tables.push_back({task.reward_table.id, catalog.reward_table_type()});
    std::vector<ObjectiveVariables> variables;
    for (size_t i = 0; i < task.leaves.size(); ++i) {
        const auto& leaf = task.leaves[i];
        const bool done = state.done(i);
        item.quest.objectives.push_back(objective_of(state.instance, leaf.id, start, done));
        variables.push_back({leaf.id, done, !done, done, leaf.hidden, leaf.awake, shown_count(leaf, state.counts[i], done)});
    }
    item.variables = variables_of(task.quest.id, state.completed, state.instance, variables);
    return item;
}

DestinyQuestItem DestinyQuestWire::milestone_quest(const DestinyCatalog& catalog, const DestinyTrack& track, size_t index, const TrackState& track_state,
                                                   uint64_t created) {
    const auto& milestone = track.milestones.at(index);
    DestinyQuestItem item;
    item.instance = milestone_instance(track_state.instance, index);
    const double start = track_state.milestone_at.at(index);
    item.quest = quest_of(item.instance, milestone.quest.id, track_state.instance, start);
    item.quest.objective_instigator = derived(track_state.instance, milestone.objective.id);   // the track's *_01 objective instance (frame 324)
    std::vector<ObjectiveVariables> variables;
    for (const auto& leaf : milestone.leaves) {
        item.quest.objectives.push_back(objective_of(item.instance, leaf.id, start, true));
        variables.push_back({leaf.id, true, false, true, leaf.hidden, leaf.awake, 0});   // frame 326: Completed 1, Active 0, Succeeded 1, Count 0
    }
    for (const auto& line : milestone.items) {
        emit::PlainItemWireState wire;
        const auto guid = derived(item.instance, 1);   // a stable item instance id for the reward the quest shows
        char text[33];
        std::snprintf(text, sizeof text, "%08x%08x%08x%08x", guid[0], guid[1], guid[2], guid[3]);
        wire.instance.id = text;
        wire.instance.variant.item_id = line.item;
        wire.instance.quantity = line.quantity;
        wire.quantity = line.quantity;
        wire.quality = line.quality;
        wire.creation_time = created;
        item.quest.reward.items.push_back(std::move(wire));
    }
    item.quest.reward.source_tables.push_back({milestone.reward_table.id, catalog.reward_table_type()});
    item.variables = variables_of(milestone.quest.id, true, item.instance, variables);
    return item;
}

emit::QuestInstanceWire DestinyQuestWire::blacklisted_completion(emit::QuestInstanceWire quest, const QuestGuid& track_instance, uint64_t track_objective) {
    quest.blacklisted = true;
    quest.objective_instigator = derived(track_instance, track_objective);
    return quest;
}

emit::Callout DestinyQuestWire::objective_toast() {
    // Every value is the capture's (captured_destiny_callout_115_f264.json, item 3 of 8/6): ECalloutType 10 (SmallToast, client type layout),
    // EChatCategory 6, a Title the client's own placeholder for a toast with none, no Message, and the LocalizedMessage NCS/Quest_Toast_Action (the key is a string of the client,
    // protocol notes) whose one FormatArgs entry Toast_String (Logs.txt:97883) carries the text.
    emit::Callout callout;
    callout.title = "Invalid localized message";
    callout.localized_table = "NCS";
    callout.localized_key = "Quest_Toast_Action";
    callout.format_args = {{"Toast_String", "Destiny Objective Complete"}};
    callout.type = 10;
    callout.chat_category = 6;
    return callout;
}

std::vector<DestinyQuestItem> DestinyQuestWire::track_items(const DestinyCatalog& catalog, size_t track_index, const CharacterDestinies& state,
                                                            const RewardFor& reward, uint64_t created) {
    const auto& track = catalog.tracks().at(track_index);
    const auto& track_state = state.tracks.at(track_index);
    std::vector<DestinyQuestItem> out;
    out.push_back(track_quest(catalog, track, track_state));
    for (size_t t = 0; t < track.tasks.size(); ++t)
        if (!track_state.tasks[t].completed) out.push_back(task_quest(catalog, track.tasks[t], track_state, track_state.tasks[t], reward));
    for (size_t m = 0; m < track.milestones.size(); ++m)
        if (unclaimed(track_state, m)) out.push_back(milestone_quest(catalog, track, m, track_state, created));
    return out;
}

}  // namespace aoc::destinies
