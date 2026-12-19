// Included in the GameServer class body (game_server.h), after quest_spawns.inl. The world events' server side
// (DESIGN.md 2.1, 2.4, 2.7 of the world-events study; features/dynamic_events/README.md): the relay that carries out what
// the runtime (features/dynamic_events/runtime/event_runtime.h) asks through IDynamicEventSink, and the hooks that feed it.
// NO RULE IS HERE: who joins, what a kill counts, what stands and when a run ends are the runtime's; this file stands and
// retires creatures, and writes what the client is told.
//
//  * Stand (D5): a creature of a run stands as a placed population actor (`stand_placed_creature`), its actor id the
//    book's `wevt-<run>-<slot>#<n>`, respawn 0 -- only the book stands one again -- at its authored point
//    (`gm_authored_spot`, as `!event` does). The gate refuses while the population is off, outside native mode and on a
//    relay. A class with no Blueprint this server can open is refused. A reward chest (EventStand::object, M3) stands as
//    an object of its own (dynamic_event_chests.inl), not a creature.
//  * Death (DESIGN.md 2.4): `note_dynamic_event_deaths` runs on every death the combat board journals, ahead of the
//    population switch's early return. A `wevt-` death never stands up again, keeps a corpse on the corpse clock, and is
//    handed to the runtime with the connections `award_kill` credited for it.
//  * Retire: a live creature goes at once (`retire_placed_creature`); a dead one keeps its corpse -- the loot a player's
//    kill rolled onto it -- until the corpse clock takes it away (`tick_dynamic_events` sweeps them).
//  * GameState field 32 (everyone): the live runs' quests as items, kept server-wide and sent as FastArray deltas on the
//    GameState channel, each connection on its own key chain from its world entry (`send_dynamic_event_table`). A
//    stage is its own item: the new stages' adds go in one delta and the old stages' deletes in the next (M2;
//    StoneGroove's pkt285 add, then pkt292 delete 64 ms later -- here back to back, INFERRED to draw the same).
//  * A participant (the controller channel): the join's toast and fields 2 + 4 in one bunch, a leave's toast and the
//    deletes in one bunch (WIRE.md 3), the tracker again as it changes. Each toast is taken off its queue 3.03 s later
//    (pkt453).
//  * Field 3, the objectives' map circles (M2; DESIGN.md 2.3.10): an item per counting objective with circles, to each
//    participant that holds the run's field 2, after its join; its delete in the stage change's fields 2 + 3 + 4 block
//    (pkt1327, held to the bit in test_global_quest_codec) and in the leave's bunch (INFERRED: no capture shows a leave
//    while circles were up). The runtime draws an objective's circles once, where its creatures stand then
//    (`dynamic_event_actor_position`) or will stand, and never sends them again while it counts (retail's Grem boss
//    circle stayed put while the boss fought 21.3 m off it).
//  * Leave Event (951): a world event's instance goes to the runtime; every other one to the caravans as before.
//  * The state file: config_.data_directory / world-events-state.json, read at start-up and written at shutdown (the
//    runtime writes it after each change between).

// ---- the relay ----------------------------------------------------------------------------------------------------------

struct DynamicEventRelay final : aoc::dynamic_events::IDynamicEventSink {
    GameServer& server;
    explicit DynamicEventRelay(GameServer& owner) : server(owner) {}
    double synchronized_seconds() override;
    double wall_seconds() override;
    aoc::dynamic_events::EventGuid new_guid() override;
    std::optional<std::string> stand_refusal() override;
    bool stand(const aoc::dynamic_events::EventStand& stand) override;
    void retire(const std::string& actor_id) override;
    void run_opened(const aoc::dynamic_events::EventRun&) override;
    void participants_changed(const aoc::dynamic_events::EventRun&) override;
    void run_closed(const aoc::dynamic_events::EventRun& run) override;
    std::vector<uint32_t> joined(const std::string& key, const aoc::dynamic_events::EventRun& run,
                                 std::string_view toast_key, uint64_t toast_record) override;
    void left(const std::string& key, const aoc::dynamic_events::EventRun& run, std::string_view toast_key,
              uint64_t toast_record, const std::vector<uint32_t>& sent) override;
    void progressed(const std::string& key, const aoc::dynamic_events::EventRun& run, std::vector<uint32_t>& sent) override;
    void toast(const std::string& key, const aoc::dynamic_events::EventRun& run, const std::string& text,
               uint64_t record) override;
    void log(const std::string& line) override;
    void stage_opened(const aoc::dynamic_events::EventRun&, const aoc::dynamic_events::QuestRun&) override;
    void stage_closed(const aoc::dynamic_events::EventRun&, const aoc::dynamic_events::QuestRun&) override;
    void markers(const std::string& key, const aoc::dynamic_events::EventRun& run, uint64_t quest, uint64_t objective,
                 const std::vector<aoc::dynamic_events::MarkerCluster>& circles) override;
    void markers_removed(const std::string& key, const aoc::dynamic_events::EventRun& run,
                         const std::vector<uint64_t>& objectives) override;
    void tracker(const std::string& key, const aoc::dynamic_events::EventRun& run, std::vector<uint32_t>& sent,
                 const std::vector<uint64_t>& gone) override;
    std::optional<aoc::dynamic_events::Vec3> actor_position(const std::string& actor_id) override;
    std::optional<double> health_share(const std::string& actor_id) override;
    std::optional<std::pair<double, double>> cave_z_bounds(
        const aoc::dynamic_events::WorldLocation& location) override;
    void reward_given(const std::string& key, const aoc::dynamic_events::EventRun& run,
                      const aoc::dynamic_events::EventPlayerReward& reward, size_t first_slot) override;
    void reward_unclaimed(const std::string& key, const aoc::dynamic_events::EventRun& run,
                          const std::vector<aoc::dynamic_events::EventRewardStack>& stacks, bool to_backpack) override;
    bool effect_on(const std::string& key, const aoc::dynamic_events::EventRun&, uint64_t effect) override;
    void effect_off(const std::string& key, const aoc::dynamic_events::EventRun&, uint64_t effect) override;
    bool alignment_on(const std::string& key, const aoc::dynamic_events::EventRun& run, uint64_t alignment) override;
    void alignment_off(const std::string& key, const aoc::dynamic_events::EventRun& run, uint64_t alignment) override;
    std::optional<std::string> character_of(const std::string& key) override;
};

// The catalog first: the runtime holds a pointer to it, and goes before it.
std::unique_ptr<aoc::dynamic_events::WorldEventCatalog> dynamic_event_catalog_;
DynamicEventRelay dynamic_event_relay_{*this};
std::unique_ptr<aoc::dynamic_events::EventRuntime> dynamic_events_;
// Field 32 as every connection in the chain holds it: item ReplicationID -> item, and each quest instance's id (server-
// wide, from 1, never reused).
std::map<uint32_t, aoc::dynamic_events::GlobalQuestItem> dynamic_event_items_;
std::map<aoc::dynamic_events::EventGuid, uint32_t> dynamic_event_item_ids_;
uint32_t dynamic_event_next_item_ = 1;
// The event creatures: the book's actor id <-> the population actor.
std::map<std::string, uint64_t> dynamic_event_actors_;
std::map<uint64_t, std::string> dynamic_event_actor_ids_;
// Dead ones the runtime retired whose corpse is still on its clock.
std::set<uint64_t> dynamic_event_retire_pending_;
// M4c, D21: the character each connection's run holds of Combatant are on. A disconnect's release reaches the relay after
// the connection is gone (dynamic_event_disconnected runs after forget_connection), and PvpFlags keeps a hold by character
// over a relog: without it the hold stayed, and the character came back Combatant with no timer, for good.
std::map<std::string, std::string> dynamic_event_held_chars_;
// The connections `award_kill` credited with an event creature's kill, until its death is handed over.
std::map<uint64_t, std::vector<std::string>> dynamic_event_credit_;
// Each run's every participant so far (field 2's AllTime count).
std::map<uint64_t, std::set<std::string>> dynamic_event_all_time_;
// What each connection was last sent of field 2, by ReplicationID (EventQuestWire::tracker_shape): field 2 goes again only
// when it differs, field 4 each time (WIRE.md 3.2).
std::map<std::string, std::map<uint32_t, std::vector<double>>> dynamic_event_shapes_;
// When a connection is next settled, and the toasts to take off its queue (when, item id).
std::map<std::string, std::chrono::steady_clock::time_point> dynamic_event_settle_next_;
std::map<std::string, std::vector<std::pair<std::chrono::steady_clock::time_point, uint32_t>>> dynamic_event_toast_removals_;
// Field 3 as each connection holds it: the item's ReplicationID -> the run and the objective whose circles it is. The id
// is the objective instance's, keyed "wevt-marker:" and the instance in the quest fields' shared pool.
struct DynamicEventCircle {
    uint64_t run = 0, objective = 0;
};
std::map<std::string, std::map<uint32_t, DynamicEventCircle>> dynamic_event_circles_;
// The circles the runtime took away ahead of a leave (markers_removed): their deletes go in the leave's bunch; what is
// left of them at the next tick goes alone. Per connection: (run, objective).
std::map<std::string, std::set<std::pair<uint64_t, uint64_t>>> dynamic_event_circle_drops_;

static constexpr auto kDynamicEventSettleEvery = std::chrono::milliseconds(500);
// Retail took a quest toast off the queue 3.03 s after it (pkt453).
static constexpr auto kDynamicEventToastLife = std::chrono::milliseconds(3030);

bool dynamic_events_enabled() const;

/// Why `!worldevent` and `!worldvar` do nothing on this server, or nothing (they run). With config/world-events.json
/// `enabled` false the runtime is built but its state file is never read (dynamic_events_start), so no command may
/// reach it: a pause or a `!worldvar set` wrote that file over from the empty runtime (integration review F2).
std::optional<std::string> dynamic_events_command_refusal() const;

// ---- start-up and shutdown ----------------------------------------------------------------------------------------------

/// After the monster population (game_server.cpp): the catalog (design/world-events.json), the operator file
/// (config/world-events.json) and the runtime. With the runtime enabled, the state file is read: the runs open at the last
/// shutdown are closed ("closed by restart") and the resumable controllers come back. Nothing stands here. Replay and
/// relay servers run none of it. A file that does not read leaves the runtime out, with one line.
void dynamic_events_start();

/// At shutdown, every thread stopped: the state file written once more.
void dynamic_events_stop();

// ---- creatures ----------------------------------------------------------------------------------------------------------

/// The stand gate (D5): the reason no event creature may stand now, or nothing.
std::optional<std::string> dynamic_event_stand_refusal();

/// One creature of a run stands: its class's Blueprint, its spawn record and asset, the level the book rolled, its
/// alignments, aggro radius and rare tag, respawn 0, at its authored point. False when it cannot.
bool dynamic_event_stand(const aoc::dynamic_events::EventStand& stand);

/// #1352: a run's creature standing on a world population slot of its own instance holds that slot out for the run.
void dynamic_event_hold_slot(const aoc::dynamic_events::EventStand& stand);
/// Each tick while any is held: a hold whose book slot is down for good (a despawn, a Deactivate, its stage's end, a
/// death that stands nothing again) gives its world slot back. A death whose respawn is queued keeps it.
void dynamic_event_release_slots();

void dynamic_event_forget_actor(uint64_t actor);

/// One creature of a run goes: alive, at once; dead, once its corpse's clock has taken the corpse away (the sweep in
/// `tick_dynamic_events`), so the loot a kill rolled onto it is not taken from under the looter.
void dynamic_event_retire(const std::string& actor_id);

/// The dead ones waiting on their corpse: gone with it.
void dynamic_event_sweep_corpses();

/// award_kill, once per credited connection: who killed or helped kill an event creature, for its Kill objectives.
void note_dynamic_event_credit(const std::string& client_key, uint64_t killed);

/// Every death of the pass (tick_population_slots, ahead of its early return): an event creature never stands up again
/// (respawn 0, and `never_respawn` besides), keeps a corpse on the corpse clock whatever killed it, and its death goes to
/// the runtime with the connections credited for it.
void note_dynamic_event_deaths(const std::vector<uint64_t>& deaths);

/// A run creature's health share now (M4b, a DefendNPC health tracker): 0 for a dead one; nothing when it is not a
/// live actor of the population.
std::optional<double> dynamic_event_health_share(const std::string& actor_id);

std::optional<std::pair<double, double>> dynamic_event_cave_z_bounds(
    const aoc::dynamic_events::WorldLocation& location);

/// M4c: a run's ApplyEffect on the participant's own actor, as the lawless zones put theirs on (put_on_caster, no ability,
/// no end of its own). False when the connection has no actor, when the actor holds that same effect already (then it is
/// not the run's to take off) or when the engine refuses it. A lawless zone puts on another record, Lawless_Buff
/// (0x5429e7f902250000, features/lawless/data/lawless_zones.cpp: Lawless_XP and Lawless_Luck), never the runs'
/// PvP_Lawless_AdventureXP or PvP_Lawless_Luck, so a participant inside a lawless zone carries Lawless_Buff beside the
/// run's two (M4c review issue 4). Whether retail stacks them is UNKNOWN.
bool dynamic_event_effect_on(const std::string& key, uint64_t effect);

void dynamic_event_effect_off(const std::string& key, uint64_t effect);

/// M4c, D21: a run's SetAlignment. Combatant is the PvP flag's run hold, by the run's root quest guid
/// (PvpFlags::run_enter / run_leave); every other alignment record is not carried (false: the runtime keeps it for the
/// run only and says so).
bool dynamic_event_alignment(const std::string& key, const aoc::dynamic_events::EventRun& run, uint64_t alignment,
                             bool on);

/// M4b: a harvest by `client_key` through gathering interaction `interaction`: a world event's Gather objective that
/// names it counts one (EventRuntime::note_deed).
void note_dynamic_event_gather(const std::string& client_key, uint64_t interaction);

/// Where a run's creature stands now, for its objective's circles (the runtime asks once, when it draws them): its floor
/// under the capsule's middle, as the book's points are. Nothing for one that is dead or gone (the runtime then takes the
/// book's point, and a dead one is no target).
std::optional<aoc::dynamic_events::Vec3> dynamic_event_actor_position(const std::string& actor_id);

// ---- GameState field 32 -------------------------------------------------------------------------------------------------

/// The field-32 items the live runs make now: each run's held quests (the root and each live stage), `closing` left out
/// (a run whose end is being sent).
std::map<uint32_t, aoc::dynamic_events::GlobalQuestItem> dynamic_event_items_now(uint64_t closing);

static aoc::protocol::emit::BunchWriter dynamic_event_field_block(const aoc::protocol::emit::BunchWriter& payload);

/// What field 32 should hold against what the connections hold: the adds (every handle), the participants changes
/// (handle 11 alone) and the deletes, to every connection in the chain, each on its own key. A failed send takes the
/// connection out of the chain until its next world entry. `hold_deletes`: the items that went stay for now and the
/// next sync deletes them -- a stage change, the new stage's add before the old one's delete (StoneGroove's pkt285,
/// then pkt292).
void dynamic_event_sync_global(uint64_t closing = 0, bool hold_deletes = false);

/// The world entry, behind the freehold table (game_server_world_entry.inl): the connection takes field 32 from here on,
/// the whole list first -- nothing when no run is live (an empty list is the GameState's own default).
void send_dynamic_event_table(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// A run's end: field 32 without its items, and its AllTime list let go.
void dynamic_event_run_closed(const aoc::dynamic_events::EventRun& run);

// ---- a participant's toasts and tracker ---------------------------------------------------------------------------------

/// The toast's block, its item taken off the queue 3.03 s later: nothing when the queue is full.
std::optional<aoc::protocol::emit::BunchWriter> dynamic_event_toast_block(ClientState& cs, const std::string& title,
                                                                          std::string_view key, uint64_t record,
                                                                          uint32_t& item);

void dynamic_event_toast_sent(ClientState& cs, const std::string& client_key, uint32_t item);

/// The toasts whose time is up, off their queues (as the sport fishing's lure callouts go).
void dynamic_event_remove_toasts();

/// A run quest's ReplicationID in the connection's quest fields (shared with the commissions' and story quests' ids;
/// keyed "wevt:" and the instance, which no commission key can be).
uint32_t dynamic_event_replication_id(ClientState& cs, const aoc::dynamic_events::EventGuid& instance);

void dynamic_event_forget_ids(ClientState& cs, const std::string& client_key, const std::vector<uint32_t>& ids);

/// Fields 2 and 4 against what the connection holds (`held`): field 4 of each held quest of the run, field 2 of each one
/// whose shape (EventQuestWire::tracker_shape) the connection was not sent yet -- a join, a stage change, a fast-forward,
/// a count of participants -- and the deletes of the ones it holds no longer. A kill alone is field 4 alone, as retail
/// sends it (WIRE.md 3.2). `ids` gets the ids it holds once the block went, `shapes` the field-2 shapes it then holds.
/// Nothing for a connection that plays no character whose id is an FGuid (field 2's Active list names it).
struct DynamicEventFields {
    aoc::protocol::emit::BunchWriter block;
    std::vector<uint32_t> ids;
    bool with_quests = false;  // field 2 is in the block
    std::map<uint32_t, std::vector<double>> shapes;
    std::vector<uint32_t> circles_deleted;  // field 3's deletes in the block
};
/// `circle_deletes`: field-3 items to delete in the same block, between fields 2 and 4 (a stage change, pkt1327).
std::optional<DynamicEventFields> dynamic_event_fields(ClientState& cs, const std::string& client_key,
                                                       const aoc::dynamic_events::EventRun& run,
                                                       const std::vector<uint32_t>& held, bool whole = false,
                                                       const std::vector<uint32_t>& circle_deletes = {});

/// The block went: the connection's keys move on (field 2's and field 3's only when they were in it) and it holds these
/// shapes.
void dynamic_event_fields_sent(ClientState& cs, const std::string& client_key, DynamicEventFields& fields);

/// The run's title, as its toasts carry it.
static const std::string& dynamic_event_title(const aoc::dynamic_events::EventRun& run);

/// One reliable bunch of `first` then `second` (either may be absent) on the controller channel.
bool dynamic_event_send_pair(ClientState& cs, const std::string& client_key,
                             const std::optional<aoc::protocol::emit::BunchWriter>& first,
                             const aoc::protocol::emit::BunchWriter* second);

/// A join: one bunch with the toast (Event_Toast_Started, the quest's join style) and fields 2 + 4 (pkt191). The ids
/// sent, for the leave's deletes.
std::vector<uint32_t> dynamic_event_joined(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                                           std::string_view toast_key, uint64_t toast_record);

/// A leave or an end: one bunch with the toast (`toast_key`, the leave style) and the deletes of fields 2 + 4 (pkt298),
/// with field 3's deletes of the run's circles between them when it holds any (INFERRED: retail's three leaves held
/// none to delete, and sent no field 3).
void dynamic_event_left(const std::string& client_key, const aoc::dynamic_events::EventRun& run, std::string_view toast_key,
                        uint64_t toast_record, const std::vector<uint32_t>& sent);

/// The tracker changed (a count, a stage, a timer): field 4 again, field 2 of each quest whose shape changed (a stage, a
/// fast-forward), and the deletes of what it holds no longer. `gone`: the objectives whose circles went -- their field-3
/// deletes in the same block, between fields 2 and 4 (the stage change's second half, pkt1327; the boss's death,
/// pkt471).
void dynamic_event_progressed(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                              std::vector<uint32_t>& sent, const std::vector<uint64_t>* gone = nullptr);

// ---- field 3: the objectives' circles (M2) ------------------------------------------------------------------------------

/// Field 3's ReplicationID of an objective instance's circles (the quest fields' shared pool, as story_marker_id; keyed
/// "wevt-marker:" and the instance, which no other key can be).
uint32_t dynamic_event_marker_id(ClientState& cs, const aoc::dynamic_events::EventGuid& objective_instance);

/// The id of the circles an objective has up now in the run, once the connection was given it.
std::optional<uint32_t> dynamic_event_current_circle(ClientState& cs, const aoc::dynamic_events::EventRun& run,
                                                     uint64_t objective);

/// The field-3 items the connection holds of a run: all of them (`objectives` null), or those of these objectives -- not
/// the one whose circles are up now (an objective of a stage that ran again under a new instance).
std::vector<uint32_t> dynamic_event_held_circles(ClientState& cs, const std::string& client_key,
                                                 const aoc::dynamic_events::EventRun& run,
                                                 const std::vector<uint64_t>* objectives);

/// Field 3's deletes went: the connection's key moves on and it holds these no longer.
void dynamic_event_circles_gone(ClientState& cs, const std::string& client_key, const std::vector<uint32_t>& ids);

/// An objective's circles, to one participant: field 3 alone, an add (pkt1294), or the same item again should the runtime
/// ever send it twice. Only to a connection that holds the run's field 2 -- the circle names its objective's instance there.
void dynamic_event_markers(const std::string& client_key, const aoc::dynamic_events::EventRun& run, uint64_t quest,
                           uint64_t objective, const std::vector<aoc::dynamic_events::MarkerCluster>& circles);

/// The runtime took an objective's circles away ahead of a leave: their deletes go in the leave's bunch
/// (`dynamic_event_left`); whatever no leave took goes alone at the next tick.
void dynamic_event_markers_removed(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                                   const std::vector<uint64_t>& objectives);

/// The circles taken away that no leave carried: field 3's deletes alone.
void dynamic_event_flush_circle_drops();

/// A data Toast's text (DESIGN.md 2.3.11): the queue's plain message under the run's title, in the style `record`. The
/// shape retail gives one is UNKNOWN (no capture).
void dynamic_event_data_toast(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                              const std::string& text, uint64_t record);

// ---- the hooks ----------------------------------------------------------------------------------------------------------

/// Once a combat pass (game_server.cpp, after the elections): the toasts off their queues, the dead creatures whose
/// corpse went retired, the runtime's timers, respawns, stands, circles and schedule (each automatic start and end is
/// one line of the runtime's), the circles no leave took away, and field 32 as it now stands. With no run live and no
/// slot due the runtime's tick is a few comparisons.
void tick_dynamic_events();

/// Each connection's upkeep (connection_upkeep_locked, after the story quests), twice a second while a run is live:
/// where the character stands and whether it is alive, for who joins and leaves.
void settle_dynamic_events(ClientState& cs, const std::string& client_key);

/// Leave Event (951) for one instance: true when it is one of a world event's runs (the caravans are then not asked).
bool dynamic_event_leave(const std::string& client_key, const aoc::protocol::emit::QuestGuid& instance);

/// `!event <region>` while a world event's run of the same camp is live (DESIGN.md R12): the warning, or nothing. The
/// creatures `!event` stands are GM spawns: they would stand beside the run's and count for none of its objectives.
std::optional<std::string> dynamic_event_doubled_warning(const std::string& region,
                                                         const std::vector<std::pair<double, double>>& points) const;

/// A connection is going (forget_connection_locked): out of every run, nothing sent to it.
void dynamic_event_disconnected(const std::string& client_key);
