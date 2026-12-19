#pragma once
// The world-event runtime (DESIGN.md 2.1, 2.3): the live runs, the GM's start, stop, skip, stage, fast-forward and
// status, and the server's hooks -- the tick, a connection's place, Leave Event, a disconnect, a death. It talks to
// the server only through `IDynamicEventSink` (runtime/dynamic_event_sink.h). Each run is one WorldQuestRun (the
// interpreter), with its slots in the spawn book and its players in the membership.
//
//  * One live run per place of an event (D2, revised 2026-11-23): a second start at a place is refused while a run of
//    the event holds it; its other places run at the same time. Retail keys a running global quest by its instance
//    GUID, linked to the timeslot that started it (client type layout
//    TimeslotsMap TMap<FGuid, FContentTimeslot>; :15626 FNarrativeQuestInstance.TimeslotGuid; :46766-46777
//    FGlobalNarrativeInstance.InstanceGuid; client type layout TrackedGlobalQuests keyed by that
//    GUID), and FNarrativeQuestV2 has no unique or max-instances field (structs.hpp:29146-29165): nothing limits an
//    event to one run. A place is the slot's location: two slots at one location (Deathroll Pond's two :05 slots,
//    Aeterna's Climb's :02 and :03) run one at a time there -- no retail rule says what two runs at one spot do, so this
//    is INFERRED and conservative. A run that holds its place in a long cooldown stage (The Loam Kings' 21300 s) keeps
//    its slot's later fires from starting a second run there: that is how the data's cooldown takes effect. A zoned
//    event (Lawless PvP) runs once per level zone (M4c), the Harbinger's Master once (its actors and Exterior are
//    realm-wide here).
//  * A start is refused, with the reason: the runtime is off (config/world-events.json `enabled`), the schedule is
//    off (unless the event is housekeeping), the event's mode is off, its tree needs an objective type M1 does not run,
//    its activation rule does not hold or its quest's `not_before` is ahead (both unless `force`), it is retail-
//    disabled (unless `force`), it stands creatures and the stand gate refuses, or it can never be done here -- a
//    required Kill objective counts only classes with no Blueprint (unless `force`; a forced start says so).
//  * The end of a run: every live creature retired, no stand of it accepted after, each participant gets the toast of
//    the outcome (Completed; Expired for an expiry, a failure or a stop) and the deletes, then the field-32 delete.
//    What is due is carried out before a join or a leave (a walk-out or Leave Event at the moment a timer runs out gets
//    the end, as a member); a leaver whose own on_leave ends the run is told too, with its Abandoned toast.
//  * The state file (runtime/event_state_file.h) is written after every change: world variables, open runs, the
//    resumable controllers, not_before. `load_state` at start-up closes the open runs ("closed by restart") and
//    resumes the controllers, fast-forwarded to now. M4c review: a closed run leaves the world variables as its root's
//    on_failure sets them (issue 1: Firebrand's Event_Firebrand_Active stayed 1 for good), as an expiry does; the
//    cooldown a closed run of a zoned event leaves (Lawless PvP) holds back its own level zone only (issue 2).
//    Harbinger H0 review (issue 2): the Harbinger's Master is not closed but resumed whole (`resume`): its quests with
//    their phase and locals, what its book stood or waited to stand (stood again), and the AreaMapVariables it set,
//    fast-forwarded to now as a controller is -- the realm day's one Harbinger (HarbingerLockout) is not lost to a
//    restart. One that cannot be resumed is closed as above, and its countdowns are never read as a cooldown (D8b).
//  * Every start, stage change, stand batch, respawn, death, retire, join, leave, toast and end is one log line with
//    the run id.
//
// M2 (DESIGN.md 3 M2):
//  * A stage quest has its own field-32 item: `stage_opened` for the stages an input started, then `stage_closed` for
//    those it ended (the new one first, as StoneGroove's pkt285 and pkt292).
//  * Each counting, visible Kill objective with markers (and not bDisableDynamicMarkers) has its circles in field 3
//    (runtime/event_markers.h), over its pool's live creatures (where each stands then) and first stands not up yet
//    (their points). A new objective's circles go at once and fields 2 + 4, with the deletes of the circles that
//    went, 0.4 s on: Grumpy Grem's boss marker came at 14788 ms (pkt1294) and the tracker with the wave's delete at
//    15190 ms (pkt1327). A change with no new circles sends the tracker and the deletes together, at once (pkt471).
//    Retail sent both bunches about 2 s after the kill that ended the wave; that wait is UNKNOWN and not made. The
//    circles are drawn once and kept as drawn while the objective counts: retail sent no field-3 change while Grem's
//    boss fought 21.3 m off its circle for 52 s, nor over 8 + 3 kills (M2 wire review, PROVEN); the 2 s check only
//    draws an objective that had no target before. A participant gets the circles after its join and their deletes
//    with its leave (INFERRED).
//  * A run closed by a restart while only timers of reward and Custom objectives counted (Arbor's 21600 s reward, its
//    chest and vendor standing) leaves its quest a not_before (D8b). So does Goblin's 600 s reward stage, its chest
//    standing, and an unscheduled legacy event idling in an all-Custom stage (HotSandsBoogie's 2400 s IdleReset, "0 >=
//    1"): kept on purpose (M3 part 1, A2). Such a stage ends on its timer alone -- a claim counts nothing (M3 SPEC A5),
//    a constant rule never holds -- and D2 refuses a start while the run lives, so the not_before is the time the
//    closed run would still have held the event: what retail, which closes no run by a restart, would block. A Custom
//    whose rule can hold makes the timer an upper bound (INFERRED; none in a scheduled event's cooldown stage).
//  * The schedule (runtime/event_scheduler.h): the slots of every housekeeping event, and of every retail event the
//    runtime runs whole (`scheduled_events`), are watched from the first tick, which reads their sets in one pass of
//    world-event-sets.json (a scheduled start reads nothing on the game loop). A housekeeping slot starts its event
//    whenever the runtime is on, whatever the schedule (D22). A retail slot starts its event when the schedule is
//    retail and neither it nor the event is paused. The retail events the runtime does not run yet are named in one
//    line at start-up, never per fire, and an event it runs but that can never be done here is not watched, with
//    one line of why (Arbor Overrun). A scheduled start that is refused is said when its reason changes, not at
//    each fire.
//  * A slot that fires while a run of its event holds its place is skipped (refused as running, said when the reason
//    changes), even when that run ends a moment later: retail's Arbor Overrun expired 1.9 s after its next slot and no
//    run followed (reference trace; event_runtime.cpp `scheduled_start`). A run that ends on its
//    timer just after its next slot each time (Anklebiters' 600 s wave every 10 minutes, Grem's 2400 s every 40) so
//    opens on every second slot. The back-to-back wait of M2 trial C-1 (our own trial) is gone, and with it the
//    state file's waiting slots. A slot that comes while a cooldown a restart left (D8b) still holds is refused too.
//
// M3, the reward (DESIGN.md D18; M3 SPEC 0, 6 R1-R8), while config/world-events.json `reward_chests` is on:
//  * The roll: each quest instance that names reward tables is rolled once, at its start (runtime/event_reward.h: its
//    t365 level, the catalog's tables, the operator file's reward_node_xp), one log line. Field 2 of every viewer
//    shows it from the first send (`quest_reward`: the viewer's copy, the same GUIDs every call).
//  * The reward stage: a ContainerReward objective that becomes active (WorldQuestEffects::reward_stages) gives each
//    contributing participant of that moment their copy, once per quest instance (a second ContainerReward of the same
//    instance, as three legacy quests have, gives nothing again: the roll and its GUIDs are the instance's), and once
//    per character (the sink's `character_of`; EventRun::quests_given_to), so a relog on a new connection is not given
//    it again and gets no store. Active contribution (`EventRun::contributors` / `contributor_characters`) is recorded
//    on kill credit (`note_death`), counted deeds (`note_deed`), and combat actions against event creatures
//    (`note_contribution`: damage, pet strikes, threat/taunt, and healing combatants fighting an event creature), so
//    AFK bystanders in the EventArea receive nothing while relogged contributors keep eligibility by character id;
//    explicit GM `!worldevent stage`/`skip` jumps bypass the contribution check for testing. The copy goes in their reward
//    store (EventRewardStore) and to the sink (`reward_given`: the 240, the XP), one log line each. A player who joins
//    later, never contributed, or presses the chest without being given, has nothing in it (INFERRED from the Goblin
//    join capture).
//  * The chest stands as the objective's own ActivateSpawns stands it (the spawn book: an object). A press is decided
//    by runtime/event_chest.h (230 cm, its objective counting, its run open, alive, not within 0.9 s of the last);
//    it opens the presser's own store, empty or not, and uses nothing up (`open_chest`). A take empties one slot
//    (`take_reward`), through the chest whose press opened the window: it still stands and the taker is within its
//    MaxRewardAccessDistance (`reward_access_refusal`; M3 integration review F2); one the backpack refused goes back
//    (`put_back_reward`). A claim counts nothing: the stage ends on
//    its timer alone (bSucceedOnTimeout, bCompletesQuest), and the 80 untimed legacy ones never do (M4). With
//    reward_chest_claimed "hide" (the default) the chest is kept from a viewer who has taken all they were given
//    (`chest_hidden_from`, runtime/event_chest.h): the relay closes it on their connection and opens it there no more.
//    Once a take has settled (`settle_take`, which names the runs whose chest goes), `note_reward_claimed` keeps their
//    character in each run it took from, and the character decides: a relog keeps it gone, and another character on
//    the same connection (whose store is the last one's) still sees it.
//  * The end: the chest goes with the rest at the run's close, and nothing of the run stands after. What a store
//    still holds is dropped (reward_unclaimed "drop", the default) or given to the backpack ("backpack") through the
//    sink, one log line per player; retail's rule is UNKNOWN (R8). The stores are in memory: a restart closes the run
//    and they go with it (no table holds them; no migration).
#include "features/dynamic_events/data/event_types.h"
#include "features/dynamic_events/data/world_event_catalog.h"
#include "features/dynamic_events/data/world_event_config.h"
#include "features/dynamic_events/data/world_event_sets.h"
#include "features/dynamic_events/harbinger/harbinger_actors.h"
#include "features/dynamic_events/harbinger/harbinger_rules.h"
#include "features/dynamic_events/runtime/dynamic_event_sink.h"
#include "features/dynamic_events/runtime/event_chest.h"
#include "features/dynamic_events/runtime/event_markers.h"
#include "features/dynamic_events/runtime/event_membership.h"
#include "features/dynamic_events/runtime/event_reward.h"
#include "features/dynamic_events/runtime/event_scheduler.h"
#include "features/dynamic_events/runtime/event_spawn_book.h"
#include "features/dynamic_events/runtime/event_state_file.h"
#include "features/dynamic_events/runtime/world_quest.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::dynamic_events {

/// One live run, as the sink sees it.
struct EventRun {
    uint64_t id = 0;
    const WorldEvent* event = nullptr;
    const WorldQuest* quest = nullptr;  // the root
    const WorldSlot* slot = nullptr;
    const WorldLocation* location = nullptr;
    std::string slot_key;
    Vec3 centre;                // the zone's centre: the place's map point (else its origin), moved by `shift`
    Vec3 shift;                 // `here`: the GM's point minus the place's
    double radius_cm = 20000;   // the slot's marker radius
    uint64_t wire_location = 0; // the location id field 32 carries
    uint64_t level_zone = 0;    // M4c: its slot's area_level_zone, where its AreaMapVariables live (0: none)
    uint64_t place = 0;         // D2: the place it holds (EventRuntime::place_of; 0: the event's one run)
    /// Set as it ends, before IDynamicEventSink::run_closed: whether it was won (the end line's "won" / "lost": a run
    /// that completed through its own failure path is lost; event_runtime.cpp `ending_of`, INFERRED from the names).
    std::optional<bool> won;
    bool hidden = false;          // no title: a controller, no toast and no tracker
    bool hidden_cooldown = false; // #1919: post-event hidden cooldown (e.g. Lawless PvP Phase 3) -- no map circle or participants
    bool resumable = false;       // a spawn-less hidden controller (D8a)
    double started_at = 0;      // synchronized seconds
    std::shared_ptr<const WorldEventSets> sets;
    std::unique_ptr<WorldQuestRun> quest_run;
    /// #1071: a t361 world spawn group stands in the world once. `groups_stood`: the groups this run stood, each with
    /// the set it stood from it; `borrowed_sets`: the sets this run did not stand because another run had their group
    /// up already -- that run's creatures count for this run's kills too (EventRuntime::note_death).
    std::map<uint64_t, uint64_t> groups_stood;
    std::set<uint64_t> borrowed_sets;
    /// Harbinger H1: the Exterior group (t361) whose creatures this run stood itself -- its book's slots owned by (the
    /// root, the group) -- or 0. `exterior_all_day`: it counts the all-day Exterior's (exterior_always_on) instead, its
    /// sets in `borrowed_sets`. `exterior_retired`: harbinger_exterior p0 took its own down once it was past P0, or
    /// off (or p0 past P0) took down what a resume's book brought back.
    uint64_t exterior_group = 0;
    bool exterior_all_day = false, exterior_retired = false;
    /// Harbinger H3a: what the Master's ExecuteNPCBlueprintFunction actions set on the Void Gate, the sky's VFX and the
    /// lobby doors (harbinger/harbinger_actors.h). State only: nothing stands for them and nothing is sent. Saved with the
    /// Master's `resumed_runs` row; back to the defaults as the run ends.
    harbinger::ActorState actors;

    // M2 (DESIGN.md 2.3.10): the marker circles the participants hold, by objective, and the stage change's second
    // half while it waits.
    struct Markers {
        uint64_t quest = 0;
        std::vector<MarkerCluster> circles;
    };
    std::map<uint64_t, Markers> markers;  // as drawn, once, when the objective first had a target
    double markers_checked_at = 0;
    std::optional<double> flush_at;      // fields 2 + 4 and the deletes of `flush_gone` go then
    std::vector<uint64_t> flush_gone;
    /// The success tick: the stage instances (QuestRun::guid) whose outcome row the tracker shows (WorldQuest::outcome,
    /// EventRuntime::show_outcomes). Not saved: a restart closes the run.
    std::set<EventGuid> outcome_shown;

    // M3: the rolls, by the quest instance's index in quest_run->quests(); each player's reward store (keyed by
    // character id when sink_.character_of(key) is present so unclaimed rewards survive relog, else by connection
    // key); when each connection last opened a chest of the run (BusyTime).
    std::map<size_t, EventQuestReward> rewards;
    std::map<std::string, EventRewardStore> reward_stores;
    std::map<std::string, double> chest_opened_at;
    // The characters (their ids, not the connection keys) that took all they were given (note_reward_claimed): whom
    // the chest is kept from, over a relog too, while their store holds nothing. It goes with the run.
    std::set<std::string> rewards_claimed_by;
    // The quest instances (index in quest_run->quests()) each character (its id, IDynamicEventSink::character_of) was
    // given at a reward stage, on whichever connection: guards against duplicate grants across relogs.
    std::map<std::string, std::set<size_t>> quests_given_to;
    // The connections that took a stack of the run since their take last settled (take_reward, settle_take).
    std::set<std::string> takes_unsettled;
    // Connection keys and character ids (IDynamicEventSink::character_of) that actively contributed to this run
    // (killed, damaged, taunted, healed a combatant fighting an event creature, or credited a deed). Gated at
    // reward_stage so AFK bystanders in the EventArea receive no completion rewards; relogs keep eligibility by
    // character id.
    std::set<std::string> contributors;
    std::set<std::string> contributor_characters;
    // M4b (DESIGN.md 2.3.9): the DefendNPC objectives held -- nothing they defend can stand, or they name no set -- with
    // why, said once at the start; and when the trackers were last asked (once a second, and at each death).
    std::map<uint64_t, std::string> held;
    double defend_checked_at = 0;
    // M4c: what the run put on its participants, in the order it did -- an effect or an alignment, the objective whose
    // list put it on (its quest instance's index in quest_run->quests(), the objective; 0: the quest's own list), and
    // whether the server took it (false: kept here only, nothing to take off) -- and the lines said once a run.
    struct Grant {
        std::string key;
        uint64_t effect = 0, alignment = 0;
        size_t quest_index = 0;
        uint64_t objective = 0;
        bool taken = false;
    };
    std::vector<Grant> grants;
    std::set<std::string> said_once;
    std::set<std::string, CaseLess> area_set;  // the AreaMapVariables of its level zone it set
};

class EventRuntime {
public:
    struct Options {
        std::filesystem::path populations_dir;  // where world-event-sets.json is
        std::filesystem::path state_path;       // empty: no state file
        uint64_t seed = 0x5eed;
    };
    EventRuntime(const WorldEventCatalog& catalog, WorldEventConfig config, IDynamicEventSink& sink, Options options);

    struct Result {
        bool ok = false;
        std::string message;
        uint64_t run = 0;
    };
    struct StartOptions {
        int place = 0;            // 1-based slot of a multi-slot event; 0: the first
        std::optional<Vec3> here; // centre the event on this point (a test aid, logged)
        bool force = false;
        std::string by;           // the GM, for the log
        bool scheduled = false;   // the schedule's start: a refusal is not logged here (the schedule says it once)
        /// Harbinger H0: the region word a GM names the Master's region with (jun, san, tur and their names;
        /// harbinger/harbinger_rules.h). A GM's start of the Master needs one; any other event refuses one.
        std::string region;
    };
    enum class StopHow { Expire, Complete, Fail };

    // ---- start-up ----
    void load_state();
    void save_state();

    // ---- GM ----
    /// M4c: an event with no calendar slot starts at its place (WorldEvent::place, Skla'Risha's); one whose activation
    /// reads an AreaMapVariable (Lawless PvP) runs once per level zone of its places (D2's per-zone key, INFERRED).
    Result start(std::string_view name, const StartOptions& options);
    // Not `= {}` above: GCC refuses a default argument of a nested struct with default member initializers while the
    // class is still incomplete (MSVC takes it); a body here is read once the class is complete.
    Result start(std::string_view name) { return start(name, StartOptions{}); }
    /// `name` in stop, skip, stage, fast_forward and despawn_all: an event with one live run, or (M4c) a run number.
    Result stop(std::string_view name, StopHow how = StopHow::Expire, std::string_view by = {});
    Result skip(std::string_view name, std::string_view by = {});
    /// `which`: a 1-based objective number of the root, or an objective's name or text. Harbinger H0: for the Master
    /// also a phase word (p0, p1, p2, p3, victory), which succeeds the phase the run is in, and the next, in turn, up
    /// to that phase (never back); a number or name of an objective it leaves out is refused. Harbinger H0b: P2 and P3
    /// stand only the run's region's commander and lobbies (the region filter, WorldEventSets::admits), so no stage
    /// needs force any more (H0 review issue 1's gate is gone).
    Result stage(std::string_view name, std::string_view which, std::string_view by = {});
    Result fast_forward(std::string_view name, double seconds, std::string_view by = {});
    /// `actor_id` is taken by value: the server hands its own actor map's entry, which `retire` erases (trial F2).
    Result despawn(std::string actor_id, std::string_view by = {});
    Result despawn_all(std::string_view name, std::string_view by = {});
    std::vector<std::string> status(std::string_view name = {}) const;
    std::vector<std::string> list(std::string_view text = {}) const;
    std::vector<std::string> info(std::string_view name) const;

    // ---- the schedule (DESIGN.md 2.4, D22, D25; M2) ----
    /// The events the schedule starts by itself: those the runtime runs whole (M1 + M2). A later milestone adds to it.
    static const std::vector<std::string>& scheduled_events();
    /// 'retail' (every scheduled event of mode retail on its retail cron), 'manual' (GM starts only) or 'off'
    /// (nothing but housekeeping, and no GM start). From config/world-events.json `schedule`; a GM's change lasts until
    /// the server restarts (it is not kept in the state file: the operator file is the place to keep a mode).
    Result set_schedule(std::string_view mode, std::string_view by = {});
    const std::string& schedule() const { return schedule_; }
    /// The world bosses' switch (the live rate `world_bosses`, the server hands it over every tick; on at the start). Off: `start`
    /// refuses a world-boss event, scheduled or by a GM, and the runs of them going stop (StopHow::Expire) now, one log line each;
    /// on: they may start again, nothing else changes. Housekeeping controllers (the Firebrand lockout) are not world-boss events.
    /// Called with the state it already has, it does nothing.
    void set_world_bosses(bool on, std::string_view by = {});
    bool world_bosses() const { return world_bosses_on_; }
    /// Whether `event_name` names a world-boss event: retail names its world-boss quests with `WorldBoss`
    /// (design/world-events.json: zLegacy_WorldBoss_Firebrand_Red_Dragon, zLegacy_WorldBoss_Sklarisha_The_Mother_of_Pain), any case.
    static bool is_world_boss_event(std::string_view event_name);
    /// Holds the retail schedule's starts, of every event (empty name) or one; housekeeping goes on, and a housekeeping
    /// controller named alone is refused (D22). Kept in the state file over a restart. With the runtime off: refused.
    Result pause(std::string_view name = {}, std::string_view by = {});
    Result unpause(std::string_view name = {}, std::string_view by = {});
    bool paused(std::string_view name = {}) const;
    /// The watched slots and their next fires, for `!worldevent schedule` (one line each).
    std::vector<std::string> schedule_lines(std::string_view name = {}) const;
    const EventScheduler* scheduler() const { return scheduler_ ? &*scheduler_ : nullptr; }

    // ---- the server's hooks ----
    /// The success tick: how long a stage with an outcome row (WorldQuest::outcome) runs before the tracker shows that
    /// row succeeded or failed (config/world-events.json `outcome_title_rows`). After the block that adds the stage, so
    /// that the client sees a change; retail's own next touch of a fresh stage came 1.4-2.0 s after it opened (field
    /// 32's participants, PROVEN 4 times). The value is INFERRED.
    static constexpr double kOutcomeRowDelayS = 1.5;
    void tick();
    void settle(const std::string& key, double x, double y, bool alive, std::optional<double> z = std::nullopt);
    /// Leave Event (951) for an instance guid. True when the guid is one of a run's (the caller then does not hand
    /// it to the caravans), whether or not the player was a member.
    bool leave_request(const std::string& key, const EventGuid& instance);
    void disconnect(const std::string& key);
    /// A death. `credited`: the participant keys of its killer and damagers. True when the actor was an event
    /// creature. M4b: a DefendNPC objective tracking it is asked at once, whoever killed it (DESIGN.md 2.3.9).
    bool note_death(const std::string& actor_id, const std::vector<std::string>& credited);
    /// M4b: a participant's act that a TurnIn, UseAbility, Dialogue or Gather objective counts -- `key` turned in `n` of
    /// item `id`, used ability `id`, spoke with the NPC of population instance `id`, or harvested through gathering
    /// interaction `id` (or gathered item `id`). Each live run `key` is a member of counts it on each counting objective
    /// of `type` whose filter names it (a filter that names nothing: any). True when any did. The server reports
    /// harvests (Gather); no server path reports a turn-in, an ability or a dialogue to the runtime yet, so a required
    /// objective of those makes its event one that can never be done here (cannot_be_done).
    bool note_deed(const std::string& key, WorldObjectiveType type, uint64_t id, uint32_t n = 1);
    /// A combat contribution against `actor_id` (damage, pet strike, threat/taunt, or healing a combatant fighting it):
    /// records `key` as a contributor on `actor_id`'s live run (and any run borrowing its set) when `key` is a member.
    void note_contribution(const std::string& actor_id, const std::string& key);

    // ---- Harbinger H5b2: a commander's Void Wardens ----
    /// `summoner` (a live creature of a run: a commander at its health step) calls up `what` at each of `spots` through
    /// its run's spawn book (EventSpawnBook::summon): they stand at the next tick, go with the run's close, their
    /// owner's stage, and their summoner (`retire_summoned`; its death and a GM's despawn of it here), and never stand
    /// again. `approximations` are said once in the run. Refused, with why: config/world-events.json harbinger_wardens
    /// or harbinger_commander_kits off, or the summoner no live creature of an open run. One log line either way.
    Result summon(const std::string& summoner, const EventSummon& what, const std::vector<EventSpot>& spots,
                  const std::vector<std::string>& approximations = {});
    /// How many of what `summoner` called up are up or still to stand (EventSpawnBook::summoned).
    size_t summoned(const std::string& summoner) const { return book_.summoned(summoner); }
    /// What `summoner` called up goes -- its leash, its death, a GM's despawn of it -- each live one retired through
    /// the sink, one log line with `why` when any went. How many went (up or still to stand).
    size_t retire_summoned(const std::string& summoner, std::string_view why);

    // ---- M3: the reward and its chest ----
    /// What a roll reads besides the catalog's reward tables and the operator file's reward_node_xp: the stat formulas
    /// (null: an XP formula is not evaluated, said), the item definitions and the glint tiers (the server's loaded
    /// design; EventRewardDesign in the tests). Set before the first start; a roll made before has none of it.
    void set_reward_design(const stats::StatDesignData* stats, const items::ItemDefinitionCatalog* items,
                           std::vector<items::GlintTier> glint);
    struct ChestOpen {
        ChestRefusal refusal = ChestRefusal::NotChest;
        std::string why;   // the refusal's words, or empty
        uint64_t run = 0;  // the chest's run
        /// None: the presser's own store, slot by slot (empty slots: taken), maybe none at all.
        std::vector<std::optional<EventRewardStack>> slots;
        double max_reward_distance_cm = 0;  // MaxRewardAccessDistance (INFERRED: how far the window stays usable)
    };
    /// A press of `actor_id` (the relay's 78) by `key`: `at` where the player is (nothing: not known), `dead`, and
    /// whether the chest is open to that connection. One log line, opened or refused.
    ChestOpen open_chest(const std::string& key, const std::string& actor_id, std::optional<Vec3> at, bool dead,
                         bool open_here = true);
    /// Where a take comes from (M3 integration review F2): the chest whose press opened the reward window (the relay
    /// keeps it per connection; empty: no press opened one) and where the taker stands (nothing: not known).
    struct RewardAccess {
        std::string chest;
        std::optional<Vec3> at;
    };
    /// Why a take through `via` is refused, or nothing. The window was opened by `key`'s own press of a reward chest
    /// that still stands in a run still open, and `key` stands within that chest's MaxRewardAccessDistance (20000 cm,
    /// measured as a press is; its use is INFERRED: how far the window ActionResponse_OpenRewardContainer opens stays
    /// usable). Through it any of `key`'s stores may be taken from: retail's reward storage is one per pawn.
    std::optional<std::string> reward_access_refusal(const std::string& key, const RewardAccess& via) const;
    /// A take (the relay's 809 Fill) of slot `slot` of `key`'s store in run `run`, through `via`: the stack, now out of
    /// the store; nothing when `via` is refused (reward_access_refusal), the slot is empty or there is no such store
    /// (the run ended). One log line.
    std::optional<EventRewardStack> take_reward(const std::string& key, uint64_t run, size_t slot,
                                                const RewardAccess& via);
    /// A take the backpack could not hold goes back to its slot. False when the run or the slot is not there for it.
    bool put_back_reward(const std::string& key, uint64_t run, size_t slot, const EventRewardStack& stack);
    /// `key`'s store in run `run`, or null.
    const EventRewardStore* reward_store(const std::string& key, uint64_t run) const;
    /// Whether `key` has taken all it was given in run `run`: nothing when the run or `key`'s store there is not there;
    /// false while the store holds a stack, or when it was given none.
    std::optional<bool> reward_claimed(const std::string& key, uint64_t run) const;
    /// After a take has settled (what the bags refused put back): when `key`'s store in `run` is claimed, its character
    /// `character` is noted in the run (EventRun::rewards_claimed_by). True when it was noted now; false when it was
    /// already, the store is not claimed, `character` is empty or there is no such run.
    bool note_reward_claimed(const std::string& key, const std::string& character, uint64_t run);
    /// After a take has settled (what the bags refused put back): each run `key` took a stack of since its last settle
    /// notes `character` when `key` has taken all it was given there (note_reward_claimed). The runs whose chest is now
    /// kept from `key` (chest_hidden_from), for the relay to close there; none with "stay". A take that did not settle
    /// (the bags threw, all of it put back) settles with the next.
    std::set<uint64_t> settle_take(const std::string& key, const std::string& character);
    /// reward_chest_claimed "hide": whether run `run`'s chest is kept from connection `key`, whose character is
    /// `character` (empty: none known) -- decide_chest_hidden on the run's note of `character` and `key`'s store (the
    /// store alone when no character is known). False when the run is not there, and always with "stay".
    bool chest_hidden_from(const std::string& key, const std::string& character, uint64_t run) const;
    /// Field 2's reward for a viewer: `key`'s copy of the roll of `quest` (an instance of `run`'s), or nothing.
    std::optional<EventPlayerReward> quest_reward(const EventRun& run, const QuestRun& quest, std::string_view key) const;

    // ---- views ----
    const EventRun* run(uint64_t id) const;
    const EventRun* live_run_of(std::string_view event_name) const;
    /// `!event <region>` (DESIGN.md R12): the live run those placements would double -- one whose event the region's
    /// name holds (`WS_Temp_EventWorldSpawn_GoblinGraverobbers`), or whose zone holds one of the points. Nothing when none.
    const EventRun* run_doubled_by(std::string_view region, const std::vector<std::pair<double, double>>& points) const;
    std::vector<const EventRun*> live_runs() const;
    int64_t world_variable(std::string_view name) const;
    void set_world_variable(std::string_view name, int64_t value, std::string_view by = {});
    /// Every world variable set so far, by an event or a GM (`!worldvar list`); one never set reads 0.
    const std::map<std::string, int64_t, CaseLess>& world_variables() const { return world_variables_; }
    std::optional<double> not_before_wall(uint64_t quest) const;
    /// M4c review issue 2: what holds a start of the quest back in level zone `zone`: its own not_before, or the one a
    /// closed run of that level zone left (an event that runs once per level zone: Lawless PvP), the later.
    std::optional<double> not_before_wall(uint64_t quest, uint64_t zone) const;
    /// M4c: a level zone's AreaMapVariable, as the runs there set it (0: never set). In memory only: a restart closes the
    /// run that set it, and nothing else would set it back.
    int64_t area_variable(uint64_t zone, std::string_view name) const;
    const std::map<uint64_t, std::map<std::string, int64_t, CaseLess>>& area_variables() const { return area_variables_; }
    const EventSpawnBook& book() const { return book_; }
    const EventMembership& membership() const { return membership_; }
    const WorldEventConfig& config() const { return config_; }
    const WorldEventCatalog& catalog() const { return *catalog_; }
    /// How many times world-event-sets.json was read (the schedule's events: once, together, at its first tick).
    size_t sets_reads() const { return sets_.reads(); }
    /// Harbinger H1: the spawn book's run that holds the all-day Exterior (exterior_always_on) -- no run of the
    /// runtime's: no quest, no members; its creatures' kills count for the live Harbinger of their region.
    static constexpr uint64_t kAllDayExteriorRun = 0;
    /// The all-day Exterior's slots queued, by region code; empty until it has been stood (the first tick the stand
    /// gate allows, with exterior_always_on).
    const std::map<std::string, size_t, CaseLess>& all_day_exterior() const { return all_day_; }

private:
    const WorldEvent* resolve(std::string_view name, Result& result) const;
    /// D2: the place a run of `event` at `slot` holds -- the slot's location (two slots at one location share it), the
    /// event's own place when it has no slot, the level zone for a zoned event (its activation reads an AreaMapVariable,
    /// M4c), and 0 for the Harbinger's Master (one run of it).
    uint64_t place_of(const WorldEvent& event, const WorldSlot* slot) const;
    uint64_t place_of_slot(const WorldEvent& event, std::string_view slot_key) const;
    /// D2: the live run of the event that holds `place`, or null.
    EventRun* live(const WorldEvent& event, uint64_t place);
    bool zoned(const WorldEvent& event) const;
    /// A slot's event and place (place_of), as a key: the schedule says a refusal once per place.
    std::string place_key(const WorldEvent& event, std::string_view slot) const;
    /// The live run a GM command names: a run number, or an event with one live run; else nothing, and why.
    EventRun* named_run(std::string_view name, Result& result);
    WorldQuestContext context_for(uint64_t run, std::string_view event, uint64_t zone);
    /// M4c: one GrantOp carried out -- through the sink, kept in the run's grants -- and grants taken off.
    void grant(EventRun& run, const GrantOp& op);
    void release(EventRun& run, const std::function<bool(const EventRun::Grant&)>& which, const std::string& why);
    void say_once(EventRun& run, const std::string& line);
    void record_contributor(EventRun& run, const std::string& key);
    void apply(uint64_t run, WorldQuestEffects& fx, bool require_contribution = true);
    void finish(uint64_t run, RunOutcome outcome);
    void leave_run(EventRun& run, const EventMembership::Change& change);
    /// Timers, ticks and timeouts due by `t`, carried out: one run, or all (the tick, and before any membership change).
    void catch_up(uint64_t run, double t);
    void catch_up_all(double t);
    std::optional<bool> activation_holds(const WorldQuest& quest, uint64_t zone) const;
    double now() const { return sink_.synchronized_seconds(); }
    double wall_offset() const { return sink_.wall_seconds() - sink_.synchronized_seconds(); }
    void say(const EventRun* run, const std::string& line);
    std::string stage_text(const EventRun& run) const;
    std::optional<double> cooldown_end(const EventRun& run) const;
    /// Why a run of the event can never be done on this server, or nothing: a required Kill objective (not optional,
    /// not one its timer completes) whose pool holds no entry of a class with a Blueprint. Nothing it counts can stand
    /// (the relay refuses such a class), so its count stays at 0 and the run fails on the timer (runtime and
    /// integration reviews F1: Arbor Overrun's first wave, 12 ProgE_0005_Smashable_C egg clutches).
    std::optional<std::string> cannot_be_done(const WorldEvent& event, const WorldEventSets& sets) const;
    // M4b: DefendNPC (DESIGN.md 2.3.9).
    /// The event's DefendNPC objectives that are held -- they name no set, or none of their sets has an entry of a
    /// class with a Blueprint -- each with why. Harbinger H0: and the Master's optional Interact objectives (its three
    /// P3 lobby chests, which no server path opens). The Master's left-out objectives and quests are not looked at.
    std::map<uint64_t, std::string> held_trackers(const WorldEvent& event, const WorldEventSets* sets) const;
    /// What the run's DefendNPC objectives track now (nothing for a held one).
    WorldQuestRun::DefendCensusFn defend_census(const EventRun& run);
    std::optional<std::string> variable_never_holds(const WorldEvent& event) const;
    /// The run's area from its event's legacy EventTracker shapes (EventArea::of_trackers) at the legacy origin -- the
    /// slot's first spawn socket or t361 group, else `centre` -- with `place_area`'s marker circle, when it holds at least as many of the creatures its
    /// placements for `slot` stand as `place_area` does; else no area (the place's is kept). `line` says which, for
    /// the start's log and `info`.
    struct TrackerArea {
        std::optional<EventArea> area;
        std::string line;
    };
    TrackerArea tracker_area(const WorldEvent& event, const WorldSlot* slot, const WorldEventSets* sets,
                             const Vec3& centre, const EventArea& place_area) const;
    /// Harbinger H0: `stage <master> <phase word>` (stage's doc above).
    Result harbinger_phase(EventRun& run, std::string_view which, std::string_view by);
    /// Harbinger H0 review (issue 2): a saved Master run resumed at start-up (load_state). Nothing when it was resumed;
    /// else the row to close it by, as an open run of the state file.
    std::optional<EventStateRun> resume(const EventStateResumed& saved);
    /// Asks the run's trackers (WorldQuestRun::defend) and carries out what it did.
    void check_defence(uint64_t run, double t);
    // Harbinger H1: the Exterior (harbinger/harbinger_rules.h).
    harbinger::ExteriorMode exterior_mode() const;
    /// exterior_always_on, and harbinger_exterior not off.
    bool all_day_wanted() const;
    /// The run's region's Exterior, at its start or a resume (`when`): stood in its own book, or, with the all-day
    /// Exterior, counted from it (its sets borrowed). Nothing with harbinger_exterior off (said once). At a resume the
    /// switch holds for what the book brought back (H1 review): off, or p0 past P0, retires it; half retires every
    /// second placement of one saved under all; all, or p0 in P0, stands the placements one saved under half lacks.
    /// What it did, in a sentence for the GM's answer.
    std::string stand_exterior(EventRun& run, std::string_view when);
    /// Its own Exterior goes once harbinger_exterior no longer wants it (p0: past P0), or, the all-day Exterior standing
    /// (a resume), at once; its kills are borrowed then.
    void settle_exterior(EventRun& run);
    /// Harbinger H1 finish: the PLAN's rule -- every approximation is logged once a run with `Approximation:` -- for the
    /// two load fallbacks that change what stands: half (every second placement) and p0 (retired past P0).
    void exterior_mode_said(EventRun& run);
    /// exterior_always_on: all three regions' Exterior, once, in the book's run kAllDayExteriorRun, at the first tick the
    /// stand gate allows; a live Harbinger then counts its region's.
    void stand_exterior_all_day();
    /// `status`'s Harbinger part: the region, the phase, P0's assault and the Exterior's creatures (a despawned one
    /// apart: it never stands again).
    std::string harbinger_status(const EventRun& run) const;
    /// Harbinger H1 finish: in the warning or P0, when the run's own Exterior has no creature up, none still to stand
    /// and none waiting to stand again (a GM despawned it, or all of it), what to tell the GM -- P0's bar cannot fill,
    /// go on with `stage harbinger p1`; empty otherwise (another event, all day, retired, or past P0).
    std::string exterior_spent(const EventRun& run) const;
    /// Harbinger H5a: P2_Slay counting with its commander down for good -- dead from a death no participant killed or
    /// hurt, or despawned (NoRespawn: nothing stands it again) -- what to tell the GM: P2 fails at its timer, go on
    /// with `stage harbinger p3`; empty otherwise (another event, not counting, the commander up or still to stand).
    std::string commander_spent(const EventRun& run) const;
    // Harbinger H8a: P3's Blood Hoard chests (harbinger/harbinger_rules.h `ChestMode`).
    harbinger::ChestMode chest_mode() const;
    /// A Blood Hoard chest's stand, before the sink has it: harbinger_chests off downs its slot (said once a run) and
    /// returns false; otherwise it names the class the server opens it as (EventStand::open_class_path) and says the
    /// mode's approximation once a run.
    bool ready_blood_hoard(EventStand& stand);
    /// Whether one of the Master's three Chest objectives draws its chest's circle though it is hidden
    /// (harbinger_chest_markers, and the chests stand).
    bool chest_markers(const EventRun& run, uint64_t objective) const;
    /// The start's words on the chests: what they stand as, the circle, and that nothing opens them.
    std::string chests_line() const;
    std::map<std::string, size_t, CaseLess> all_day_;  // region -> the all-day Exterior's slots queued
    bool all_day_said_ = false;                         // its stand refusal, said once
    bool all_day_given_up_ = false;                     // no Master or no sets: said once, never tried again

    // M2: markers and the stage change (DESIGN.md 2.3.10).
    /// #1919: detects when a visible run has entered an internal post-event hidden cooldown (all active objectives
    /// hidden, none a reward/chest objective, at least one prior objective completed, no live or pending spawns).
    /// Closes membership and clears the field-32 map circle while keeping the run alive internally until its cooldown ends.
    bool settle_hidden_cooldown(EventRun& run);
    /// The circles of each counting, visible Kill objective with markers: those drawn already as they were, a new
    /// one's drawn now; one with no target is there, empty. Harbinger H8a: and each counting Chest objective of the
    /// Master's, hidden as it is, at the chest its own on_start stood (`chest_markers`).
    std::map<uint64_t, EventRun::Markers> wanted_markers(const EventRun& run);
    /// Sends what changed in the circles: a new objective's, and the deletes of those that stopped counting.
    /// `with_tracker`: fields 2 + 4 changed too. A new objective's circles go now and the tracker 0.4 s on (a stage
    /// change: pkt1294 then pkt1327); otherwise the tracker goes now with the deletes.
    void publish(EventRun& run, bool with_tracker);
    void send_tracker(EventRun& run, const std::vector<uint64_t>& gone);
    void flush_due(double t);
    /// The success tick: each open stage with an outcome row that has run kOutcomeRowDelayS is marked shown (one log
    /// line) and its run's tracker goes again, field 4 alone; a stage flush still pending carries it instead.
    void show_outcomes(double t);

    // M3: the reward.
    enum class RewardGrantResult { Given, AlreadyHad, SkippedNoContribution };
    /// Stable key for EventRun::reward_stores: character id when known (persists across relog), else connection key.
    std::string reward_owner_key(const std::string& key) const;
    RewardGrantResult grant_reward_to_member(EventRun& run, size_t quest_index, uint64_t objective,
                                             const std::string& key, bool require_contribution, bool log_skip = true);
    /// Grants any currently active ContainerReward stage to a returning contributor who missed the stage trigger
    /// (e.g. died and respawned outside the event area right before the final kill landed).
    void grant_active_rewards_on_join(EventRun& run, const std::string& key);
    void roll_reward(EventRun& run, size_t quest_index);
    void reward_stage(EventRun& run, size_t quest_index, uint64_t objective, bool require_contribution = true);
    void end_rewards(EventRun& run);

    // M2: the schedule.
    void ensure_scheduler();
    void run_schedule();
    /// A slot's start, if the event's mode and the pauses let it; a refusal is said when its reason changes.
    void scheduled_start(const WorldEvent& event, const EventScheduler::Fire& fire, const std::string& by);
    nlohmann::json schedule_state() const;

    const WorldEventCatalog* catalog_;
    WorldEventConfig config_;
    IDynamicEventSink& sink_;
    Options options_;
    mutable WorldEventSetsCache sets_;  // a cache: `info` reads through it too
    EventSpawnBook book_;
    EventMembership membership_;
    std::optional<EventStateFile> state_file_;
    std::map<uint64_t, std::unique_ptr<EventRun>> runs_;
    std::map<std::string, int64_t, CaseLess> world_variables_;
    std::map<uint64_t, std::map<std::string, int64_t, CaseLess>> area_variables_;  // M4c: level zone -> its variables
    std::map<uint64_t, double> not_before_;  // quest -> wall seconds
    /// M4c review issue 2: (quest, level zone) -> wall seconds: a cooldown a restart left for one level zone of an event
    /// that runs once per level zone (zoned). Keyed by the quest alone, Lawless PvP's run closed in Combat in Riverlands
    /// held all five level zones back for up to 7200 s.
    std::map<std::pair<uint64_t, uint64_t>, double> zone_not_before_;
    /// The not_before that holds `event` back at `place` (place_of): the quest's own, and for a zoned event its level
    /// zone's. ponytail: a cooldown a restart left (D8b) holds every place of a non-zoned event, not only the closed run's
    /// (the open-run row keeps no place); key it by place once a multi-place event has a cooldown stage.
    std::optional<double> not_before_for(const WorldEvent& event, uint64_t place) const;
    EventRewardInputs reward_inputs_;         // M3: the design a roll reads (set_reward_design)
    uint64_t next_run_ = 1;
    bool dirty_ = false;
    bool write_failure_said_ = false;
    /// The leave being carried out (leave_run), out of the membership already: an end it causes tells it too.
    const EventMembership::Change* leaving_ = nullptr;

    std::string schedule_;                 // retail, manual, off
    bool schedule_paused_ = false;
    bool world_bosses_on_ = true;           // set_world_bosses
    std::set<std::string, CaseLess> paused_events_;
    std::optional<EventScheduler> scheduler_;
    nlohmann::json kept_schedule_;          // the state file's, until the scheduler is made
    std::map<std::string, std::string, CaseLess> schedule_refusal_;  // event -> the last refusal said, numbers out
};

}  // namespace aoc::dynamic_events
