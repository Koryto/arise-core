#include "features/dynamic_events/wire/event_quest_wire.h"

#include "protocol/emit/cityhash64.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>

namespace aoc::dynamic_events {

namespace emit = aoc::protocol::emit;

namespace {

// The quest's own variables ahead of any objective's: Completed, Active, Failed, Paused.
constexpr size_t kQuestOwnVariables = 4;

int32_t clamp32(int64_t value) {
    return static_cast<int32_t>(std::clamp<int64_t>(value, std::numeric_limits<int32_t>::min(),
                                                    std::numeric_limits<int32_t>::max()));
}

double wire_start(double started_at) { return started_at == kNever ? EventQuestWire::kNotStarted : started_at; }

// The objective of the quest's parent that started it (a SubQuest objective), whose instance a stage names as its
// ObjectiveInstigator (INFERRED: Harbinger P0's d806cd22-... is no quest of the capture, WIRE.md 2.3).
const ObjectiveRun* instigator_of(const WorldEventCatalog& catalog, const EventRun& run, const QuestRun& quest) {
    if (!run.quest_run || run.quest_run->quests().empty() || &run.quest_run->root() == &quest) return nullptr;
    for (const auto& q : run.quest_run->quests())
        for (const auto& s : q.objectives)
            if (const auto* o = catalog.objective(s.id); o && o->sub_quest == quest.quest) return &s;
    return nullptr;
}

}  // namespace

std::vector<const QuestRun*> EventQuestWire::held_quests(const EventRun& run) {
    std::vector<const QuestRun*> out;
    if (!run.quest_run || run.hidden_cooldown) return out;
    // A hidden run holds its root alone, as retail's untitled Supplemental controllers stand in field 32 (pkt273): its
    // stages are never items of their own (`stage_opened` is not said for it either), so no stage's timer reaches a
    // client with no progress beside it (#1356, Kingfish's "Wave 1").
    for (const auto& q : run.quest_run->quests())
        if (q.active() && (!run.hidden || &q == &run.quest_run->root())) out.push_back(&q);
    return out;
}

emit::QuestVector EventQuestWire::marker_centre(const EventRun& run) {
    if (run.hidden) return emit::QuestCodec::quantize(0, 0, kMarkerLiftCm);
    return emit::QuestCodec::quantize(run.centre.x, run.centre.y, run.centre.z + kMarkerLiftCm);
}

GlobalQuestItem EventQuestWire::global_item(const EventRun& run, const QuestRun& quest, int32_t participants) {
    GlobalQuestItem item;
    const bool root = run.quest_run && !run.quest_run->quests().empty() && &run.quest_run->root() == &quest;
    if (!root && run.quest_run && !run.quest_run->quests().empty()) item.parent = guid(run.quest_run->root().guid);
    item.instance = guid(quest.guid);
    item.record = quest.quest;
    item.marker = marker_centre(run);
    item.participants = participants;
    item.start = quest.started_at;
    item.location = run.wire_location;
    item.marker_size = static_cast<float>(run.radius_cm);
    return item;
}

emit::QuestInstanceWire EventQuestWire::quest_instance(const WorldEventCatalog& catalog, const EventRun& run,
                                                       const QuestRun& quest, const Viewer& viewer) {
    emit::QuestInstanceWire out;
    out.instigator_item_type = kItemDesignType;
    const bool root = run.quest_run && !run.quest_run->quests().empty() && &run.quest_run->root() == &quest;
    if (!root && run.quest_run && !run.quest_run->quests().empty()) out.parent = guid(run.quest_run->root().guid);
    for (const auto& s : quest.objectives) {
        emit::QuestObjectiveWire o;
        o.instance = guid(s.guid);
        o.record = s.id;
        o.start = wire_start(s.started_at);
        out.objectives.push_back(std::move(o));  // no participant, the zero location (header 65), neither flag
    }
    out.start = quest.started_at;
    out.active = {viewer.character};
    out.all_time = {viewer.character};
    out.active_count = viewer.participants;
    out.all_time_count = std::max(viewer.all_time, viewer.participants);
    out.locality = kGlobalLocality;
    out.marker.display = viewer.zone_display;
    out.marker.center = marker_centre(run);
    out.marker.radius = static_cast<float>(run.radius_cm);
    out.marker.completes_goto = true;
    out.marker.location_id = run.wire_location;
    out.marker.override_set = false;
    if (const auto* s = instigator_of(catalog, run, quest)) out.objective_instigator = guid(s->guid);
    out.instance = guid(quest.guid);
    out.record = quest.quest;
    if (viewer.reward) out.reward = reward_wire(*viewer.reward, viewer.definitions);
    return out;
}

std::vector<double> EventQuestWire::tracker_shape(const QuestRun& quest, const Viewer& viewer) {
    std::vector<double> out;
    out.reserve(quest.objectives.size() + 4);
    out.push_back(quest.started_at);
    for (const auto& s : quest.objectives) out.push_back(wire_start(s.started_at));
    out.push_back(viewer.participants);
    out.push_back(std::max(viewer.all_time, viewer.participants));
    out.push_back(viewer.zone_display);
    return out;
}

emit::QuestVariablesWire EventQuestWire::quest_variables(const WorldEventCatalog& catalog, const QuestRun& quest,
                                                         bool outcome_shown) {
    // The quest's four and each objective's seven come from the one builder, QuestCodec::quest_variables (test_quest_codec
    // pins that no other file spells them).
    const auto* def = catalog.quest(quest.quest);
    emit::QuestFlags flags;
    flags.completed = quest.status == QuestStatus::Completed;
    flags.active = quest.status == QuestStatus::Active;
    flags.failed = quest.status == QuestStatus::Failed;
    flags.paused = false;
    std::vector<emit::QuestObjectiveVariables> objectives;
    objectives.reserve(quest.objectives.size());
    for (const auto& s : quest.objectives) {
        emit::QuestObjectiveVariables o;
        o.id = s.id;
        o.flags.completed = s.completed;
        o.flags.active = s.active;
        o.flags.failed = s.failed;
        o.flags.succeeded = s.succeeded;
        o.flags.hidden = s.hidden;
        o.flags.count = clamp32(static_cast<int64_t>(s.count));
        o.flags.awake = s.awake;
        // The success tick: the stage's outcome row as it ended, a change on a row the client holds (retail's Grem
        // Kill_Wave_One went Completed 0 to 1, Succeeded 0 to 1, Active 1 to 0 in a field-4-only block, pkt471; Count
        // 1 as retail's finished Custom InitialWarning). A failed row carries the runtime's own flags for a failed
        // objective (retail's are UNKNOWN). Hidden and Awake stay.
        if (outcome_shown && def && def->outcome != WorldQuest::Outcome::None && s.id == def->outcome_row && !s.done()) {
            const bool success = def->outcome == WorldQuest::Outcome::Success;
            o.flags.completed = success;
            o.flags.succeeded = success;
            o.flags.failed = !success;
            o.flags.active = false;
            if (success) o.flags.count = 1;
        }
        objectives.push_back(o);
    }
    auto out = emit::QuestCodec::quest_variables(quest.quest, flags, objectives, {}, guid(quest.guid));
    // The locals go right after the quest's four, not last as the builder puts a board's (WIRE.md 2.5: Harbinger P0's
    // `assault` at index 4, the master's 17), in the data's order and spelling, keyed by the CityHash64 of the plain name.
    std::vector<std::pair<uint64_t, int32_t>> locals;
    if (const auto* q = def)
        for (const auto& v : q->variables) {
            const auto it = quest.locals.find(v.name);
            locals.emplace_back(emit::cityhash64(v.name), clamp32(it != quest.locals.end() ? it->second : v.value));
        }
    const auto own = static_cast<std::ptrdiff_t>(std::min(kQuestOwnVariables, out.vars.size()));
    out.vars.insert(out.vars.begin() + own, locals.begin(), locals.end());
    return out;
}

emit::Callout EventQuestWire::toast(const std::string& title, std::string_view key, uint64_t record, uint64_t ticks,
                                   const std::array<uint32_t, 4>& guid) {
    emit::Callout callout;
    callout.title = title;
    callout.localized_table = "NCS";
    callout.localized_key = std::string(key);
    callout.type = 15;
    callout.chat_category = 6;
    callout.toast_record = record;
    callout.creation_ticks = ticks;
    callout.key = guid;
    return callout;
}

uint8_t EventQuestWire::marker_display(const std::string& display) { return display == "RadiusArea" ? 1 : 0; }

emit::QuestObjectiveMarkerWire EventQuestWire::objective_markers(const ObjectiveRun& objective,
                                                                const std::vector<MarkerCluster>& circles,
                                                                uint8_t display) {
    emit::QuestObjectiveMarkerWire out;
    out.objective = objective.id;
    out.requester = guid(objective.guid);
    for (const auto& c : circles) {
        emit::QuestMarkerCluster m;
        m.display = display;
        m.center = emit::QuestCodec::quantize(c.centre.x, c.centre.y, c.centre.z);
        m.radius = static_cast<float>(c.radius_cm);
        m.completes_goto = true;
        m.location_id = 0;
        m.override_set = false;
        out.locations.push_back(m);
    }
    return out;
}

}  // namespace aoc::dynamic_events
