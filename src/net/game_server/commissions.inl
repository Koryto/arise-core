// Included inside GameServer (game_server.h), after crate_drop.inl.
//
// C5 of docs/crafting.md: the commission boards and turn-in boxes of the six
// starting areas, and the commissions they offer (design/commissions.json,
// world/commission_catalog.h; the rules are world/commission_state.h, the
// wire protocol/emit/quest_codec.h and commission_board_codec.h):
//
// * The boards and boxes stand as world objects, placed once at startup and
//   opened to a connection within the world objects' radius by the stations'
//   rules (world_objects.inl's tick calls `tick_commission_boards`), with
//   their own ClientState::commission_views (net/emitters/
//   commission_board_emitter.h, turn_in_box_emitter.h).
// * F on a board (78) sends the board's list for this character --
//   AAoCPlayerController::CurrentCommissionBoard, handle 56, a controller rep
//   block, only when it differs from the last one sent -- then 190
//   ClientOpenCommissionBoardDialog. F on a box sends 191
//   ClientOpenCommissionTurnInWindow with its node.
// * 718 accepts the preview it names: the commission is stored (migration
//   44, storage/postgres/quest_store.h), added to the controller's
//   QuestConsumerComponent (field 2, the quest; field 3, its objective's map
//   circles, a kill's or a go-to's -- docs/crafting.md C5c; field 4, its
//   variables), and the Started toast shows. World entry sends the active
//   ones again, circles included, in as many blocks as one reliable payload
//   takes (features/commissions/net/commission_quest_blocks.h); a completion
//   or an abandon deletes them from all three.
// * A board is known by its id (CommissionBoardRow::id, "<place>:<kind>" for
//   these): a connection's previews and open windows are kept by it
//   (ClientState::commission_previews), a commission remembers it
//   (CommissionInstance::board), and `commission_board_site` answers it with
//   the board's CommissionBoardSite, which the list, the window and the
//   accept work on. The boards and drop boxes of the nodes (PlotActors) are
//   the same windows, F on them is NodeBoardInteraction's (features/
//   commissions/net/node_board_interaction.h), their id is "plot:" and their
//   spawn key, and `commission_board_site` asks it for those.
// * Progress: a kill of a creature whose spawn record is among the
//   commission's `spawns` (`credit_commission_kill`, from award_kill: for a
//   starter-board kill the records its targets place, for a node board's kill
//   the credit records of its TagQuery, whose creature's asset must be one of
//   the row's `assets` too, #1684), a delivery at a drop box
//   (994), or `!commission progress`: field 4's item again whole with the
//   new Count; at the objective's count the variables say it is done and
//   field 2 marks the objective bRewardAggregated. A harvest counts toward the
//   Gather commissions of its interaction and the bags' contents set the Collect
//   ones (features/commissions/net/commission_progress.h; #170), and a
//   fishing commission's Collect, once done, wakes its TurnIn, which the drop
//   box takes (994).
// * 719 completes a done one from the quest journal, anywhere: the reward
//   items onto equal stacks held, else as new stacks (the 236 Adds with
//   "Acquired"), the XP, the node-XP line, the Completed toast, and the
//   quest's deletes from fields 2 and 4 (retail's pkt530-575 order).
// * 374 abandons: the deletes and the Abandoned toast.
// * The QuestConsumerComponent is exported under the controller, XPTracker
//   + 6 as retail's, once the character is in the world; the heartbeat then
//   reads the character's commissions and sends the active ones.
// * `!commission` and `!goboard` (docs/chat-commands.md).
// * The Mayoral Commission Board (C3, the end of this file; docs/mayor-commissions.md "The Mayoral board"): F on a node's
//   (NodeBoardInteraction) sends 229 with the node's bought mayoral commissions, and a card's 382 takes one through
//   accept_commission, its QuestPreviewGuid the bought commission's guid.

/// One board or drop box standing at a place.
struct CommissionSite {
    bool board = true;
    size_t row = 0;                      // its index in the catalog's boards() or boxes()
    std::string id;                      // "<place>:<kind>"
    std::string place, place_name;
    std::string kind;                    // a board's starting_area/artisan; a box's legacy/commission
    aoc::net::CommissionBoardPlacement board_placement;
    aoc::net::TurnInBoxPlacement box_placement;

    const aoc::protocol::emit::FIntrepidNetworkGUID& actor() const {
        return board ? board_placement.actor : box_placement.actor;
    }
    aoc::protocol::emit::FIntrepidNetworkGUID interactable() const {
        return board ? aoc::net::CommissionBoardEmitter::interactable(board_placement.actor)
                     : aoc::net::TurnInBoxEmitter::interactable(box_placement.actor);
    }
    std::array<double, 3> at() const {
        return board ? std::array<double, 3>{board_placement.x_cm, board_placement.y_cm, board_placement.z_cm}
                     : std::array<double, 3>{box_placement.x_cm, box_placement.y_cm, box_placement.z_cm};
    }
    double yaw() const { return board ? board_placement.yaw_deg : box_placement.yaw_deg; }
    /// "Aven's End's commission board", "Bonfire Trade Outpost's Artisan
    /// board", "... Commission Drop Box".
    std::string label() const {
        if (!board) return place_name + "'s Commission Drop Box" + (kind == "legacy" ? "" : " (commission)");
        return place_name + (kind == "artisan" ? "'s Artisan commission board" : "'s commission board");
    }
};
std::vector<CommissionSite> commission_sites_;
bool commissions_initialized_ = false;

/// The QuestConsumerComponent's place in the player's NetGUID block:
/// XPTracker (+23) + 6, as retail's is (docs/crafting.md C5b); stably named
/// (odd), clear of the bags' dynamic +26, +28, ...
static constexpr uint64_t kQuestConsumerOffset = 29;
uint64_t quest_component_guid(const std::string& client_key);

const aoc::world::CommissionCatalog& commission_catalog();

/// A new FGuid, never zero.
static aoc::world::CommissionGuid new_commission_guid();

/// Stands every board and box design/commissions.json places at the places
/// config/crafting.json stands, and builds each open once: a placement the
/// emitters refuse stops the server here.
bool initialize_commission_boards();

std::optional<double> distance_to_point(const ClientState& cs, const std::array<double, 3>& p) const;

/// One connection's pass over the boards and boxes, from tick_world_objects,
/// by the stations' rules (tick_crafting_stations).
void tick_commission_boards(ClientState& cs, const std::string& client_key);

/// Closes site `index` for this connection and gives its channel back.
bool let_go_of_commission_site(ClientState& cs, const std::string& client_key, size_t index, const std::string& who);

// ---- a character's commissions (migration 44) ----------------------------

/// Every character's commissions, by character id, read from migration 44's
/// table by the first connection of that character to need them.
std::map<std::string, aoc::world::CommissionBook> commission_books_;

aoc::storage::pg::QuestStore& quest_store();
std::optional<aoc::storage::pg::QuestStore> quest_store_;

/// This connection's character's commissions: read from the store the first
/// time (a failed read is tried again 30 s later). Null while they cannot
/// be read.
aoc::world::CommissionBook* commission_book(ClientState& cs, const aoc::world::CharacterSnapshot& state);

void store_commission(const aoc::world::CharacterSnapshot& state, const aoc::world::CommissionInstance& c);
void forget_commission(const aoc::world::CharacterSnapshot& state, const aoc::world::CommissionGuid& instance);

/// "2/4", and for a commission with a second objective "10/10 then 3/10".
std::string commission_counts(const aoc::world::CommissionInstance& c);

/// "Outside Society (RVR_BASE_COM_AvensEnd_Slay_Bandits_Common) 2/4 Active at avens_end:starting_area".
std::string commission_text(const aoc::world::CommissionInstance& c);

/// What the character carries, by item record -- the backpack, the quest storage and the worn bags
/// (InventorySnapshot::for_each_carried): what a Collect counts, a story quest's (refresh_story_holding) and a
/// commission's (CommissionProgress::holding) alike. A character with no stored inventory carries nothing (an empty
/// map); nullopt while the bags cannot be read.
std::optional<std::map<uint64_t, int64_t>> carried_item_counts(const aoc::world::CharacterSnapshot& state);

// ---- the QuestConsumerComponent ------------------------------------------

/// The controller's QuestConsumerComponent, exported by name under the
/// controller as retail's is -- XPTracker + 6 -- in an exports-only bunch on
/// the controller's channel, before any block names it.
bool export_quest_component(ClientState& cs, const std::string& client_key);

/// One block on the controller channel with the given fields.
bool send_quest_fields(ClientState& cs, const std::string& client_key,
                       const std::vector<std::pair<uint32_t, const aoc::protocol::emit::BunchWriter*>>& fields,
                       size_t& bits);

uint32_t quest_replication_id(ClientState& cs, const aoc::world::CommissionGuid& instance);

/// "fields 2, 3 and 4" or "fields 2 and 4", for the log.
static const char* quest_fields_text(bool with_markers);

/// "circle at (-845417, 652661) radius 22712", each marker the map shows,
/// as the wire rounds it -- a commission's own, or a point's of a multi-step go-to.
static std::string commission_circles_text(const std::vector<aoc::world::CommissionMarker>& markers);

/// Who a commission's Currency is shown and paid to at `node` (world::commission_currency_paid; docs/mayor-commissions.md
/// "Currency"): a citizen or the mayor of it (node_citizen_of), and the rank of their reputation with it. nullopt under
/// AOC_COMMISSION_CURRENCY=off (read once), and for no character: then no Currency is shown or paid.
std::optional<aoc::world::CommissionPayee> commission_payee(const std::string& character_id, int64_t node) const;

/// Runtime XP scaling for `client_key`'s commission reward previews (adventuring/profession live rates + player
/// multipliers and player-level/rate-scaled node XP), matching complete_commission (#1995).
aoc::world::CommissionXpScale commission_xp_scale(const std::string& client_key);

/// The Currency `commission`'s field-2 item shows `character_id` at `node` now, each CurrencyDef id and amount
/// (commission_reward_wire's lines for commission_payee): what complete_commission would pay this moment. Empty for a row
/// without currency, and under AOC_COMMISSION_CURRENCY=off.
std::vector<std::pair<uint64_t, int32_t>> commission_currency_shown(const std::string& character_id,
                                                                    const aoc::world::Commission& commission,
                                                                    uint64_t node) const;

/// Fields 2 and 4 with `changed` (whole items) against what the client
/// holds; `with_quest` false sends field 4 alone. With the quest, a
/// commission that has map markers (a kill's circles, a go-to's override
/// circle; a turn-in has none) or is a Gather (an empty item, no circles:
/// pkt476), whose objective is not done and whose markers the client does not
/// hold yet -- an accept, or world entry after a login -- adds its field-3
/// item, the fields in retail's order 2, 3, 4 (pkt202); a done one adds none
/// (the client hides a marker whose objective is no longer Active).
/// One commission is one block. World entry sends all the character holds, and
/// CommissionQuestBlocks deals them into as many blocks as one reliable payload
/// takes (ReliableActorFragments::kMaxPayloadBits). They go in order, each
/// block's keys and marker ids moved on once it went, and the first that does
/// not go ends the send: the next block builds on the one before it.
/// `bits` is the size of the blocks tried, one that did not go included;
/// `markers_sent` is how many field-3 items went and `blocks_sent` how many
/// blocks. True when every block went. A commission whose block alone does not
/// fit is left out and said in the log, and does not make it false: sending it
/// again would leave it out again.
bool send_commission_items(ClientState& cs, const std::string& client_key,
                           const std::vector<const aoc::world::CommissionInstance*>& changed, bool with_quest,
                           size_t& bits, size_t* markers_sent = nullptr, size_t* blocks_sent = nullptr);

/// The quest's deletes from fields 2 and 4 (pkt575), and from field 3 when
/// the client holds its map markers -- the circle goes. Retail was not seen
/// deleting field 3 (its client hides a marker whose objective is not
/// Active); the delete keeps the client's cache as the server's. A multi-step
/// go-to has one field-3 item for each point it sent a circle for, under the
/// point's own ReplicationID (commission_step_guid of the row's objective
/// instance): every one the client holds goes, a point already reached
/// included (the client hid its circle and still holds the item), and the
/// point's id is forgotten with the quest's. `commission_row` is the row as
/// the book held it, so the points are named from it: callers hand it over
/// before the book forgets it.
/// `markers_removed`, when given, says whether field 3's went too.
bool send_commission_removed(ClientState& cs, const std::string& client_key,
                             const aoc::world::CommissionInstance& commission_row, size_t& bits,
                             bool* markers_removed = nullptr);

/// Field 2 again for each held commission whose Currency is not what its item last showed (cs.quests.currency_shown): the
/// player's rank or citizenship with the commission's node moved since it went -- a completion's or a buy order's reputation,
/// a crate's, `!noderep`, a join, a renounce, `!mayor`. complete_commission pays at the standing of the moment it completes,
/// so the journal follows that standing and shows what completing pays (retail's accept-time or completion-time rule is
/// UNKNOWN, docs/mayor-commissions.md "Currency"). From settle_commissions, each second; the client replaces the item it
/// holds under the same ReplicationID. A send that did not go is tried again the next second.
void refresh_commission_currency(ClientState& cs, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state, const aoc::world::CommissionBook& book);

/// A quest toast: ECalloutType 15, EChatCategory 6, the title and NCS/<key>
/// (Quest_Toast_Started, _Completed, _Abandoned), as retail's.
bool send_quest_toast(ClientState& cs, const std::string& client_key, const std::string& title, const char* key,
                      uint64_t toast);

/// The book is full: retail's toast (quest_limit_callout). At 30 the client's card takes no click and says nothing, so no 718
/// or 382 comes for accept_refusal to answer; this says it when a board opens on a full book and on the accept that fills one,
/// moments this server chose (#601, docs/crafting.md, C5 "A character's commissions").
void send_quest_limit_toast(const std::string& client_key, const std::string& who, const std::string& where);

/// Retail's node-XP line after a completion (pkt532): Node/PlayerNodeExperience
/// with the node's name and the amount, type 0, chat 48. It only says what
/// the reward names: the node earns it in earn_node_experience (node_experience.inl). The amount is said at
/// AOC_NODE_XP_RATE, as the node earns it.
bool send_node_experience_callout(ClientState& cs, const std::string& client_key, const std::string& node_name,
                                  int32_t amount);

/// The heartbeat: once the character is in the world, its commissions read
/// and the active ones sent -- fields 2 and 4 whole, and field 3 with the map
/// circles of those not done, in as many blocks as one reliable payload takes
/// (send_commission_items), the first against the keys the connection holds
/// (0 after a login), each next one against the block before. Once they are
/// all sent, each second: a go-to commission whose holder stands in its area
/// is advanced by one (CommissionBook::arriving, which asks
/// world/goto_arrival.h), so the client is told it is done and the 719
/// completes it like any done one; a multi-step go-to whose holder stands in
/// the area of a point that is awake reaches that point instead
/// (CommissionProgress::reach) and is done at its last.
void settle_commissions(ClientState& cs, const std::string& client_key);

// ---- F on a board or a box ------------------------------------------------

/// The site whose interactable a 78 names.
std::optional<size_t> commission_site_of(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable) const;

/// A C5 board's site as the board site the list, the window and the accept work on. Its refresh window is the one
/// board class's (design/commissions.json's board_class) all of C5's boards share; a node board's is its t61 record's,
/// NodeBoardInteraction::site_of. The list, the window and the accept read the window from the site alone.
aoc::world::CommissionBoardSite commission_board_site_of(const CommissionSite& site);

/// The board whose id is `id`, with where it stands and what it offers; nothing
/// for an id no board has. The one place a 718 finds the board of a preview:
/// a C5 board's id is its row's ("<place>:<kind>"), a node's is "plot:" and its
/// spawn key (NodeBoardInteraction::board_site). A drop box has the id of the
/// board beside it and is never the answer.
std::optional<aoc::world::CommissionBoardSite> commission_board_site(const std::string& id);

/// How far F reaches: a board's ICD 360 + 100 cm, a box's 200 + 30 plus this
/// server's own 1.5 m (TurnInBoxClass::press_reach_cm, which the nodes' boxes
/// reach by as well).
double commission_reach_cm(const CommissionSite& site);

/// A drop box's window (191, with its node), and `id` kept as the open one:
/// a box of C5's and any other's open the same.
void open_turn_in_window(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const std::string& id, const std::string& label, uint64_t node);

/// A board's list for this character (handle 56) and its window (190), the
/// board's id kept as the open one, and the offers said in the log. `site` is
/// any board's: a C5 board's, or another's that a resolver answers. True once
/// the window went out; false when it did not open (the commissions could not
/// be read, which a callout says, or the window could not be sent).
bool open_commission_board(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           const aoc::world::CommissionBoardSite& site);

/// A 78 on a board's or a box's IC, from `handle_interact` before the
/// stations: a board's list and its window, or a box's window. True when the
/// 78 named one, whatever came of it.
bool handle_commission_interact(ClientState& cs, const std::string& client_key,
                                const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// The previews of `site`'s board for this connection, by its id, new at each refresh (send_board_list puts a held
/// commission's back).
ClientState::CommissionPreviews& board_previews(ClientState& cs, const aoc::world::CommissionBoardSite& site,
                                                double refresh);

/// The board's list for this character (handle 56), sent when it differs
/// from the last one sent. True when it went out.
bool send_board_list(ClientState& cs, const std::string& client_key, const aoc::world::CommissionBoardSite& site,
                     const aoc::world::CommissionBook& book);

// ---- 718 accept -----------------------------------------------------------

/// Says no: the callout and the log line.
void refuse_commission(ClientState& cs, const std::string& client_key, const std::string& who,
                       const std::string& what, const std::string& callout, const std::string& why);

/// The board nearest the player, and how far; nothing when none is known.
std::optional<std::pair<size_t, double>> nearest_commission_board(const ClientState& cs) const;

/// Accepts `commission` from the board `site` for this character: stored,
/// added to fields 2 and 4, the Started toast. Why not, else.
std::optional<std::string> accept_commission(ClientState& cs, const std::string& client_key,
                                             const aoc::world::CharacterSnapshot& state,
                                             const aoc::world::CommissionBoardSite& site,
                                             const aoc::world::Commission& commission,
                                             const aoc::world::CommissionGuid& preview, const char* via);

/// 718 ServerNCSBoardAcceptCommission: the preview it names, at the board
/// whose list this connection holds -- accepted only while the board's list
/// for the window now still offers its quest. A dialog held open over a
/// refresh keeps the previews of the window before, and a commission that
/// fell off the list is refused, one completed in that window among them
/// (completed_since is held against this window's refresh and would let it
/// through, a repeat every window).
void handle_accept_commission(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                              size_t pos, uint64_t payload_bits);

// ---- progress ---------------------------------------------------------------

/// Adds `n` to one of this character's Active commissions, stores it and
/// sends field 4's item again (and field 2's at the count); what happened.
std::string advance_commission(ClientState& cs, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, aoc::world::CommissionBook& book,
                               aoc::world::CommissionInstance& c, uint32_t n, const std::string& why,
                               bool stored = false);

/// A commission whose count has just moved by `added`: stored (unless `stored`: the caller's transaction did it), field 4's
/// item sent again, and field 2's too when `with_quest`; what happened.
std::string report_commission(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                              const aoc::world::CommissionInstance& c, uint32_t added, const std::string& why,
                              bool stored, bool with_quest);

/// A kill (from award_kill): each of the killer's Active kill commissions
/// whose `spawns` hold the creature's spawn record counts it (for a
/// starter-board kill the records its targets place, for a node board's or a
/// mayor's kill the credit records of its TagQuery, and then only when its `assets` hold
/// the creature's asset, its placement's definition_guid: Commission::credits_kill_of).
void credit_commission_kill(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                            uint64_t actor);

// ---- 719 complete, 374 abandon ------------------------------------------------

// Each reward goes to the container its item belongs in, as retail's do
// (the fighter's complete_commission): a resource -- a glint,
// Certificate_T*_Glint, tagged "item.resource.cert" -- into a worn resource
// bag that takes it (pkt531: Dim Glint x1 to the bag's cell 0), anything
// else -- the coffers and the Commissioner's Cache, untagged -- into the
// backpack (pkt530: the cache x3 to slot 7). craft_items routes them so.

/// The rewards of `commission` bound for a resource bag (`resource`) or the
/// backpack, as "Dim Glint x1, Dull Glint x8".
std::string reward_lines(const aoc::world::Commission& commission, bool resource);

/// Why the rewards cannot go where they belong before anything is made: a
/// resource with no worn bag to go in -- every worn resource bag takes every
/// resource (ItemDefinition::bag_accepts). Room is craft_items' to find.
std::optional<std::string> reward_bag_refusal(const aoc::world::CharacterSnapshot& state,
                                              const aoc::world::Commission& commission);

/// Where each new stack went, for the log: "Worn Riverlands Mercenary's
/// Coffer x1 to backpack slot 7, Dim Glint x1 to resource bag 23 cell 0".
std::string reward_places(const aoc::items::EquipmentService::CraftResult& made);

/// What a mayoral commission's completion paid, after its 236 Adds and before its XP, in buy_order_announce_payment's order
/// (retail's of a crate delivery and a buy-order turn-in; INFERRED for a commission, no capture holds one): OwnerInfo's
/// reputation (field 13), then for the scrip the 266 in Node_Currency_Tier and the wallet, then the 115 Node/ReputationGained
/// callout. Nothing for a commission that paid neither. False when a message that was due did not go.
bool announce_commission_payout(ClientState& cs, const std::string& client_key, int64_t node, int64_t scrip,
                                int64_t reputation);

/// Completes a done commission: the rewards (236 Adds) onto the equal stacks
/// held, else as new stacks, each in its own container, the XP, the node-XP
/// line, the Completed toast, the deletes -- retail's order (the fighter's
/// pkt525-575). Why not, else; a container that cannot take its rewards
/// gives nothing, and the commission stays done, to complete again.
/// A mayoral commission also pays its Currency (commission_payee, docs/mayor-commissions.md "Currency"): the scrip and a
/// citizen's reputation, stored with the items, and announced after the 236 Adds (announce_commission_payout).
std::optional<std::string> complete_commission(ClientState& cs, const std::string& client_key,
                                               const aoc::world::CharacterSnapshot& state,
                                               const aoc::world::CommissionGuid& instance, const char* via);

/// 719 ServerNCSCompleteCommission: the quest it names, wherever the player
/// stands. Retail's Complete button is the quest journal's
/// (WBP_CommissionRewards in WBP_JournalQuestDetails; "Collect All" sends one
/// 719 a commission): UCommissionRewards::HandleCompleteCommissionClicked
/// sends the quest's InstanceGuid and nothing else, and the fighter's 719
/// (pkt525) follows no board interaction. No board, no distance.
void handle_complete_commission(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                                size_t pos, uint64_t payload_bits);

/// Abandons one: out of the book and the store, the deletes, the toast.
std::optional<std::string> abandon_commission(ClientState& cs, const std::string& client_key,
                                              const aoc::world::CharacterSnapshot& state,
                                              const aoc::world::CommissionGuid& instance, const char* via);

/// 374 ServerAbandonQuests: each quest it names that is one of this
/// character's commissions.
void handle_abandon_quests(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                           size_t pos, uint64_t payload_bits);

// ---- 994 turn-in ------------------------------------------------------------

/// The bits of a 994, for the log: a derived layout shows up at once when
/// it is wrong (R3).
static std::string payload_bit_text(const uint8_t* data, size_t pos, uint64_t bits);

/// 994 ServerTurnInItems at a drop box: each delivery's stacks, found by
/// their GUIDs in the bags, taken in one stored step up to what the
/// objective still needs; the Removes; the count. A delivery that takes
/// nothing is sent back in 295.
void handle_turn_in_items(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                          size_t pos, uint64_t payload_bits);

// ---- GM commands (docs/chat-commands.md) ------------------------------------

/// `!commission` and `!goboard`.
void add_commission_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);

// ---- the Mayoral Commission Board (C3; docs/mayor-commissions.md "The Mayoral board") --------------------------------------

/// A row's FRewardInstance as the 228 and the 229 carry it (mayor_commission_codec.h's struct; QuestCodec's has the same leaves).
static aoc::protocol::emit::RewardInstance mayoral_reward_of(const aoc::protocol::emit::RewardInstanceWire& wire);

/// When a bought mayoral commission was bought: its expiration less its record's expiration term
/// (MayorCommissionCatalog::terms(record): 24 h for a War one, 48 h for the rest), on the synchronized clock its expiration is on.
double mayoral_bought_at(uint64_t record, int64_t expiration) const;
double mayoral_bought_at(const aoc::world::MayorActiveCommission& active) const;

/// The character completed this bought commission and its record allows one completion (world::mayoral_completed_already, keyed
/// on the purchase's CommissionInstanceGuid): the card's bPlayerAlreadyCompleted, and what a 382 for it is refused for.
static bool mayoral_completed_already(const aoc::world::CommissionBook& book, const aoc::world::Commission& row,
                                      const aoc::world::MayorActiveCommission& active);

/// F on a node's Mayoral board (NodeBoardInteraction, within its reach): 229 ClientReceiveMayoralCommissions with each of
/// the node's bought commissions running (MayorCommissions::client_list, read only) for this character -- the client opens
/// its "Mayoral Commission Board" window on it, and only on it -- sent by MayorCommissions::open_board, with the ordinary
/// window 190 after it only when AOC_MAYORAL_BOARD_DIALOG=1 (a probe), and the board kept as the open one for the 382. A
/// card's reward is the one its row pays (the record's table at its level); a record with no row shows the 228's
/// (client_list's), and its 382 is refused. No purchase, no card: the client says "No mayoral commissions available" itself.
void open_mayoral_board(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                        const aoc::net::MayoralBoardPress& board);

/// The board a mayoral commission is taken at, as accept_commission takes a site: its row the Mayoral board's ("plot:" and the
/// spawn key, its node, where it stands, the one record), and a refresh no completion reaches -- the repeat rule is the bought
/// commission's own (mayoral_completed_already), not a board's window.
aoc::world::CommissionBoardSite mayoral_site(const ClientState::MayoralBoardWindow& board, uint64_t record) const;

/// 382 ServerActivateMayoralCommission: the card a player clicked on the Mayoral board this connection was sent last (229). The
/// guid is the bought commission's (CommissionInstanceGuid); it must still run at that board's node, below its completion
/// count, with a row this server plays, the player within 10 m of the board and not having completed this bought commission
/// (unless its record allows that; mayoral_completed_already). Then accept_commission takes it as a 718 takes a preview: stored, fields 2/3/4 and the Started
/// toast, with QuestPreviewGuid = the card's guid, which is how the client's card finds the player's quest. Retail's reply
/// to a 382 is not captured; this is 718's. Every refusal is a callout and a log line.
void handle_activate_mayoral_commission(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                                        size_t pos, uint64_t payload_bits);

/// `!mayorcom`'s answer for one node (node_commands.inl, docs/chat-commands.md): `verb` empty lists what runs there, "all"
/// starts every free slot of its pool, "done" brings every one running there to its count (MayorCommissions::gm_finish, retail's
/// ServerGMAddParticipationCompletionToMayoralCommission (555) for all instances; the reply names the node boons that gave),
/// "wartoken" gives the node one war token alone (MayorCommissions::gm_grant_war_token, retail's ServerGMGrantNodeWarToken), anything
/// else is a commission of its pool (a word of its name or title, or its id) to start -- MayorCommissions::gm_start, retail's
/// ServerGMAddAndStartMayoralCommission (546) without the treasury.
std::vector<std::string> mayoral_command(int64_t node, const std::string& label, const std::string& verb);
