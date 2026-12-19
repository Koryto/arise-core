#pragma once
// One run of a world quest tree (DESIGN.md 2.3): the interpreter. It holds each quest's and objective's state, the
// counts, the locals and the timers on the synchronized clock, and runs the record's action lists on the six
// triggers. Pure: it never calls the server. Every input returns its effects in a `WorldQuestEffects` -- spawn
// operations for the spawn book, toasts, the quests whose tracker changed, world variables set -- for the runtime
// (runtime/event_runtime.h) to carry out.
//
// The rules, as the data reads (M1 subset, DESIGN.md 3 M1 item 3):
//  * A quest starts Active. Its on_start runs, then each awake objective is activated. An objective that is hidden at
//    start is Hidden. The Toasts in the on_start list of an objective awake at quest start are not sent (2.3.11,
//    INFERRED from VIDEO.md:48-51); Goblin sends the same text from on_join, which is how a player sees it.
//  * ActivateObjective makes an objective Active and Awake, starts its timer and runs its on_start once. On an
//    objective that has ended it starts it again from 0, on_start included (INFERRED: the Firebrand lockout timer's
//    success activates itself, its only loop). RevealObjective clears Hidden; WakeObjective sets Awake.
//  * Kill counts a run creature whose (set, entry) the objective's pool holds (the sets file's `kills`), while it is
//    Active. At its count it succeeds. A Custom objective succeeds when its rule holds; a rule of `1 == 0` never does,
//    so such an objective is a timer. ContainerReward is a timer too: a claim counts nothing (M3 SPEC 2.1, A5). M3:
//    each time one becomes active it is a reward stage (`WorldQuestEffects::reward_stages`), for the runtime to give.
//  * An objective with a Timeout ends at its start plus the Timeout: it succeeds if bSucceedOnTimeout, else fails.
//  * A failure runs on_failure. An objective that is not optional and fails with an empty on_failure list fails its
//    quest (INFERRED from retail's Arbor Overrun, which expired when a wave's timer ran out: event_expired pkt329);
//    otherwise a wave that times out would leave the run standing for good with nothing counting.
//  * A success runs on_success, then, if the objective has bCompletesQuest, completes the quest (Goblin's reward stage
//    has no CompleteQuest action: this flag ends it). In a quest none of whose objectives has the flag, the quest
//    completes when every objective that is not optional has succeeded (the story runner's rule,
//    world/story_quest_state.h; INFERRED for world quests).
//  * A quest that completes runs its on_success, one that fails its on_failure; an expired one runs neither (M4c review
//    issue 1: an expired root sets the world variables its on_failure sets, `ended_world_values`). Then every objective
//    still active stops, and the spawn book is told (owner ended, quest exited).
//  * on_tick runs once a second for each Active quest and each counting objective that has one; its `if` is asked on
//    each tick (D20; 1 s is an approximation, retail's rate is UNKNOWN). on_join and on_leave run for one player,
//    and their Toasts go to that player only.
//  * Locals and world variables are named without case (D24).
//  * IncrementQuestVariable, SetQuestVariable and SetWorldVariable are built: the Firebrand lockout's test needs them
//    (DESIGN.md 5.1 #9).
//
// M2 (DESIGN.md 3 M2, 2.3.5):
//  * A SubQuest objective, once active (after its on_start), starts its stage quest: a quest of its own in the run,
//    whose parent is the objective's quest and `via` the objective. A stage that completes succeeds its objective
//    (bWait; every SubQuest of the file waits), one that fails fails it (INFERRED); one that expires does nothing to
//    it. An objective that does not wait succeeds as its stage starts (INFERRED; none in the file). A stage whose
//    objective stops -- it fails on its own timer, a GM skips or jumps past it, it is reset or deactivated -- expires,
//    and so do its own stages; when a stage ends, the stages it started end with it. A stage of a quest that ends
//    under the root's end expires (M1's rule).
//  * HideObjective sets Hidden. SucceedObjective and FailObjective end an objective that has not ended, active or
//    not, as its count or its timer would. ResetObjective puts the count to 0 and clears the end; an objective that
//    was active or had ended starts again from now, its on_start run again when bRerunOnStartWhenReset (INFERRED; read
//    as true when the file leaves it out); one that never started stays so. DeactivateObjective makes an objective
//    dormant: not active, not awake, its on_start not run, its stood creatures kept but not stood again (INFERRED).
//    CloneCount gives the list's own objective the count of the one it names, at most its own count (TerritoryControl's
//    _Display objectives; INFERRED). An action's sub_quest_scope picks, of the stages of its quest, the one that
//    objective started.
//  * Actions not built (weather, foliage, ...) are said once per run and skipped. Harbinger H3a: an
//    ExecuteNPCBlueprintFunction goes to the runtime as an `NpcFunctionOp`, in order, with its time; the runtime keeps the
//    Master's as its actor state (harbinger/harbinger_actors.h) and says any other event's not built.
//
// M4c (DESIGN.md 3 M4c):
//  * ApplyEffect, RemoveEffect and SetAlignment are handed to the runtime as `GrantOp`s, for every participant, or for
//    the one player of an on_join or on_leave list. The runtime keeps who holds what (EventRuntime, the grants).
//  * An objective with bCleanupActionsOnComplete that ends -- it succeeds, fails, is stopped with its quest, by a GM's
//    jump or by a DeactivateObjective -- takes off what its lists put on, before its on_success or on_failure list runs
//    (a `GrantOp::Kind::Cleanup`). INFERRED: the Harbinger's objectives apply effects no RemoveEffect takes back, and
//    Lawless PvP's Combat would leave Combatant and its two buffs on through the 2700 s Cooldown. What an on_success
//    list then puts on (Innocent Favor's Event_Complete) stays until the player leaves or the run ends.
//  * SetAreaMapVariable and the AreaMapVariable criterion read and write a variable of the run's level zone
//    (`WorldQuestContext::area_variable`; TargetAreaMapTypes is 64, LevelZone, on all four, PROVEN).
#include "features/dynamic_events/data/event_types.h"
#include "features/dynamic_events/data/world_event_catalog.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

/// A time that has not come: a run's clock can go below 0 (a fast-forward of a run started near 0), so no number is
/// spare for it.
inline constexpr double kNever = -std::numeric_limits<double>::infinity();

enum class QuestStatus { Active, Completed, Failed, Expired };
const char* quest_status_name(QuestStatus status);

/// One objective's state in a run. Times are synchronized seconds; kNever is never.
struct ObjectiveRun {
    uint64_t id = 0;
    EventGuid guid;
    bool awake = false, active = false, hidden = false, completed = false, succeeded = false, failed = false;
    bool started = false;  // its on_start has run since it last started
    uint32_t count = 0;
    double started_at = kNever, ended_at = kNever;
    bool done() const { return completed || failed; }
    bool counting() const { return active && !done(); }
};

/// One quest's state in a run.
struct QuestRun {
    uint64_t quest = 0;
    EventGuid guid;
    QuestStatus status = QuestStatus::Active;
    double started_at = 0, ended_at = kNever;
    std::map<std::string, int64_t, CaseLess> locals;
    std::vector<ObjectiveRun> objectives;
    /// A stage: the index in the run's `quests()` of the quest whose SubQuest objective (`via`) started it. The root
    /// and a quest no objective started: -1, 0.
    int parent = -1;
    uint64_t via = 0;
    /// Why it ended, as its completion, failure or expiry line says it (for the end's log line; not saved).
    std::string end_why;
    bool active() const { return status == QuestStatus::Active; }
    bool stage() const { return parent >= 0; }
    ObjectiveRun* objective(uint64_t id);
    const ObjectiveRun* objective(uint64_t id) const;
};

/// What the spawn book is asked to do. The owner is the quest and objective whose list holds the action (objective 0:
/// the quest's own list); `list`, `action` and `spawn` find the placement in world-event-sets.json.
struct SpawnOp {
    enum class Kind {
        Activate,     // ActivateSpawns: stand the set
        Deactivate,   // DeactivateSpawns: retire the set's live creatures
        OwnerEnded,   // the owner stopped: its creatures stay, but none stands again
        RetireOwner,  // a GM stage jump, empty DeactivateSpawns, or stage-bound root spawn exit: retire what the owner stood
        QuestExited,  // the quest ended: retire what it stood (bCleanupSpawnsOnExit)
    } kind = Kind::Activate;
    uint64_t quest = 0, objective = 0;
    std::string list;
    int action = -1, spawn = -1;
    uint64_t set = 0;
};

/// A data Toast's text, to one player (`to`) or to every participant (empty).
struct ToastOut {
    std::string text, to;
};

/// M4c: an effect or an alignment put on or taken off. `who`: the player of an on_join or on_leave list; empty: every
/// participant. The owner is the quest instance (its index in the run's `quests()`) and the objective (0: the quest's
/// own list) whose list holds the action; Cleanup: that objective ended with bCleanupActionsOnComplete, and what it put
/// on comes off.
struct GrantOp {
    enum class Kind { ApplyEffect, RemoveEffect, SetAlignment, Cleanup } kind = Kind::ApplyEffect;
    std::string who;
    WorldEffectRef effect;
    std::vector<uint64_t> alignments;
    std::vector<std::string> groups;
    size_t quest_index = 0;
    uint64_t objective = 0;
};

/// Harbinger H3a: an ExecuteNPCBlueprintFunction a list ran -- its command line and pop filter, where it ran (for the log)
/// and when (the run's clock as the list ran: a timer's own time inside an `advance`).
struct NpcFunctionOp {
    std::string command, pop_filter, where;
    double at = 0;
};

struct WorldQuestEffects {
    std::vector<SpawnOp> spawns;  // in the order they happened
    /// Harbinger H3a: in the order they ran (the runtime keeps the Master's as its actor state, harbinger_actors.h).
    std::vector<NpcFunctionOp> npc_functions;
    std::vector<ToastOut> toasts;
    std::set<uint64_t> changed;   // quests whose tracker rows changed
    std::vector<std::pair<std::string, int64_t>> world_variables;
    /// M4c: in the order they happened.
    std::vector<GrantOp> grants;
    std::vector<std::pair<std::string, int64_t>> area_variables;  // the run's level zone's
    std::vector<uint64_t> started, ended;
    /// The same, as indexes into the run's `quests()`: the instance, where a stage runs again under a new guid.
    std::vector<size_t> started_runs, ended_runs;
    /// M3: a ContainerReward objective became active -- (its quest's index in `quests()`, the objective). Again when it
    /// is activated or reset again: the runtime gives each player once (EventRuntime, the reward stage).
    std::vector<std::pair<size_t, uint64_t>> reward_stages;
    std::vector<std::string> said;
    bool root_ended = false;
};

/// M4b, DESIGN.md 2.3.9: what a counting DefendNPC objective tracks now (the spawn book's census of its sets) and, for
/// a health tracker, the tracked members' health share (0..1; a dead one 0, one not up yet 1).
struct DefendCensus {
    size_t stood = 0, alive = 0, waiting = 0, gone = 0;
    std::optional<double> health;
};

/// What a run asks of the world.
struct WorldQuestContext {
    std::function<int64_t(std::string_view name)> world_variable;  // unset or never set: 0
    std::function<void(std::string_view name, int64_t value)> set_world_variable;
    /// M4c: an AreaMapVariable{LevelZone} of the run's level zone (unset or never set: 0), and its SetAreaMapVariable.
    std::function<int64_t(std::string_view name)> area_variable;
    std::function<void(std::string_view name, int64_t value)> set_area_variable;
    std::function<int64_t()> participants;  // ParticipantCount
    std::function<EventGuid()> new_guid;    // unset: zero guids
    /// DESIGN.md D10 as revised 2026-11-23 (WorldQuestRun::quest_timeout_at): a quest's own Timeout is the server's
    /// safety net only -- it ends the quest when no objective timer runs in the run and no player takes part.
    bool enforce_quest_timeout = false;
    /// Harbinger H0 (harbinger/harbinger_rules.h): an objective the run leaves out -- never activated, succeeded,
    /// failed, reset, deactivated, revealed, hidden or jumped to, whatever its data's lists say. Unset: none.
    std::function<bool(uint64_t quest, uint64_t objective)> left_out;
};

class WorldQuestRun {
public:
    WorldQuestRun(const WorldEventCatalog& catalog, uint64_t root, WorldQuestContext context);

    void start(double now, WorldQuestEffects& fx);
    /// Timers, ticks and quest timeouts up to `now`, each at its own time, in time order (a timer before a tick at
    /// the same time). A looping timer that is many periods behind fires once per period.
    void advance(double now, WorldQuestEffects& fx);
    /// A run creature died: each counting Kill objective whose pool holds it (`in_pool(objective)`) counts one.
    /// Whether any did.
    bool kill(double now, const std::function<bool(uint64_t objective)>& in_pool, WorldQuestEffects& fx);
    /// M4b, DESIGN.md 2.3.9. Each counting DefendNPC objective `census` answers for (nothing: a held tracker, with
    /// nothing it can track -- it never resolves by itself; its timer and other actions still apply) takes its count
    /// from it: the members gone, or for a health tracker (`health_tracker`) 100 less their health percent. When every
    /// member that stood is gone and none waits for a first stand, it fails if it has on_failure actions and succeeds
    /// otherwise (said once per run: INFERRED). Whether any objective changed.
    using DefendCensusFn =
        std::function<std::optional<DefendCensus>(const QuestRun& quest, const ObjectiveRun& run, const WorldObjective& o)>;
    bool defend(double now, const DefendCensusFn& census, WorldQuestEffects& fx);
    /// The objective shows its tracked members' health (count 100, display flavour 17 = Fraction | Decrement: "Caravan
    /// Integrity", "Defeat Morax"), not how many are gone. INFERRED from the texts (DESIGN.md 2.3.9).
    static bool health_tracker(const WorldObjective& o);
    /// A DefendNPC objective whose members players protect, not kill: it has on_failure actions (The Hills Have Knives'
    /// Settlers and Caravan), or its on_success leads on to a failure -- a variable or objective it names says "Fail"
    /// (Rosefall's Lady, "Stage 4_Fail_Predicate"; Aeterna's priestess, "Stay Dead_Fail_Predicate"). The wave trackers'
    /// on_success leads to a "Success" rule. INFERRED from the names. A GM's skip never succeeds one (that would be its
    /// members' deaths): the skip takes the stage's own way on, its timer or its kills.
    bool protects(const WorldObjective& o) const;
    /// M4b: a participant's act of objective type `type` -- a TurnIn, an ability used, a Dialogue, a Gather -- `n` times:
    /// each counting objective of that type `matches` counts `n` (succeeding at its count, as a kill). Whether any did.
    bool credit(double now, WorldObjectiveType type, uint32_t n,
                const std::function<bool(const WorldObjective& o)>& matches, WorldQuestEffects& fx);
    void join(const std::string& who, double now, WorldQuestEffects& fx);
    void leave(const std::string& who, double now, WorldQuestEffects& fx);

    /// The GM's ends: complete runs the root's success path, fail its failure path, expire ends it with no actions but
    /// the root's `ended_world_values` (M4c review issue 1).
    void complete(double now, WorldQuestEffects& fx);
    void fail(double now, WorldQuestEffects& fx);
    void expire(double now, WorldQuestEffects& fx);
    /// M4c review issue 1: the world variables the root's on_failure list sets -- its SetWorldVariable actions with no
    /// `if`, in order -- the data's values for its event having ended (Firebrand: Event_Firebrand_Active 0 and
    /// Event_Firebrand_Lockout 1; its lockout controller: Event_Firebrand_Lockout 0). A root that expires -- a GM's stop,
    /// a run with nothing left to count -- sets them, and the runtime does for a run a restart closes
    /// (EventRuntime::load_state). Its on_start had set Event_Firebrand_Active 1, and an expiry that ran no list left it
    /// so for good: the activation never held again (INFERRED: an ended event, however it ended, leaves what its own
    /// end leaves; Firebrand's on_success and on_failure set the same). Nothing else of the list runs.
    static std::vector<std::pair<std::string, int64_t>> ended_world_values(const WorldEventCatalog& catalog,
                                                                         uint64_t root);
    /// `!worldevent skip`: succeeds the objective, as if its count or timer was met. 0: the step the run is at -- inside
    /// the stage a SubQuest objective runs, not the SubQuest itself: a reward, else what players do there (a kill), else
    /// the timer of a stage with nothing for players to do, else its rule (`skip_candidates`), the first of them that
    /// takes the run on (`skip_goes_on`). The objective it succeeded, or 0.
    uint64_t skip(uint64_t objective, double now, WorldQuestEffects& fx);
    /// Nothing counts in any quest of the run and nothing is due, yet it has not ended: only a GM can end it.
    bool stranded() const;
    /// `!worldevent stage`: stops every other counting objective of the root without its actions, retires what they
    /// stood, then reveals, activates and wakes this one. False when the root has no such objective, or leaves it out
    /// (WorldQuestContext::left_out: then nothing stops).
    bool jump_to(uint64_t objective, double now, WorldQuestEffects& fx);
    /// Moves the run's clock forward: every time it holds comes `seconds` sooner. `advance` then fires what is due.
    void fast_forward(double seconds);

    uint64_t root_quest() const { return root_; }
    const QuestRun& root() const { return quests_.front(); }
    const std::deque<QuestRun>& quests() const { return quests_; }
    /// The quest's active instance, else its latest; nothing when it never ran.
    const QuestRun* quest(uint64_t id) const;
    /// The quest whose SubQuest objective started a stage; nothing for the root.
    const QuestRun* parent_of(const QuestRun& stage) const;
    bool ended() const { return !quests_.empty() && !quests_.front().active(); }
    QuestStatus status() const { return quests_.empty() ? QuestStatus::Expired : quests_.front().status; }
    int64_t local(std::string_view name) const;  // the root's local, 0 when it has none
    /// Harbinger H0: how often the run's data asked something of an objective it leaves out (WorldQuestContext::
    /// left_out), which was not done; said nowhere (the runtime says the approximation once a run).
    size_t left_out_asked() const { return left_out_asked_; }
    /// When an objective's timer ends, if it has one and is counting.
    std::optional<double> ends_at(const ObjectiveRun& objective) const;
    /// The earliest time something is due: a timer, a tick, a quest timeout.
    std::optional<double> next_due() const;
    /// When the run ends if nothing but its clock moves until `horizon` -- no kill, join, leave or GM -- else nothing
    /// (it ended already: its end). A copy is advanced; it sets no world variable and takes no guid, so the run and the
    /// world are as they were (the schedule's back-to-back start, event_runtime.h).
    std::optional<double> ends_by(double horizon) const;

    /// The whole state with its times on the wall clock (`wall_minus_sync` = wall seconds - synchronized seconds), for
    /// a run that resumes after a restart (DESIGN.md D8a). `restore` turns them back.
    nlohmann::json save(double wall_minus_sync) const;
    static WorldQuestRun restore(const WorldEventCatalog& catalog, const nlohmann::json& saved, double wall_minus_sync,
                                 WorldQuestContext context);

private:
    struct ListContext {
        std::string who;     // on_join / on_leave: the player
        bool quiet = false;  // the on_start of an objective awake at quest start: no Toast (2.3.11)
    };

    /// The active instance of a quest; with `scope`, the one that SubQuest objective started first.
    QuestRun* find_active(uint64_t quest, uint64_t scope = 0);
    QuestRun& start_quest(uint64_t quest, WorldQuestEffects& fx, int parent = -1, uint64_t via = 0, int depth = 1);
    int index_of(const QuestRun& q) const;
    void run_list(QuestRun& q, uint64_t owner, Trigger trigger, const std::vector<WorldAction>& list,
                  const ListContext& lc, WorldQuestEffects& fx, int depth);
    void activate(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, bool quiet, WorldQuestEffects& fx, int depth);
    /// An objective that has just become active: its on_start (when `run_on_start`), then its stage (SubQuest).
    void begin_objective(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, bool quiet, bool run_on_start,
                         WorldQuestEffects& fx, int depth);
    void start_stage(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, WorldQuestEffects& fx, int depth);
    /// The active stages `objective` of `q` started expire.
    void stop_stages(const QuestRun& q, uint64_t objective, const std::string& why, WorldQuestEffects& fx);
    /// A stage ended: its SubQuest objective succeeds (completed) or fails (failed).
    void tell_parent(const QuestRun& stage, WorldQuestEffects& fx, int depth);
    void reset_objective(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, bool rerun_on_start,
                         WorldQuestEffects& fx, int depth);
    void deactivate_objective(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, WorldQuestEffects& fx);
    /// M4c: an objective that ends takes off what its lists put on, when its record says so.
    void cleanup(const QuestRun& q, const ObjectiveRun& s, WorldQuestEffects& fx);
    void add(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, uint32_t n, WorldQuestEffects& fx);
    bool succeed(QuestRun& q, ObjectiveRun& s, const std::string& why, WorldQuestEffects& fx, int depth);
    bool fail_objective(QuestRun& q, ObjectiveRun& s, const std::string& why, WorldQuestEffects& fx, int depth);
    void after_success(QuestRun& q, const WorldObjective& o, WorldQuestEffects& fx, int depth);
    void complete_quest(QuestRun& q, const std::string& why, WorldQuestEffects& fx, int depth);
    void fail_quest(QuestRun& q, const std::string& why, WorldQuestEffects& fx, int depth);
    void expire_quest(QuestRun& q, const std::string& why, WorldQuestEffects& fx, int depth = 1);
    void exit_quest(QuestRun& q, WorldQuestEffects& fx, int depth);
    /// Retires active root-owned spawn objectives (`on_start` ActivateSpawns + `on_success` empty DeactivateSpawns)
    /// that `stage_def` activated and tracked via DefendNPC when no other quest in the event tree tracks their sets
    /// and no action in the event tree explicitly ends them (#1798).
    void retire_stage_root_spawns(const WorldQuest& stage_def, WorldQuestEffects& fx);
    void settle_customs(WorldQuestEffects& fx);
    std::optional<bool> evaluate(const QuestRun& q, const WorldRequirement& r) const;
    std::optional<bool> evaluate(const QuestRun& q, const world::DialogueCriterion& c) const;
    bool has_tick_lists() const;
    /// Whether an objective timer runs in any active quest of the run (`ends_at`).
    bool timer_pending() const;
    /// When the quest's own Timeout ends it, as things stand: always for a stage only its Timeout ends
    /// (ends_only_on_timeout); with enforce_quest_timeout, only while no timer runs and nobody takes part (the safety
    /// net); else never.
    std::optional<double> quest_timeout_at(const QuestRun& q) const;
    /// What a GM's skip may succeed now, by quest index and objective, in the order it tries them.
    std::vector<std::pair<size_t, uint64_t>> skip_candidates() const;
    /// Whether succeeding it, on a copy of the run, completes the run or leaves it going with something counting.
    bool skip_goes_on(size_t quest_index, uint64_t objective) const;
    void say_once(const std::string& line, WorldQuestEffects& fx);
    /// Harbinger H0: whether the context leaves the objective of `quest` out (counted in left_out_asked_).
    bool left_out(uint64_t quest, uint64_t objective);
    std::string name_of(uint64_t quest, uint64_t objective) const;
    void begin(double now);
    void end(WorldQuestEffects& fx);

    const WorldEventCatalog* catalog_;
    uint64_t root_ = 0;
    WorldQuestContext context_;
    std::deque<QuestRun> quests_;
    double now_ = 0, next_tick_ = 0;
    std::set<std::pair<uint64_t, uint64_t>> ended_now_;  // objectives that ended in this input: a loop guard
    std::set<std::string> said_once_;
    size_t left_out_asked_ = 0;
    /// M4a: the quest settle_customs is sweeping (its index, -1 for none), and the completes_quest objectives that
    /// succeeded in that sweep: the quest completes once the sweep is done, not under the objectives after them. M4b
    /// review issue 2: once one has, a later completes_quest Custom of the sweep is not run (Kingfish's IdleReset).
    int sweeping_ = -1;
    std::vector<std::string> sweep_completions_;
};

}  // namespace aoc::dynamic_events
