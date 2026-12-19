#pragma once
// design/world-events.json as the world-event runtime reads it (DESIGN.md 2.1, 2.2; written by
// design generator from the client's CacheDB): every random event and the Harbinger as data -- the
// calendar slots (t68), the quest trees (t365 quests, t366 objectives) with their action lists, the places (t197 and
// the other location tables) and the toast keys. Loaded once at start-up; every reference a quest, objective or slot
// makes is checked then and a missing one is listed once in `problems()`.
//
// Criteria and action conditions keep the shape design/story-quests.json uses (world/dialogue_requirements.h): the
// runner evaluates them with `evaluate_requirements`, answering Local(x), World(x) and the participant count itself
// (runtime/world_quest.h).
#include "features/dynamic_events/data/event_types.h"
#include "items/loot_tables.h"
#include "world/dialogue_requirements.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

/// An FGameplayRequirements: criteria and the token stream that combines them (0 AND, 1 ALL, 2 OR, 3 ANY, 4 NOT,
/// 5 NONE). `uses_not`: the stream holds a NOT group, which `evaluate_requirements` cannot answer (DESIGN.md 2.3.4).
struct WorldRequirement {
    std::vector<world::DialogueCriterion> criteria;
    std::vector<uint8_t> tokens;
    std::string description;
    bool uses_not = false;
};

/// One entry of an ActivateSpawns or DeactivateSpawns: the t234 set and how it is placed.
struct WorldSpawnRef {
    uint64_t set = 0;
    Vec3 offset_cm;
    std::string spawn, despawn, parent;
    uint64_t socket = 0;
    double radius_cm = 0;
};

enum class WorldActionType {
    ActivateObjective, RevealObjective, WakeObjective, HideObjective, SucceedObjective, FailObjective, ResetObjective,
    DeactivateObjective, ActivateSpawns, DeactivateSpawns, CompleteQuest, FailQuest, Toast, IncrementQuestVariable,
    SetQuestVariable, SetWorldVariable, CloneCount, None,
    // M4c (DESIGN.md 3 M4c): effects and alignments on the participants, and a variable of the run's level zone.
    ApplyEffect, RemoveEffect, SetAlignment, SetAreaMapVariable,
    // Harbinger H3a: a Blueprint function called on the population (harbinger/harbinger_actors.h).
    ExecuteNPCBlueprintFunction, Other
};

/// Harbinger H3a: an ExecuteNPCBlueprintFunction's FObjectiveActionNPCFunctionData -- the command line (the function's
/// name and its arguments, "HarbingerVFX_SetBuildUp 900") and whom it is for (`pop_filter` Everything, WorldPopOnly or
/// ContextPopOnly). PROVEN: design/world-events.json, every one of the 40 carries both.
struct WorldNpcFunction {
    std::string command, pop_filter;
};

/// M4c: an ApplyEffect's or RemoveEffect's FObjectiveActionEffectData: the effect record and whom it is for -- `context`
/// Player (the participants) or NPC (the population; `pop_filter` WorldPopOnly or ContextPopOnly).
struct WorldEffectRef {
    uint64_t id = 0;
    std::string name, context, pop_filter;
};

/// One EObjectiveAction with what the file keeps of it.
struct WorldAction {
    WorldActionType type = WorldActionType::Other;
    std::string type_name;
    std::optional<WorldRequirement> condition;  // the action's `if`
    uint64_t quest = 0, objective = 0;          // 0: the list's own quest / no objective
    uint64_t sub_quest_scope = 0;               // the SubQuest objective whose stage `quest` is (TerritoryControl)
    std::string variable;
    int64_t value = 0;
    std::string toast;
    std::vector<WorldSpawnRef> spawns;
    /// ResetObjective's bRerunOnStartWhenReset. The file writes it once, false; absent is read as true (INFERRED: a
    /// writer that keeps only what differs from the default).
    bool rerun_on_start = true;
    /// M4c: ApplyEffect / RemoveEffect's effect; SetAlignment's alignment records and the participation groups it is
    /// for (AffectedParticipationGroups; none: every participant, as the Harbinger's Combatant reads); SetAreaMapVariable's
    /// TargetAreaMapTypes (64, LevelZone, on all four: PROVEN).
    std::optional<WorldEffectRef> effect;
    std::vector<uint64_t> alignments;
    std::vector<std::string> groups;
    int area_map_types = 0;
    /// Harbinger H3a: ExecuteNPCBlueprintFunction's command and pop filter.
    std::optional<WorldNpcFunction> npc_function;
};

/// The six lists, by trigger.
struct WorldActionLists {
    std::array<std::vector<WorldAction>, 6> lists;
    const std::vector<WorldAction>& operator[](Trigger trigger) const { return lists[static_cast<size_t>(trigger)]; }
    std::vector<WorldAction>& operator[](Trigger trigger) { return lists[static_cast<size_t>(trigger)]; }
    bool has_spawns() const;  // any ActivateSpawns in any list
};

enum class WorldObjectiveType {
    Kill, Custom, ContainerReward, SubQuest, DefendNPC, TurnIn, UseAbility, Dialogue, Gather, Interact, Other
};

/// A Kill objective's filter as the record has it. The pool it resolves to over the event's own sets is in
/// world-event-sets.json (data/world_event_sets.h, `kills`).
struct WorldKillFilter {
    std::vector<uint64_t> sets, instances;
    std::vector<std::string> tags;  // the tag query's tags; the query itself is the sets file's resolved pool
    bool use_quest_context = false;
    bool disable_dynamic_markers = false;
};

/// A DefendNPC objective's FDefendNPCObjectiveData (DESIGN.md 2.3.9): the sets whose living members it tracks. With
/// `use_quest_context` only the members its own quest stood. `succeed_on_complete` is false on all 43 (PROVEN, raw
/// t366): the trigger lists decide how it ends.
struct WorldDefend {
    std::vector<uint64_t> sets;
    bool use_quest_context = false, disable_dynamic_markers = false, succeed_on_complete = false;
};

/// M4b: what a TurnIn, UseAbility, Dialogue or Gather objective counts -- the ids a participant's act must name (an
/// empty list: any act of that kind). TurnIn: the items (`items`, or a crate's `crate_items`); UseAbility: the
/// abilities; Dialogue: the NPCs' population instances; Gather: the interactions, or the items gathered.
struct WorldDeed {
    std::vector<uint64_t> ids, items;
    bool crate = false, in_combat = false, per_interaction = false;
};

/// An objective's FObjectiveMarkerSettings: how its targets are drawn as map circles (GameState field 3, DESIGN.md
/// 2.3.10). Every objective of the file has the same values: SpecificLocations, epsilon 20000, 50 clusters, radius
/// 5000..500000, merge 6000, 2 points, weighted centre.
struct WorldMarkerSettings {
    std::string display = "SpecificLocations";
    double epsilon_cm = 20000, max_radius_cm = 500000, min_radius_cm = 5000, merge_cm = 6000;
    int max_clusters = 50, min_points = 2;
    bool weighted_center = true;
};

/// A SubQuest objective's FSubQuestObjectiveData. Every one of the file's 454 is AutoGrant, waits, no locality override.
struct WorldSubQuest {
    uint64_t quest = 0;
    std::string how = "AutoGrant", locality_override = "None";
    bool wait = true;  // the objective succeeds when the stage completes (false: when it starts)
};

/// A t366 objective.
struct WorldObjective {
    uint64_t id = 0;
    std::string name, text, description, type_name;
    WorldObjectiveType type = WorldObjectiveType::Other;
    bool awake = false, hidden = false, optional = false, completes_quest = false, succeed_on_timeout = false,
         timer_bar = false;
    uint32_t count = 1;
    double timeout_s = 0;  // 0: none
    int display_flavor = 0, hidden_tracker_map = 0;
    uint64_t complete_toast = 0, fail_toast = 0;
    std::optional<world::DialogueCriterion> criterion;  // a Custom objective's rule
    std::optional<WorldKillFilter> kill;
    std::optional<WorldDefend> defend;  // a DefendNPC objective's sets (M4b)
    std::optional<WorldDeed> deed;      // a TurnIn, UseAbility, Dialogue or Gather objective's filter (M4b)
    std::optional<WorldMarkerSettings> markers;
    uint64_t sub_quest = 0;  // the stage quest a SubQuest objective starts (sub_quest_data.quest), 0: none
    WorldSubQuest sub_quest_data;
    WorldActionLists actions;
    /// M4b, set at load: a "..._Predicate_Expression" Custom with no rule, no timer and on_success actions holds when
    /// it activates. Its raw rule is the editor's empty one (a WorldVariable named None, GreaterThanOrEqual 0: a
    /// variable read as 0 holds), where its twins carry "0 >= 1" and a timer that succeeds -- a delay, of none here.
    /// Prismarium's boss spawn predicate (Pyrespire's twin waits 5 s; without this its boss never stood) and three
    /// posts' BeginEvent predicates (4 in the data). INFERRED.
    bool holds_at_once = false;
    /// M4b, set at load: a Custom "Time Remaining" counting N with no timer and a rule that never holds runs as an N s
    /// timer that succeeds (timeout_s = N, succeed_on_timeout). Aeterna's Climb's Hidden Prayer (300), the only one;
    /// the find it times (an interaction with a priestess with no Blueprint) is not built. INFERRED from its text.
    bool timer_from_count = false;
    /// M4c: bCleanupActionsOnComplete (true on 2708 of the 2711). What its lists put on the participants -- effects and
    /// alignments -- comes off when it ends (INFERRED: the Harbinger's objectives apply effects that no RemoveEffect
    /// takes back, and Lawless PvP's Combat would leave Combatant on through its 2700 s Cooldown).
    bool cleanup_actions_on_complete = false;
};

struct WorldQuestVariable {
    std::string name;
    int64_t value = 0;
};

/// A t365 quest.
struct WorldQuest {
    uint64_t id = 0;
    std::string name, title, description, flavor, locality;
    bool cleanup_spawns_on_exit = false, default_activate = false, repeatable = false, can_abandon = false,
         succeed_on_timeout = false, disabled = false;
    double timeout_s = 0;
    int level = 0;
    uint64_t join_toast = 0, leave_toast = 0;
    std::vector<uint64_t> objectives, rewards;
    std::vector<WorldQuestVariable> variables;
    std::optional<WorldRequirement> activation;
    WorldActionLists actions;
    bool completes_by_objective = false;  // some objective has completes_quest (set at load)
    /// M4b, set at load: a stage with bSucceedOnTimeout, no Timeout and nothing of its own that can end it (only
    /// rule-less, timer-less Customs) takes kAssumedStageTimeout_s, the Timeout of the other Anvil events' title-only
    /// Success stages (Nexus Regulator, Thrumchurn Wheel), and ends on it (ends_only_on_timeout). The Clay Chamber's
    /// Success stage, the only one in the data, waited for good with its chest. INFERRED.
    bool timeout_assumed = false;
    static constexpr double kAssumedStageTimeout_s = 300;
    /// M4a: nothing of its own can end it -- a Timeout, and no objective but rule-less, timer-less Customs (a title) --
    /// so its Timeout ends it even with enforce_stage_timeout off (set at load). The Success and Fail stages of The
    /// Overseers and Thrumchurn Wheel and Unfortunate Souls' Success stage (11 quests in all, 12 with M4b's Clay Chamber
    /// Success stage, `timeout_assumed`) end so; the other 323
    /// quests with a Timeout, whose Timeout D10 leaves off, each have an objective that can end them.
    bool ends_only_on_timeout = false;
    /// The success tick, set at load: a stage whose title row (its first visible, rule-less, timer-less, list-less Custom
    /// whose text is the stage's title) reads its event's outcome -- "Success" or "Success!": Success; "Failed", "Fail"
    /// or "Event Failed": Failure -- and that row (`outcome_row`). Nothing in the data moves these rows (the 415 title
    /// rows: no action or rule names one, PROVEN), so the tracker shows the row succeeded or failed once the stage has
    /// run EventRuntime::kOutcomeRowDelayS, while the runtime's own state of it stays as the data leaves it (INFERRED:
    /// the row the player reads is the outcome it names). A Success stage whose own Timeout fails it gets none (Phantom
    /// Tower, Attack on Briarmoor, WizardTestEvent). 54 Success and 34 Failure stages in the design file.
    enum class Outcome { None, Success, Failure } outcome = Outcome::None;
    uint64_t outcome_row = 0;
};

struct WorldBox {
    Vec3 min, max;
};

/// A place a slot, override or criterion names.
struct WorldLocation {
    uint64_t id = 0;
    std::string table, name, display, layout_image;
    std::optional<Vec3> origin, map_location;
    std::optional<WorldBox> extents;
    uint64_t level = 0;
};

/// A calendar ActiveQuest timeslot (t68).
struct WorldSlot {
    std::string key, quest_name, cron, display_name, family, location_type;
    uint64_t quest = 0, location = 0, wire_location = 0;
    /// M4c: the level zone the place lies in (the file's area_level_zone), where its run's AreaMapVariable{LevelZone}
    /// lives; 0 when the place names none.
    uint64_t area_level_zone = 0;
    bool realm_time = false, game_time = false;
    int priority = 0, index = 0;
    double marker_radius_cm = 0;
    /// The slot's window, civil seconds on its own clock (data/event_schedule.h). No end when the file has none (the
    /// generator writes none where bNoEndTime is set, make_world_events.py:975).
    std::optional<int64_t> start_civil, end_civil;
    /// An end that is not after the start: the window holds no instant, so the slot never fires. Pyrespire Vent's slot
    /// (3A1CA206411725D6CFDE50887C574D2B) is the only one of the 115 with an end: EndTime == StartTime == 1970-01-01 and
    /// bNoEndTime false (design/world-events.json:208662). The client never evaluates timeslots: bNoEndTime is only a
    /// reflection name in its string table (protocol notes), read by no Hex-Rays function, so nothing
    /// shows what retail's server did with it; read literally the slot is closed (INFERRED). The event is never
    /// scheduled; a GM start still works.
    bool closed() const { return end_civil && start_civil && *end_civil <= *start_civil; }
};

/// One quest an event's tree starts: the root (parent 0) or a stage.
struct WorldTreeNode {
    uint64_t quest = 0, parent = 0, via = 0;
};

/// One of a legacy event's EventTracker shapes (CacheDB t112 -> t117 -> t118, exported by make_world_events.py as an
/// event's `legacy_trackers`, approximation legacy_event_tracker): the pre-V2 event of the same name tracked its
/// participants in it. `type` SphereArea (radius), BoxArea (extents, turned by yaw), CapsuleArea (radius) or Boundless;
/// `offset_cm` from the event's origin; `stages` the legacy stages it tracked in (the V2 stages' titles, mostly).
struct WorldTracker {
    std::string name, type;
    double radius_cm = 0, yaw_deg = 0;
    Vec3 extents_cm, offset_cm;
    std::vector<std::string> stages;
};

/// One root quest and what it starts.
struct WorldEvent {
    std::string name, title, kind, family, origin;
    uint64_t quest = 0;
    bool hidden = false, disabled = false;
    std::vector<std::string> slots;  // keys into the slots
    /// M4c: the place of a world boss no slot starts (Skla'Risha's Trembling Valley, t197): the named location holding
    /// the point of the t361 group that places its creatures; 0: none.
    uint64_t place = 0;
    /// M4d: why it runs by GM start only (no calendar slot starts it, and retail neither disables it nor names it a
    /// test: DESIGN.md 4.1's eight M4d events); empty for every other event. Such an event's place is found by the same
    /// rule as above from the t361 group the server reaches it from; the two node-war events have none.
    std::string gm_only;
    std::vector<WorldTreeNode> tree;
    /// Its same-named legacy event's EventTracker shapes (empty: none; 79 of the 102 roots have some), and that legacy
    /// event's name. Retail sized the V2 run's AoCQuestTriggerVolume server-side (none is in the client's paks), so
    /// that it used these is INFERRED (runtime/event_membership.h `EventArea::of_trackers`).
    std::vector<WorldTracker> trackers;
    std::string tracker_def;
};

/// How a run ended, for the toast its participants get (DESIGN.md 2.7; WIRE.md 2.2).
enum class RunOutcome { Completed, Failed, Expired, Closed };

class WorldEventCatalog {
public:
    /// Under the design directory (dist/Release/design on the live server). The operator file of the same name is
    /// under config (data/world_event_config.h): each reader joins its own directory.
    static constexpr const char* kFile = "world-events.json";

    static WorldEventCatalog load(const std::filesystem::path& design_dir);
    static WorldEventCatalog from_json(const nlohmann::json& document);

    const std::vector<WorldEvent>& events() const { return events_; }
    const WorldEvent* event(std::string_view name) const;          // by its root quest's name, any case
    const WorldEvent* event_of_root(uint64_t quest) const;
    /// GM naming (DESIGN.md 2.6): the whole name or title, or a name ending in `_<words>`; else a name that starts
    /// with the words; else a name or title that holds them. In the tier that matches, events with a calendar slot
    /// win over those without. More than one back: the caller lists them.
    std::vector<const WorldEvent*> named(std::string_view words) const;

    const WorldQuest* quest(uint64_t id) const;
    const WorldObjective* objective(uint64_t id) const;
    const WorldLocation* location(uint64_t id) const;
    const WorldSlot* slot(std::string_view key) const;
    const std::map<std::string, WorldSlot>& slots() const { return slots_; }

    /// The NCS key of the toast an outcome sends, and whether it uses the quest's join record (Started) or its
    /// leave record (the rest). Failed sends Expired: retail's Arbor timeout (event_expired pkt329) is its failure
    /// path, and no Failed key is seen (INFERRED).
    std::string_view started_key() const { return started_key_; }
    std::string_view abandoned_key() const { return abandoned_key_; }
    std::string_view outcome_key(RunOutcome outcome) const;

    /// The t255 tables the quests, objectives, interactables and event creatures name, and their sub-tables (M3): the
    /// file's `reward_tables`, in items::RewardTableCatalog's schema. Empty for a file from before M3.
    const items::RewardTableCatalog& reward_tables() const { return reward_tables_; }

    /// The file's own self-check block (`counts`), as written.
    const nlohmann::json& counts() const { return counts_; }
    /// References the file makes that it does not hold, one line each.
    const std::vector<std::string>& problems() const { return problems_; }

    /// Whether any quest of the event's tree has an ActivateSpawns.
    bool stands_creatures(const WorldEvent& event) const;
    /// The objective types of the tree that the runner does not run (DefendNPC, TurnIn, ...), by name, once each. Kill,
    /// Custom, ContainerReward (M1) and SubQuest (M2) run. Harbinger H0: of the Master, its core alone, and its held
    /// P3 chests (optional Interact objectives, harbinger/harbinger_rules.h) do not count.
    std::vector<std::string> unsupported_types(const WorldEvent& event) const;

private:
    std::vector<WorldEvent> events_;
    std::map<uint64_t, WorldQuest> quests_;
    std::map<uint64_t, WorldObjective> objectives_;
    std::map<uint64_t, WorldLocation> locations_;
    std::map<std::string, WorldSlot> slots_;
    std::map<uint64_t, size_t> root_index_;
    std::string started_key_ = "Event_Toast_Started", abandoned_key_ = "Event_Toast_Abandoned",
                expired_key_ = "Event_Toast_Expired", completed_key_ = "Event_Toast_Completed";
    nlohmann::json counts_;
    items::RewardTableCatalog reward_tables_;
    std::vector<std::string> problems_;
};

/// The token stream as bytes ("010100" -> {1, 1, 0}).
std::vector<uint8_t> parse_tokens(std::string_view hex);
/// Whether a token stream holds a NOT (4) group anywhere it can be read.
bool tokens_use_not(const std::vector<uint8_t>& tokens);

}  // namespace aoc::dynamic_events
