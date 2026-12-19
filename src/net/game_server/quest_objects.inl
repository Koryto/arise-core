// Included inside GameServer (game_server.h), after world_pickups.inl.
//
// The quest objects and the other interactable objects of the starting areas
// (docs/starter-quests.md "Quest objects", world/quest_objects.h,
// design/quest-objects.json): Halbert's corpse, the corrupted roots, the
// crates and construction sites, the dead drop, the poisoned rations, the
// Vessel of Vahzur, the Heartwood roots, the parts crate, the Veinbreaker ore
// and ledger, and the lore objects and vignettes standing about.
//
// * Standing. Each is placed once at start-up and opened to a connection
//   within the world objects' radius (net/emitters/quest_object_emitter.h),
//   closed again beyond it: the stations' rules and channels. Its
//   InteractableComponent names the viewer in its two maps, input by input:
//   visible and usable while they pass the input's GameplayRequirements
//   (ALL{ (Objective(1405.UseExtract).Active >= 1) } -- evaluated on their
//   story quests, world/dialogue_requirements.h) and the object does
//   something this server carries out; hidden otherwise. A quest step that
//   changes what the player may see sends the maps' deltas. With
//   `quest_objects` off none is opened at all (those open close), and with
//   `inferred_quest_objects` off only the classes retail's opens show
//   (config/story-quests.json): every other class's checksum and components
//   are inferred from theirs.
// * Used. F on one (a 78 on its IC) from within its ICD's radius and
//   tolerance: the channel its PID asks (Halbert's corpse 6 s, a crate 1 s;
//   the pawn's ChannelingData and the IC's status as the crate pick-up's,
//   protocol/emit/cargo_actor_codec.h), then what it does -- the items its
//   PID grants (the dead drop's Stolen Flatbread Crate), its reward table,
//   its actor def's GiveItem (a Heartwood root), the objectives it completes,
//   reveals or advances, a callout, its dialogue -- and each counting Interact
//   objective that names its ICD, its actor def or the instance itself counts
//   one (world/story_quest_state.h `interacted`); 96 ClientOnDoInteract and
//   the IC's done status close it for the user.
// * Gone and back. An object whose actor def despawns after its final state
//   (a root, the ore) is closed for everyone after its DespawnDelayTime and
//   stands again after its instance's RespawnTime.
// * Stood by a quest. An object a population set holds (`spawned_by`: the three
//   altar horns of The Final Call) is absent from start-up until a story
//   quest's ActivateSpawns names the set, and again after a DeactivateSpawns
//   (quest_spawns.inl, world/quest_spawns.h). Absent is a question about a viewer
//   (`quest_object_absent`): a set the quest turned on for a character is that
//   character's alone, a shared one everybody's. What a use does to such an
//   object is kept the same way (`QuestObjectUsed`): on the site for a shared
//   set, on the character's own record (`QuestObjectSite::own`) for a
//   character's own set, so the horn one character blew is still there for the
//   next (#46 round 5, step 4).
// * A plain-Actor prop (`plain_actor`: Toxic Temptation's chest, Prop_SM_Chest_01a) is opened as
//   the plain Actors retail opens, with a runtime InteractableComponent instead of the family's
//   stably named one; everything above works on it the same, the site still keyed by actor + 2.
//   (net/emitters/quest_object_emitter.h; docs/starter-quests.md 9.8, #46 round 5, step 10.)
// Logged "[QuestObject] ...".

/// What using an object did to it, for the ones it did it to: gone, to be closed, to be back.
struct QuestObjectUsed {
    /// Used and gone: back at this time. Unset: standing.
    std::optional<std::chrono::steady_clock::time_point> back_at;
    /// Used and still to be closed on every connection it concerns, at this time.
    std::optional<std::chrono::steady_clock::time_point> close_at;
    std::string used_by;
};

struct QuestObjectSite {
    aoc::net::QuestObjectActor actor;
    size_t object = 0;                                        // in quest_objects_.objects()
    std::vector<aoc::world::QuestObjectInput> inputs;         // the inputs its maps list, in order
    std::vector<aoc::world::QuestObjectAbilities> abilities;  // per input: what this server can do with it
    bool dialogue = false;                                    // its dialogue root is here and greets someone
    // Its class is one retail sends (QuestObjectCatalog::retail_class), worked out once: the world tick asks it of
    // every site for every connection, and the catalog's answer copies the class name into a string and looks it up.
    bool retail_class = false;
    /// What using it did to it, for everyone: the record of a site no character's own set stands.
    QuestObjectUsed used;
    /// The same for each character whose own set stands it (`quest_spawn_object` gives and takes the entry): the horn this
    /// character blew is gone for them and still there for the next.
    std::map<std::string, QuestObjectUsed> own;
    uint32_t ic_updates = 0;                                  // the status word's count (cargo_actor_codec.h)
    /// A character (the injured travellers): it stands as a population NPC
    /// (config/monsters/populations/quest-pawns.json), which opens and
    /// closes it; `actor.actor` is that NPC's actor and `pawn_ic` its
    /// InteractableComponent. Used, it goes away like any despawning object:
    /// closed on every connection (`let_go_of_population_view`) and kept
    /// shut by the population pass (`quest_pawn_away`) until its respawn time.
    bool pawn = false;
    aoc::protocol::emit::FIntrepidNetworkGUID pawn_ic{};
};
aoc::world::QuestObjectCatalog quest_objects_;
std::vector<QuestObjectSite> quest_object_sites_;
// The sites by cell (`tick_quest_objects`): a connection measures the ones near it and the ones it holds, not every one.
aoc::util::PointGrid quest_object_grid_;
/// By the IC's ObjectId, which a 78 names; and by the actor's, which a
/// dialogue opened on one names.
std::map<uint64_t, size_t> quest_object_by_interactable_, quest_object_by_actor_;
bool quest_objects_initialized_ = false;
std::chrono::steady_clock::time_point quest_object_maps_next_{};
/// Set by `settle_quest_objects` on the world tick whose connections ask
/// their maps again: once in five seconds.
bool quest_object_maps_due_ = false;

/// Whether the object is a clue the character has used up: an Investigate commission of theirs, in the book that is loaded, has
/// the point naming its actor def reached and none still to come (world/commission_state.h `interact_spent`). Nothing is read from
/// the store: before `settle_commissions` has loaded the book (a few seconds after login) no clue is spent. That the user no longer
/// sees it is this server's choice, retail's IAD/PID never deletes it (docs/crafting.md choice 8b).
bool quest_object_clue_used(const QuestObjectSite& site, const ClientState& cs);

/// Whether the object is not there for the character: a population set stands it (`spawned_by`) and the set does not stand
/// for them, or it is a commission clue they have used (`quest_object_clue_used`) -- not opened, closed where it is open, no F on
/// it (world/quest_spawns.h `stands_for`). A server without the component stands none of the set's objects, as before the
/// component was made.
bool quest_object_absent(const QuestObjectSite& site, const ClientState& cs);

/// Whether a character among the objects (an injured traveller) is away, used and not yet back: the population pass does not
/// open it, so nobody gets its prompt and F is refused as not open. False for any other actor.
bool quest_pawn_away(uint64_t actor) const;

/// What using the object did, as the character meets it: its own record where its own set stands the site, else the site's.
/// A character among the objects (a pawn) has the site's alone, since the loader refuses a pawn with `spawned_by` and `own` is
/// written only for a spawned site (quest_spawn_object): `quest_pawn_away` reads that one.
QuestObjectUsed& quest_object_used(QuestObjectSite& site, const std::string& character);
const QuestObjectUsed& quest_object_used(const QuestObjectSite& site, const std::string& character) const;

/// "Halbert's corpse (ICD_1402_HalbertsCorpse, Search) at Lionhold (-815599,
/// 650670, 9590)", for the log.
std::string quest_object_words(const QuestObjectSite& site);

/// design/quest-objects.json, read once: by the population load (a
/// character among the objects is dressed there, `stamp_quest_pawn`) or by
/// `initialize_quest_objects`, whichever comes first.
const aoc::world::QuestObjectCatalog& quest_object_catalog();
bool quest_objects_loaded_ = false;

/// A population row that stands one of the objects' characters (an injured
/// traveller of 1037): its name, its facing, its look, and an
/// InteractableComponent with its ICD's inputs -- Apply Healing Salve, the
/// kneel montage -- shown to everyone; what F on it does is the quest
/// objects' (`handle_quest_object_interact`). False for any other row.
bool stamp_quest_pawn(aoc::world::NpcPlacement& placement);

/// The InteractableComponent a 78 on the object names, and its status goes to.
aoc::protocol::emit::FIntrepidNetworkGUID quest_object_ic(const QuestObjectSite& site) const;

bool initialize_quest_objects();

/// The maps of one object for the viewer `character`: each input visible and usable while they pass its requirements, no
/// Collect objective it waits for is idle (`world/quest_object_gate.h`), it does something here, and it stands for them and is
/// not used by them.
aoc::net::QuestObjectMaps quest_object_maps(const QuestObjectSite& site, const ClientState& cs,
                                            const std::array<uint32_t, 4>& viewer,
                                            const aoc::world::DialogueContext& context, bool busy);

/// Lets one object go on one connection: closed once any of its open went
/// out, its channel back to the pool.
void let_go_of_quest_object(ClientState& cs, const std::string& client_key, size_t index, const char* why);

/// The world objects' tick, for one connection: what it walked away from,
/// what is gone and what the switches no longer send close (an open that
/// paused partway too), what lies within the radius opens, and -- after a
/// quest step, or every five seconds -- the maps of what is open are asked
/// again.
void tick_quest_objects(ClientState& cs, const std::string& client_key);

/// The maps of every object open here asked again; a changed item goes as a
/// delta against the key the client holds (the pickups' greying,
/// world_pickups.inl).
void refresh_quest_object_maps(ClientState& cs, const std::string& client_key, const std::array<uint32_t, 4>& viewer,
                               const aoc::world::DialogueContext& context);

/// The world's side, once a tick: a used object that despawns closes for
/// every connection it concerns once its delay is up, and stands again at its time. What a character's own set stands
/// is that character's record and closes on that character's connections alone.
void settle_quest_objects();

/// How far the player stands from an object at (x, y, z), centimetres:
/// across the ground, and what the height between them has past 4 m (an
/// object's CacheDB z sits where retail's editor put it, a pawn's capsule a
/// metre over the ground). Nothing while the player's position is not known.
std::optional<double> object_distance(const ClientState& cs, double x, double y, double z);

/// How far the player stands from a quest object (`object_distance` to its actor's place).
std::optional<double> quest_object_distance(const ClientState& cs, const QuestObjectSite& site);

/// The distance to a quest object a dialogue was opened on; nothing when
/// `actor` is none, and -1 when it is one but not open here.
std::optional<double> quest_object_dialogue_distance(const ClientState& cs, uint64_t actor);

/// The distance to the object an NPC-style dialogue was opened on (dialogue.inl's `handle_dialogue_response` and
/// `settle_dialogue`): a quest object's, or a freehold's well's, which FreeholdBuildings opens and the quest objects do not hold
/// (`well_anchor`: the well's place, and whether this connection has it). Nothing when `actor` is neither, and -1 when it is one
/// but not open here (or the player's position is not known).
std::optional<double> object_dialogue_distance(const ClientState& cs, uint64_t actor);

/// The distance to a freehold's piece of furniture of `kind`: its storage chest, which a warehouse window was opened at
/// (settle_warehouse), or its bed, which F was pressed on (handle_interact). `object_distance` to the furniture's place, as the
/// well's dialogue is measured. Nothing when `actor` is no furniture of that kind -- a bed asked for as a chest is none, nor a well
/// -- and -1 when it is one but not open on this connection (or the player's position is not known): below every reach, so a
/// caller that holds a reach refuses it.
std::optional<double> freehold_furniture_distance(const ClientState& cs, uint64_t actor,
                                                  aoc::freeholds::FreeholdBuildings::Kind kind);

/// The user's pawn: ChannelingData on its InteractInfo, the object's actor
/// as the target (the crate pick-up's, crate_drop.inl) -- a clue's too, with no clock or duration: the client draws the F ring
/// itself from the PID it presses, and this only picks its montage (docs/crafting.md, "The user's choices", 8).
bool send_quest_object_channeling(ClientState& cs, const std::string& client_key, const QuestObjectSite& site,
                                  uint8_t status);

/// One update on an object's IC to this connection.
bool send_quest_object_ic(ClientState& cs, const std::string& client_key, const QuestObjectSite& site,
                          const aoc::protocol::emit::InteractableState& state, bool reliable);

/// The IC's h3 for input `zone`: the status word, and who.
aoc::protocol::emit::InteractableState quest_object_status(uint32_t status, int32_t zone,
                                                           std::optional<bool> interacted,
                                                           std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> by);

/// Says no: the callout, and the log line with why.
void refuse_quest_object(ClientState& cs, const std::string& client_key, const std::string& who,
                         const QuestObjectSite& site, const std::string& callout, const std::string& why);

/// Where a quest object stands: its row's z, lowered onto the floor under it -- the landscape or a structure's
/// floor over it, whichever a line dropped from the row meets first (`aoc::world::object_rest_height_cm`) -- when
/// the row snaps (PopulationSnapping, as a creature's placement is: `population_rest_height_cm`, no standing height)
/// and sits within the landscape band over that floor. Hungry For More's rations stood 109-133 cm over Samia's Hope
/// (#97: the client's spawner puts a SnapToGround instance on the ground, the row keeps the authored height); a
/// corrupted root lowered onto the landscape under Warhelm's paving lay under it (#164). A row further up (a town's
/// floor over the landscape) or below its floor keeps its z, and so does a level actor's
/// (`QuestObjectPlacement::level_actor`: the level's own placement, `quest_object_rest_height_cm`).
double quest_object_rest_z(const aoc::world::QuestObjectPlacement& o);

/// The first item a use of the object's input takes (its RemoveItem
/// responses) that the player holds none of; nothing when they hold each,
/// when it takes none, or when their bags cannot be read.

std::optional<uint64_t> quest_object_missing_item(const aoc::world::CharacterSnapshot& state,
                                                  const aoc::world::QuestObjectPlacement& o,
                                                  const aoc::world::QuestObjectInput& input);

/// What the use's steps in the book will hand out -- an Interact objective's
/// GrantItem: the crate a quest's pick-up puts on the back (1035, 1100, 1101,
/// 1102, 1103) -- tried on a copy of the book, in the order
/// finish_quest_object_use takes them: the responses' objective actions, the
/// PID's completed and revealed objectives, the Interact objectives.
std::vector<aoc::world::StoryGrantRequest> quest_object_grants_ahead(
    ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
    const aoc::world::QuestObjectPlacement& o, const aoc::world::QuestObjectPid* pid,
    const std::vector<const aoc::world::QuestObjectResponse*>& responses);

/// Whether reward table `table`, or a sub-table of it, lists an item carried
/// on the back (item_goes_on_back): a quest crate's GrantItem.
bool story_table_lists_crate(uint64_t table, int depth = 0);

/// Why a use is refused at the prompt for the crate it hands out: a crate on
/// the back already, and the use -- its own gift, or the grants of the book's
/// steps it takes (a quest crate's pick-up) -- would hand out another. As the
/// cargo actor's own pick-up is refused at the prompt (crate_drop.inl), not
/// after the channel and its montage; finish_quest_object_use refuses it again,
/// whole, should the back be taken during the channel. Nothing when the back is
/// free, the use gives no crate or the bags cannot be read.
std::optional<std::string> quest_object_crate_refusal(ClientState& cs, const std::string& client_key,
                                                      const aoc::world::CharacterSnapshot& state,
                                                      const aoc::world::QuestObjectPlacement& o,
                                                      const aoc::world::QuestObjectInput& input);

/// Pawn field 78 on a quest object's InteractableComponent (handle_interact).
/// True when the 78 named one, whatever came of it.
bool handle_quest_object_interact(ClientState& cs, const std::string& client_key,
                                  const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// Lets a use under way go, nothing credited: the pawn's ChannelingData finished as a fail, the object let go on this connection,
/// the player told "Interrupted." and the log why. Every way a use ends without its credit comes here (tick_quest_object_use,
/// client_cancels_quest_object_use) -- a channel the PID chose too (a crate pick-up, a story quest's kneel) when its user dies,
/// walks out of reach or loses the object.
void interrupt_quest_object_use(ClientState& cs, const std::string& client_key, const std::string& why);

/// The client's ServerInterruptChannel (pawn 80) while a use is under way: lets a channel the ROW chose go -- the clues' 2 s,
/// our deviation (world/quest_object_interrupt.h) -- and nothing else. True when it did.
bool client_cancels_quest_object_use(ClientState& cs, const std::string& client_key);

/// A use under way, from the combat loop: its IC ticks as they fall due,
/// and its effects once the channel is done. A user who dies or walks off
/// lets go, and so does one who steps away from a channel the row chose
/// (world::quest_object_use_moved, checked before the credit).
void tick_quest_object_use(ClientState& cs, const std::string& client_key);

/// Every connection's use under way (the combat loop).
void tick_quest_object_uses();

/// The use is done: what the object does, for the user, in the design
/// data's order -- its PID's items and reward table, its responses and its
/// actor def's, the objectives it completes or reveals, the Interact
/// objectives it counts for -- then ClientOnDoInteract, the IC's done
/// status, its dialogue, and the object gone for everyone when it despawns.
void finish_quest_object_use(ClientState& cs, const std::string& client_key);

// ---- GM commands (docs/chat-commands.md) ----

/// `!qobjects [words]`: the quest objects nearest you, or those whose name,
/// class or ICD holds the words -- where, what F on them does, whether you
/// may use them now.
void add_quest_object_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
