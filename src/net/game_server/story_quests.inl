// Included inside GameServer (game_server.h), after starter_npcs.inl.
//
// The starting areas' story quests (docs/starter-quests.md "Story quests"),
// run the way the commissions are (commissions.inl): design/story-quests.json
// (world/story_quest_catalog.h), the rules in world/story_quest_state.h, the
// wire the QuestConsumerComponent's fields 2, 3 and 4 as the commissions'
// and field 5 for the givers' markers, the store migration 45
// (storage/postgres/story_quest_store.h).
//
// * A zone of influence grants its LocationQuests on entering it: the
//   heartbeat reads the ZOI the character stands in off the client's own
//   area map (design/creature-zones.json, as a creature's loot does) and
//   starts each quest whose ActivationRule passes -- 1400 Welcome to Verra in
//   the Ruins of Aela (its rule, WelcomeToVerra <= 0, and its OnStart action,
//   WelcomeToVerra = 1, make it once a character), 1401 at the Divine Gate.
// * F on a starting-area character (starter_npcs.inl) opens, before its
//   greeting, what a quest has for it: a talk objective whose source it is,
//   else a quest it offers whose rule passes -- the dynamic node, shown in
//   the greeting's stead with its choices marked Objective (6) or QuestOffer
//   (7). A node's OnEnter actions run as it shows (Bronsen's Meet_2 completes
//   his objective), a choice's as it is taken; an AcceptQuest node shows as
//   a QuestAccept sub-dialogue with the quest's preview and its rolled
//   reward, a Confirmation node ("Continue to Lionhold?") as a Confirmation;
//   the 834 SubDialogue that answers either names no node, and is taken for
//   the one queued (dialogue.inl).
// * Kills count for Kill objectives by the creature's spawn record (as the
//   commissions'), and roll a Collect objective's quest-item drops; setting
//   home at an Emberspring moves an Interact objective waiting there; the
//   heartbeat moves GoTo and Collect objectives.
// * Every step is stored, sent (fields 2 and 4, field 3 for the markers of
//   the objectives that count and show) and logged "[Quest] ...". A reward
//   table is rolled by the client's rules and its items go where they belong
//   (a resource into a worn resource bag, the rest into the backpack, the
//   236 Adds with "Acquired"), its XP to Adventuring. A completed quest pays
//   the reward it began with, shows Quest_Toast_Completed and leaves the
//   journal; 374 abandons one that may be abandoned.
// * Each character that offers the player a quest now carries the client's
//   quest-giver marker (field 5, QuestGiverInfos; settle_story_givers).
// * `!quest` (docs/chat-commands.md).

aoc::storage::pg::StoryQuestStore& story_store();
std::optional<aoc::storage::pg::StoryQuestStore> story_store_;
// The quests whose reward was paid as their completion was accepted (by
// instance, hex): apply_story_effects does not pay them again.
std::set<std::string> story_paid_ahead_;
std::map<std::string, aoc::world::StoryQuestBook> story_books_;
std::mt19937_64 story_dice_{aoc::util::random_seed64()};
std::optional<aoc::world::StorySettings> story_settings_;
std::optional<std::filesystem::file_time_type> story_settings_written_;
std::chrono::steady_clock::time_point story_settings_checked_{};
int story_sub_depth_ = 0;   // queue_story_sub_dialogue's own nesting

const aoc::world::StoryQuestCatalog& story_catalog();

/// config/story-quests.json, read again whenever it changes.
const aoc::world::StorySettings& story_settings();

/// design/starting-zones.json, read once (world/starting_zones.h); DesignLibrary holds it.
const aoc::world::StartingZoneCatalog& starting_zones();

/// Where a character with no checkpoint begins: a start of the starting area
/// its creation picked (CreateCharacterInfo field 5; world/starting_zones.h)
/// -- the Divine Gate hall for the Anvils, the Aela Gateway for the
/// Riverlands -- when starting_zone_spawns is on. None, and the configured
/// spawn stands, when it is off or the blob names no area this server knows.
/// The rule is aoc::world::starting_zone_start (world/starting_zone_start.h);
/// this reads the blob for it, says what it found and makes a position of the
/// start. The catalog is asked before the switch is looked at, so with the
/// switch and the collision both off the file is read at the first login.
std::optional<aoc::net::CharacterPosition> starting_zone_spawn(const std::string& character_id);

/// "RVR_FTUE_QST_1400_WelcomeToVerra \"Welcome to Verra\"".
std::string story_quest_words(uint64_t quest);

/// This connection's character's story quests: read from the store the
/// first time (a failed read is tried again 30 s later). Null while they
/// cannot be read.
aoc::world::StoryQuestBook* story_book(ClientState& cs, const aoc::world::CharacterSnapshot& state);

/// "Clear the path of Wretched Goblins 3/5 (active); Check in with ...
/// (hidden)" -- where each objective stands, for the log.
std::string story_objectives_text(const aoc::world::StoryQuestInstance& q);

void store_story_quest(const aoc::world::CharacterSnapshot& state, const aoc::world::StoryQuestInstance& q);

/// What the book runs with for this character: the design data, the time,
/// the player a rule asks about, GUIDs and a quest's reward.
aoc::world::StoryRun story_run(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                               const aoc::world::DialogueContext* player);

/// The city node of the zone of influence the character stands in: a quest
/// started now takes it as its NodeId (pkt476's 1113, Bonfire's). 0 where
/// no zone is painted or its position is not known.
uint64_t story_node_here(const ClientState& cs);

/// The city node of the zone of influence the point (x, y, z), in centimetres, lies in: the zone painted there
/// (creature_loot().zone_at), then the node the story catalog gives it. 0 where no zone is painted or no node owns it.
/// Also what the freehold estates ask for the node whose level a purchase needs (FreeholdRelay::node_level_at).
uint64_t zone_node_at(double x, double y, double z);

/// A quest's own reward, rolled for a player of `player_level`.
aoc::world::StoryReward roll_story_reward(const aoc::world::StoryQuest& quest, int32_t player_level);

/// "Certificate_T1_Glint x3, Adventuring 520" -- a reward, for the log.
std::string story_reward_text(const aoc::world::StoryReward& reward);

/// Hands a reward over: each item where it belongs (the 236 Adds with
/// "Acquired"), the Adventuring XP. What happened, for the log; an item that
/// does not fit (a resource with no worn resource bag, a full backpack, a
/// crate when one is carried) is said and the rest still given.
/// `source`, when set, is where the reward came from, and the drop log is told what was GIVEN: an item that is not ("NOT given") was never created.
/// The item ledger's reason is the source's kind (arrival_reason); with none, `otherwise` (a quest's reward unless the caller says what else it is: a kill's
/// quest drops that were told to the drop log already, so they carry no source, pass quest_drop).
std::string give_story_reward(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                              const aoc::world::StoryReward& reward, std::optional<aoc::drop_log::DropSource> source = std::nullopt,
                              aoc::storage::pg::ItemReason otherwise = aoc::storage::pg::ItemReason::Quest);

/// A quest crate's FItemInstance CrateGuid and NodeGuidPurchasedFrom: a GUID of its own and no node, as
/// !givecrate's construction crate has (trading.inl) -- every crate the server makes carries a GUID, which a
/// dropped one's pick-up payload names. Inferred: retail's quest-crate Add is not captured
/// (docs/starter-quests.md 9.4 "The quest crates").
aoc::items::CrateOrigin story_crate_origin();

/// A crate a quest hands over goes onto the back, never into the bags
/// (docs/starter-quests.md 9.4 "The quest crates": 1035's, 1100's, 1101's,
/// 1102's and 1103's, equip slot 53 alone), as !givecrate puts one there:
/// stored, the equipment sync (on the back, half speed), the Add naming slot
/// 53, the traders' Sell Crate. The reason when it cannot -- one is carried
/// already: ICD_CargoActor's "Cannot pickup crate.  Only one crate may be
/// carried." (crate_pickup_callout); a second of the same grant finds the
/// back taken by the first. `tag` is the item ledger's.
std::string give_story_crate(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             uint64_t item, uint32_t quantity, uint32_t quality, const aoc::storage::pg::ItemTag& tag);

// ---- the QuestConsumerComponent -------------------------------------------------------------------------

/// Field 3's ReplicationID of an objective's markers.
uint32_t story_marker_id(ClientState& cs, const aoc::world::StoryGuid& objective_instance);

/// Fields 2, 3 and 4 for `changed` (whole items) in one block: each quest's
/// FNarrativeQuestInstance and its variables, and field 3's changes -- the
/// markers of each objective that counts and shows added once, those of one
/// that no longer does deleted.
bool send_story_items(ClientState& cs, const std::string& client_key,
                      const std::vector<const aoc::world::StoryQuestInstance*>& changed, size_t& bits,
                      std::string* markers_said = nullptr);

/// A quest's deletes from fields 2 and 4, and its objectives' markers from
/// field 3 (as a completed commission's, pkt575).
bool send_story_removed(ClientState& cs, const std::string& client_key, const aoc::world::StoryQuestInstance& q,
                        size_t& bits);

// ---- carrying out what the book did ---------------------------------------------------------------------

/// After any operation on the book: the log, the rewards the operation
/// handed out, the quests that ended paid and taken off the journal, the
/// started ones toasted, the changed ones stored and sent, the variables
/// stored.
void apply_story_effects(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         aoc::world::StoryQuestBook& book, aoc::world::StoryEffects& fx, const std::string& via);

/// Grants given before the book hands them out -- with a quest's start
/// (start_story_quest) or in its completion's one stored step
/// (run_story_dialogue_actions): (character, quest, objective, table), one
/// entry for each, taken off as apply_story_effects meets it.
std::multiset<std::tuple<std::string, uint64_t, uint64_t, uint64_t>> story_grants_given_;

/// Starts `quest` for this character now, its reward rolled; what the book
/// said when it may not.
/// What send_story_quest_end told the client of a quest that ended.
struct StoryQuestEndSent {
    bool toast = false, removed = false;
    size_t bits = 0;
};
StoryQuestEndSent send_story_quest_end(ClientState& cs, const std::string& client_key,
                                       const aoc::world::CharacterSnapshot& state, const aoc::world::StoryQuestInstance& q,
                                       const std::string& title);
std::optional<std::string> start_story_quest(ClientState& cs, const std::string& client_key,
                                             const aoc::world::CharacterSnapshot& state, aoc::world::StoryQuestBook& book,
                                             const aoc::world::StoryQuest& quest, const std::string& via,
                                             bool check_rule, const aoc::world::StoryGuid& preview = {},
                                             std::optional<aoc::world::StoryReward> reward = std::nullopt);

using StoryGrantKey = std::tuple<std::string, uint64_t, uint64_t, uint64_t>;

/// Rolls `grants` and gives what they come to in one stored step
/// (give_story_reward_whole), noting each in `story_grants_given_` -- and in
/// `given` -- so apply_story_effects does not give it again when the book
/// hands it out. Why not, with no room: then nothing is given or noted.
/// `with`: given in the same step (a quest object's own gift); `again` and `also`, as
/// give_story_reward_whole's.
std::optional<std::string> give_story_grants_whole(ClientState& cs, const std::string& client_key,
                                                   const aoc::world::CharacterSnapshot& state,
                                                   const std::vector<aoc::world::StoryGrantRequest>& grants,
                                                   std::vector<StoryGrantKey>& given, std::string& said,
                                                   const aoc::world::StoryReward* with = nullptr,
                                                   const std::string& again = "speak with them again",
                                                   const std::vector<aoc::world::StoryQuestInstance>* also = nullptr);

/// The grants noted as given that the book did not hand out after all (a
/// step refused partway): forgotten, so a later one is not taken for them.
void forget_story_grants_given(const std::vector<StoryGrantKey>& given);

// ---- the heartbeat --------------------------------------------------------------------------------------

/// The character's GoTo objectives asked at the position it stands at now: each counting one whose area it is in
/// succeeds, and what that wakes (a RevealObjective / ActivateObjective in its on_success) counts from here on. The
/// heartbeat asks it every second (settle_story_quests); a dialogue asks it as it opens, so an objective the character
/// has just walked into is done before the talk reads the quest -- Grubfiddle's "Visit Grubfiddle" wakes his "Return
/// Grubfiddle's Notebook", whose hand-over finds no objective waiting when the visit is only counted a heartbeat later.
void arrive_story_objectives(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             aoc::world::StoryQuestBook& book);


/// Once the character is in the world: its running quests sent whole (after
/// the commissions' world entry), then every second the zone it stands in
/// (a grant) and its GoTo objectives, every three its Collect objectives'
/// items.
void settle_story_quests(ClientState& cs, const std::string& client_key);

/// Field 5, QuestGiverInfos: the marker over each starting-area character
/// that offers this player a quest now, and its point on the map
/// (protocol/emit/quest_codec.h; world/story_quest_state.h
/// story_giver_marks) -- one item a giver, in a block of its own as retail's
/// pkt1105, sent as it changes: a giver marked now and not before sent
/// whole; one that offers nothing any more sent with no map registration,
/// which is what takes the client's marker down (a delete would leave it);
/// one whose marker moves to another quest's map registration taken down
/// first and marked anew in the next block, a second later (the client adds
/// a map registration without dropping the last, story_giver_changes). Asked
/// after the book changed and every five seconds. With `quest_giver_markers`
/// off, or no book (`story_quests` off, no catalog: settle_story_quests),
/// nothing is marked, and what was is taken down.
void settle_story_givers(ClientState& cs, const std::string& client_key, const std::string& who,
                         const aoc::world::StoryQuestBook* book);

/// The Collect objectives' counts from what the bags hold now.
void refresh_story_holding(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           aoc::world::StoryQuestBook& book, const std::string& via);

/// A gathering tool worn while a ToolEquipped objective is counting (1440-1443's "Equip a Tool") is that
/// objective done: `story_tool_put_on` raises the event only at the moment a tool goes on, so a tool put on
/// before the quest started (or before the objective woke) would wait for an unequip and re-equip. Asked as
/// a quest starts and with the three-second look. A tool on a slot counts as it does when it is put on.
void reconcile_story_worn_tool(ClientState& cs, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, aoc::world::StoryQuestBook& book,
                               const std::string& via);

// ---- kills, attunements ---------------------------------------------------------------------------------

/// A kill (from award_kill, beside the commissions'): each running Kill
/// objective whose sets place the creature's spawn record counts it, and a
/// Collect objective's quest items it drops are rolled into the bags.
void credit_story_kill(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       uint64_t actor);

/// A kill's story-quest drops that found no corpse to lie on (a creature
/// with no loot of its own: drop_mob_loot's early returns): into the
/// killer's bags, as before the corpse had them. From award_kill, after the
/// loot's roll.
void settle_quest_drops(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                        uint64_t actor);
/// A kill's story-quest drops, until the corpse takes them (mob_loot.inl).
struct PendingQuestDrop {
    std::string killer, what;
    std::vector<aoc::items::RolledItem> items;
};
std::map<uint64_t, PendingQuestDrop> pending_quest_drops_;

/// A home set at Emberspring `name` (config/world/embersprings.json's): an
/// Interact objective waiting for an attunement there succeeds.
void credit_story_attunement(ClientState& cs, const std::string& client_key, const std::string& name);

// ---- dialogue ---------------------------------------------------------------------------------------------

/// The counting TurnIn objective a dialogue action completes or counts (1407's
/// "Here.", CompleteDialogueObjective on "Deliver Heartwood Roots to Tomumua
/// Rivermint"); null for any other action.
const aoc::world::StoryObjective* story_turn_in_of(const aoc::world::StoryQuestBook& book,
                                                   const aoc::world::DialogueAction& action);

/// Hands a turn-in's items over (world/story_quest_state.h
/// story_turn_in_takes): taken from the backpack, the quest storage and the
/// resource bags in one stored step, with the 236 Removes -- 1421's
/// Suspicious Bread from the Quest Items tab. With `dry_run`, only whether it
/// could. Why not, when fewer than the count are held -- then nothing is
/// taken.
std::optional<std::string> take_story_turn_in(ClientState& cs, const std::string& client_key,
                                              const aoc::world::CharacterSnapshot& state,
                                              const aoc::world::StoryObjective& o, bool dry_run);

/// Takes `quantity` of `item` -- or every one held, with `all` -- from the
/// back, the backpack, the quest storage and the resource bags in one stored
/// step, with the 236 Removes (a RemoveItem action: 1101's requisition slip
/// once Lynne has it, 1035's parts crate once Maryl has it, a quest crate at
/// its construction site; a quest object's RemoveItem response). A crate is
/// carried on the back (give_story_crate), so the one there goes first -- off
/// the back, a Remove from slot 53 and the speed back -- then any left in the
/// bags from before crates went on the back. What came of it, for the log;
/// fewer held than asked takes what there is.
/// `also`, when set, is a payment: the full `quantity` must be held (else "not enough held", nothing stored), and
/// `also` runs on the take's own transaction, after the inventory rows, so the take and what it pays for commit
/// together (citizenship.inl: the vouchers and the node row).
std::string take_story_items(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             uint64_t item, uint32_t quantity, bool all, const std::string& why,
                             const std::function<void(aoc::storage::pg::Session&)>& also = {});

/// An event the client would notify (EPlayerEventNotifyType): each counting
/// EventNotification objective of the type counts it (world/story_quest_
/// state.h `event`) -- a craft at a station (SuccessfulCraft, its recipe),
/// a processing claim, a gathering tool worn, a recipe learned, materials
/// come into the bags. Raised where the server carries the act out.
void story_event(ClientState& cs, const std::string& client_key, const std::string& type, uint64_t recipe = 0);

/// A gathering tool (pickaxe, axe, sickle, rod, bow) put on -- into an empty
/// tool slot or in place of another tool (items/gathering_tools.h) -- is a
/// story quest's ToolEquipped (1440-1443's "Equip a Tool"). Both ways a tool
/// goes on call it: a drag (ServerRequestStorageEvent, handle_storage_event)
/// and a right-click (ServerActivateItem, handle_item_activation).
void story_tool_put_on(ClientState& cs, const std::string& client_key, const aoc::items::InventorySnapshot& before,
                       const aoc::items::InventorySnapshot& after);

/// Items came into the bags (a purchase, a craft, a claim, loot): the
/// Collect objectives asked now rather than at the next three-second look,
/// and a material among them (Item.Resource.*) is a story quest's
/// MaterialItemAcquisition (1440-1443's "Gather Materials" -- this server has
/// no gathering, so a material bought or looted is what comes by one).
void story_items_changed(ClientState& cs, const std::string& client_key, const std::string& via,
                         const std::vector<uint64_t>& acquired = {});

/// Whether `item` is a material (an Item.Resource.* tag): what a worn
/// resource bag holds, and what MaterialItemAcquisition counts.
bool story_item_is_resource(uint64_t item);

/// A recipe (Item.Consumable.Recipe, which has no activation archetype)
/// used: it teaches the recipe design/recipe-items.json names (the item's
/// LearnableRecipeIds), which joins the character's recipe book
/// (player.known_recipes) in the same transaction that consumes the item --
/// a failed write keeps the item. A recipe the character knows is not
/// consumed ("You already know this recipe."). An item the file names no
/// recipe for is consumed and teaches nothing, as it did before the book.
/// Learning raises a story quest's ConsumableRecipe (1440-1443's "Learn a
/// Recipe") and sends the whole book (recipe_book.inl). False when the item
/// is no recipe.
bool learn_recipe_item(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       const aoc::items::ItemInstance& used);

/// Before a dialogue choice is carried out: why a turn-in among its actions
/// cannot be (the items are not held), so the dialogue does not go on as if
/// it had. Nothing when it can, or none is among them.
std::optional<std::string> story_turn_in_refusal(ClientState& cs, const std::string& client_key,
                                                 const std::vector<const aoc::world::DialogueAction*>& actions);

/// Consumes an altar/pedestal's key items (`SpawnRelic`) and starts the world relic rally timer
/// instead of placing the relic on the player's back (docs/node-relic-wire.md).
std::optional<std::string> trigger_pedestal_relic_rally(ClientState& cs, const std::string& client_key,
                                                        const aoc::world::CharacterSnapshot& state,
                                                        const aoc::world::DialogueAction& action,
                                                        std::string& said);

/// A dialogue's actions -- a node's OnEnter as it shows, a choice's as it is
/// taken -- on this character's quests. GiveItems rolls its tables; one that
/// completes a turn-in takes its items first, and is not done without them.
///
/// Actions that would complete a quest (every story quest here completes at
/// a talk or a hand-over whose objective has bShowQuestCompletionDialogue)
/// are held for the quest's QuestComplete window (`queue_story_completion`)
/// unless `confirmed` -- its Accept runs them -- and, as a commission's
/// completion is, refused while the quest's reward cannot be placed: paid
/// first in one stored step, and without room nothing is given, nothing is
/// completed, and talking again after making room completes it. True when
/// the actions were held or refused rather than run.
bool run_story_dialogue_actions(ClientState& cs, const std::string& client_key,
                                const std::vector<const aoc::world::DialogueAction*>& actions, const std::string& where,
                                bool confirmed = false);

/// A walk passed Automatic nodes on its way (`landing`): the actions of the
/// choices they took (DialogueCatalog::hop_actions: Bindur Flatfoot's
/// "Completes 0010", a legacy side quest's talk objective counted as the
/// greeting passes) run as it passes them, before the node it lands on
/// shows. True when they were held or refused.
bool story_hops_taken(ClientState& cs, const std::string& client_key, const aoc::world::DialogueLanding& landing,
                      const std::string& where);

/// The node `node_id` shows: the dialogue visits it (its OnExit runs when the dialogue ends, `story_dialogue_exited`),
/// then its OnEnter actions run (or are held for the quest's QuestComplete window). `enter` is false when the actions
/// that led here were held or refused (the Automatic nodes' choices it passed, a choice's own): the node shows all the
/// same, so it is visited, but its OnEnter does not run. True when the OnEnter actions were held or refused.
bool story_node_shown(ClientState& cs, const std::string& client_key, uint64_t node_id, bool enter = true);

/// The dialogue ended (`close_dialogue`, after its reset): the OnExit actions of the nodes it showed run, once each,
/// in the order they were first shown, through the handler a node's OnEnter goes through. The rule is ours, approved
/// on 2026-10-17 (#46 round 4): no capture shows when retail runs an OnExit (world/dialogue_exit.h). No
/// dialogue is open any more, so a completion they bring is paid at once, with no QuestComplete window to hold it.
void story_dialogue_exited(ClientState& cs, const std::string& client_key, const std::vector<uint64_t>& visited);

/// Pays a completed quest's reward in one stored step, as a commission's is
/// (commissions.inl complete_commission): every item where it belongs, then
/// the Adventuring XP and the node XP's line. Why not, when the bags have no
/// room -- then nothing is given, and the words end by telling the player to
/// make room and `again` ("speak with them again"; a quest object's "use it
/// again"). A crate goes onto the back or not at all (give_story_crate): with
/// one carried already, nothing is given and the words are retail's "Cannot
/// pickup crate.  Only one crate may be carried."; refused for any other
/// reason, a warning in the log and words that do not send the player to make
/// room, which cannot help. `said` gets what was given.
/// `also`: quests this reward completes, stored in the same transaction as the items (the inventory save's companion): a write that
/// fails gives nothing and refuses, never the reward given and the quest still open after a restart.
/// `kind`: what the reward is told to the drop log as; the item ledger's reason is its arrival_reason.
/// `stored`: any other rows that say the reward was given (the Destinies' paid markers, DestinyRelay::pay), written the same way, in the
/// inventory save's transaction, or alone in a transaction of their own when no item is given.
std::optional<std::string> give_story_reward_whole(ClientState& cs, const std::string& client_key,
                                                   const aoc::world::CharacterSnapshot& state,
                                                   const aoc::world::StoryReward& reward, std::string& said,
                                                   aoc::drop_log::Kind kind,
                                                   const std::string& again = "speak with them again",
                                                   const std::vector<aoc::world::StoryQuestInstance>* also = nullptr,
                                                   const std::function<void(aoc::storage::pg::Session&)>* stored = nullptr,
                                                   const std::vector<aoc::world::DialogueAction::Remove>* consumes = nullptr);

/// The name of the node the character stands in, for the node-XP line:
/// the city node of its zone of influence (design/city-nodes.json's
/// node_name: "Lionhold", "Bonfire").
std::string story_node_name(const ClientState& cs);
std::string story_node_name(uint64_t node);
/// design/city-nodes.json's names by node GUID, read once.
const std::map<uint64_t, std::string>& city_nodes_for_story();

/// The QuestComplete window over what shows (ESubDialogueType 1, inferred:
/// no capture holds an NPC's): the quest, its instance and the objective the
/// talk completes, its reward as the journal shows it; the actions that
/// complete it held until its Accept (answer_story_sub_dialogue).
void queue_story_completion(ClientState& cs, const std::string& client_key, const aoc::world::StoryQuestInstance& q,
                            uint64_t objective, const std::vector<const aoc::world::DialogueAction*>& actions,
                            const std::string& where);

/// F on a starting-area character, or the use of a quest object that opens
/// a dialogue (quest_objects.inl): what a quest has for `spawn`, before its
/// greeting -- a talk objective whose source it is, else a quest it offers
/// whose rule passes -- opened on the dynamic node. False when neither (the
/// greeting opens as before). A dialogue the client holds is closed first, its
/// OnExit actions run, before the character's state, the book, the context and
/// the talk are asked: they would show a quest the close is about to move
/// (Lenya's offer after Villager02_4 finishes IsLionholdSafe; #46 round
/// 4, review F3; test_dialogue_reopen).
bool open_story_dialogue(ClientState& cs, const std::string& client_key, const std::string& who,
                         const aoc::protocol::emit::FIntrepidNetworkGUID& actor, uint64_t spawn,
                         const std::string& name, uint64_t dialogue_root, double reach_cm);

/// The walk reached a Confirmation, AcceptQuest or TurnIn node: queued as a
/// sub-dialogue (QueuedSubDialogues, the treasure map's pkt63 layout) over
/// what shows, or -- with its switch off, or for a TurnIn -- taken at once.
/// `after`: a choice's actions that wait for a TurnIn node's hand-over (aoc::world::waits_for_hand_in).
void queue_story_sub_dialogue(ClientState& cs, const std::string& client_key, const std::string& who,
                              const aoc::protocol::emit::DialogueInstanceWire& shown, uint64_t node_id,
                              const std::vector<const aoc::world::DialogueAction*>& after = {});

/// A quest's completion window accepted (`answer_story_sub_dialogue`, #1084): when the dialogue then offers
/// nothing more -- the NPC's last words with no choice, or closed after a hand-over -- and `speaker` has a next part
/// for the player now (a talk objective whose source it is, a quest it offers: story_talk, as F asks), that part opens
/// in the same conversation, through `open_story_dialogue` as F on the NPC would open it. Before, the conversation
/// stopped on the last words and the next quest of a chain (Helmlord Avenmoor's A Shadow of Proof after Emberbound)
/// showed only once the player pressed F again. Nothing changes when the dialogue still offers a choice or waits on
/// another window, when the speaker is no story character (an item's dialogue), or with `continue_after_completion`
/// off (config/story-quests.json). Ours: no capture shows what retail does after the window.
void continue_story_talk(ClientState& cs, const std::string& client_key,
                         const ClientState::DialogueReplication::Active& speaker,
                         const aoc::protocol::emit::FIntrepidNetworkGUID& source);

/// 834 SubDialogue Accept or Decline, the answer to the queued one: a
/// Confirmation's Yes goes on to its OnSuccessNode, an AcceptQuest's Accept
/// starts the quest with the reward its offer showed; No or Decline shows
/// again what showed before it.
void answer_story_sub_dialogue(ClientState& cs, const std::string& client_key, bool accept, const std::string& via);

/// The walk reached a TurnIn node (retail's ItemTurnIn sub-dialogue, whose
/// window no capture holds): each counting TurnIn objective the node names is
/// handed over here -- its items taken (take_story_turn_in), the objective
/// completed as a dialogue would, behind the quest's QuestComplete window
/// when that completes it -- then the node's OnSuccessNode shows, or the
/// node's own words (Ash: "Leave 'em with me..."), or the dialogue closes.
/// Without the items: said with a callout, nothing taken, the dialogue closed.
/// `after`: the choice's actions that run with the hand-over, behind its own (aoc::world::waits_for_hand_in).
void hand_in_at_story_node(ClientState& cs, const std::string& client_key, const std::string& who,
                           const aoc::protocol::emit::DialogueInstanceWire& shown, const aoc::world::DialogueNode& node,
                           const std::vector<const aoc::world::DialogueAction*>& after = {});

/// What shows after a hand-over at TurnIn node `node` (over `shown`): the
/// node's OnSuccessNode -- a sub-dialogue queued, or the node it lands on --
/// or the node's own words with its choices, or, with neither, the dialogue
/// closes. With `words_shown` (the completion window showed over them), a
/// node with no choices and nothing after it closes rather than showing its
/// words again (the Fire Tender's "Have you got some more trash for the
/// fire?" after the quest is done).
void show_after_hand_in(ClientState& cs, const std::string& client_key, const std::string& who,
                        const aoc::protocol::emit::DialogueInstanceWire& shown, const aoc::world::DialogueNode& node,
                        bool words_shown = false);

// ---- 374 abandon ------------------------------------------------------------------------------------------

/// 374 names `instance`, which is no commission: a story quest's, abandoned
/// when it may be -- and its quest items taken (story_quest_items_leave), as
/// retail answered the treasure hunt's 374 with a 236 Remove of its map. A
/// sub quest and the running quest that waits for it go together
/// (StoryQuestBook::abandoned_with), and neither goes when one of them cannot
/// be abandoned. True when it named one.
bool abandon_story_quest(ClientState& cs, const std::string& client_key, const aoc::world::StoryGuid& instance,
                         const std::string& via);

// ---- GM commands (docs/chat-commands.md) --------------------------------------------------------------------

/// `!quest`.
void add_story_quest_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
