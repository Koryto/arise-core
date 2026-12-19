#pragma once
// A world-event run as the client is told of it (DESIGN.md 2.7; WIRE.md 2.1-2.5): the GameState field-32 item every
// client gets, and the participant's own QuestConsumerComponent field 2 (the quest, whole) and field 4 (its variables).
// Values only -- the per-connection keys, the ReplicationIDs and the sends are the relay's
// (net/game_server/dynamic_events.inl).
//
// What retail sends, and where these values come from (PROVEN unless marked):
//
//  * field 32 (Harbinger Start pkt273, Goblin event_start pkt190): parent zero for a root, the root's instance for a
//    stage; the quest run's instance; the record; the marker = the place's map point + 4000 on z (Harbinger, Goblin and
//    Grem, WIRE.md Q1), (0, 0, 4000) for a controller with no title (the Supplemental controllers in pkt273; the
//    Firebrand lockout's 2.77e97 z is no height, INFERRED, DESIGN.md 2.7); participants; the quest's start on the
//    synchronized clock; the slot's location id; the slot's marker radius (20000 in all 36 items).
//  * field 2 (event_start pkt191, Goblin Grave Robbers at its reward stage): the item context names no item, its TypeId
//    the item table's (0x244fc238c1d3a8b5); no source actor; the parent as in field 32; no preview; EVERY objective, a
//    never-started one with start -1.0, each with no participant and the zero location; the quest's start; Active and
//    AllTime one GUID each -- INFERRED the viewer's own character -- and the counts the run's participants (2 and 2 in
//    pkt191, where field 32 said 2 in pkt190); locality 2 (Global); node 0; the marker as field 32's with display 0
//    (1 with the operator file's zone_fallback_display1, kZoneDisplayRadiusArea),
//    the slot's radius, completes 1 and the location id, no override; no spawn query, priority 0; the objective
//    instigator zero for a root (a stage's: the root objective that started it, INFERRED from Harbinger P0); not
//    blacklisted; the instance and the record.
//    The reward (M3): the viewer's copy of the quest's roll (Viewer::reward), from the first send. pkt191 carries
//    Base_Event_Easy's at L7 (Dull Glint x4, node XP 135, Adventuring 824, the table), pkt1327 Base_Event_Medium's at
//    L8 (Dim Glint x2 + Dull Glint x8, 270, 5544). test_global_quest_codec holds ours to the capture's items,
//    qualities, durabilities, node XP, ids and table, the XP within 4 (GetNarrativeContentLevel's fraction, UNKNOWN),
//    and every bit once retail's item GUIDs, creation times and XP are put in (minted per run, its server's clock).
//  * field 4 (pkt191, 18 variables): the quest's four (Completed, Active, Failed, Paused), then its locals by the
//    CityHash64 of the plain name (Harbinger P0's `assault` right after the four, WIRE.md 2.5), then each objective's
//    seven (Completed, Active, Failed, Succeeded, Hidden, Count, Awake) in the quest's order.
//  * field 3 (Grumpy Grem Outbreak's boss circle, next_phase_start pkt1294; M2): no context; the objective's record; the
//    objective's instance (field 2's) as the requester; one cluster per circle -- the objective's marker display
//    (SpecificLocations, 0, for every event objective of the file), the centre in whole centimetres, the radius,
//    completes 1, location 0, no override. test_global_quest_codec holds it to the bit, and pkt1327's delete of the
//    wave's circle in one block with fields 2 and 4.
#include "features/dynamic_events/data/world_event_catalog.h"
#include "features/dynamic_events/runtime/event_runtime.h"
#include "features/dynamic_events/runtime/world_quest.h"
#include "features/dynamic_events/wire/global_quest_codec.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/quest_codec.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::dynamic_events {

class EventQuestWire {
public:
    /// FNCSItemContextWrapper's TypeId when it names no item: the item table's (pkt191, as the caravan row's).
    static constexpr uint64_t kItemDesignType = 0x244fc238c1d3a8b5ULL;
    static constexpr uint8_t kGlobalLocality = 2;
    /// The marker stands this far over the place's map point (WIRE.md Q1: three events).
    static constexpr double kMarkerLiftCm = 4000;
    /// The start of an objective that never started.
    static constexpr double kNotStarted = -1.0;
    /// EMarkerDisplayType of field 2's zone marker (client type layout: 0 SpecificLocations, 1 RadiusArea).
    /// Retail draws the zone with 0 (pkt191, pkt636-646); config/world-events.json `zone_fallback_display1` sends 1 in
    /// its place, the type the commissions' field-3 circles use, should 0 draw no circle in the client (DESIGN.md D4,
    /// risk R2). Field 2 carries one quest marker, so the switch swaps the type rather than adding a second marker.
    static constexpr uint8_t kZoneDisplayRetail = 0, kZoneDisplayRadiusArea = 1;

    static protocol::emit::QuestGuid guid(const EventGuid& g) { return {g.a, g.b, g.c, g.d}; }

    /// The quests a participant holds: every quest of the run that is still active, the root first; of a hidden run, its
    /// root alone.
    static std::vector<const QuestRun*> held_quests(const EventRun& run);

    /// field 32's marker for the run: the zone's centre lifted 4000, or (0, 0, 4000) for a controller.
    static protocol::emit::QuestVector marker_centre(const EventRun& run);
    /// field 32's item for one quest of the run (the root or a live stage): every leaf, `participants` the run's.
    static GlobalQuestItem global_item(const EventRun& run, const QuestRun& quest, int32_t participants);

    /// Who looks at field 2: the viewer's own character, the run's participants now and all the run has had.
    struct Viewer {
        protocol::emit::QuestGuid character{};
        int32_t participants = 0, all_time = 0;
        uint8_t zone_display = kZoneDisplayRetail;  // the operator file's zone_fallback_display1: kZoneDisplayRadiusArea
        /// M3: the viewer's copy of the quest's roll (EventRuntime::quest_reward), and the item definitions its created
        /// durabilities come from. Null: no reward (a quest that names no table, or reward_chests off).
        const EventPlayerReward* reward = nullptr;
        const items::ItemDefinitionCatalog* definitions = nullptr;
    };
    /// field 2's item for one quest of the run, its reward the viewer's copy (runtime/event_reward.h reward_wire).
    static protocol::emit::QuestInstanceWire quest_instance(const WorldEventCatalog& catalog, const EventRun& run,
                                                            const QuestRun& quest, const Viewer& viewer);
    /// What field 2 shows of a quest that a run changes: the quest's start, each objective's start (an activation, a
    /// fast-forward) and the viewer's counts. A kill changes none of it: retail sends field 4 alone then (WIRE.md 3.2:
    /// eight kill blocks in kill_many, one in progressbar_kill), and field 2 whole again at a stage change (pkt1327).
    /// The relay sends field 2 again only when this differs from what the connection was last sent.
    static std::vector<double> tracker_shape(const QuestRun& quest, const Viewer& viewer);
    /// field 4's item for one quest of the run, keyed by its instance. `outcome_shown` (the success tick: the runtime
    /// shows this stage instance's outcome row, EventRun::outcome_shown): its WorldQuest::outcome_row, unless the runtime
    /// holds it done already, goes as succeeded (Completed 1, Succeeded 1, Failed 0, Active 0, Count 1) or failed (Failed
    /// 1, Completed 0, Succeeded 0, Active 0), Hidden and Awake as they are. Only what is sent changes.
    static protocol::emit::QuestVariablesWire quest_variables(const WorldEventCatalog& catalog, const QuestRun& quest,
                                                              bool outcome_shown = false);
    /// EMarkerDisplayType of a marker settings' `display` (client type layout): 0 SpecificLocations,
    /// 1 RadiusArea; anything else 0.
    static uint8_t marker_display(const std::string& display);
    /// field 3's item for one counting objective: its circles (runtime/event_markers.h) as the client draws them.
    static protocol::emit::QuestObjectiveMarkerWire objective_markers(const ObjectiveRun& objective,
                                                                      const std::vector<MarkerCluster>& circles,
                                                                      uint8_t display);

    /// The toast of a join, a leave or an end (controller field 115; WIRE.md 2.2, PROVEN for Started, Abandoned and
    /// Expired): the event's title, NCS/`key`, ECalloutType 15, EChatCategory 6, `record` (the quest's join or leave
    /// toast), the wall clock's `ticks` and a fresh `guid` -- the quest toast's shape (send_quest_toast).
    static protocol::emit::Callout toast(const std::string& title, std::string_view key, uint64_t record, uint64_t ticks,
                                         const std::array<uint32_t, 4>& guid);
};

}  // namespace aoc::dynamic_events
