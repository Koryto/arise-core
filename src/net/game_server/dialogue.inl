// Included inside GameServer (game_server.h), after trading.inl.
//
// An NPC's dialogue (docs/trading.md "Dialogue"): G on a trader -- its
// ICD's third input, OpenDialogueV2, a 78 with ZoneID 2 -- opens the
// dialogue its population record names, and 834 ServerSelectDialogueChoice
// walks it.
//
// Nothing here is an RPC to the client. The dialogue is the controller's
// replicated CurrentDialogueInstance (protocol/emit/dialogue_codec.h), sent
// as a delta against what this connection holds (ClientState::dialogue):
// the greeting when it opens, the next node when a choice leads on, and
// every leaf back to its default when it closes. The graph is
// design/dialogues.json (world/dialogue_catalog.h).
//
// What each choice comes to, as retail answered its own (captures in
// docs/trading.md "Dialogue"):
//   * a choice that leads on: the next node, its choices offered;
//   * one that opens a store ("Take me to your wares.", "Certainly."): the
//     205 alone, the dialogue left as it is -- it stays usable once the
//     store closes (retail's Caravansary helper, caravan session pkt25371);
//   * an action response this server does not do (a warehouse): logged,
//     and the dialogue closes;
//   * a Teleport (an Elevator Attendant's "Ok."): the dialogue closes and the
//     player is moved to its place (action_teleports.inl; no capture holds
//     retail's);
//   * one that does nothing ("Good Day.", "Not today thanks."): the node is
//     exhausted and the dialogue closes;
//   * the freehold well's "Yes!" (ActionResponse_PurchaseFreehold): the estate
//     is bought (freehold_service.h, `well_purchase`), the outcome is told in
//     a callout, and then the dialogue closes -- once, so the client is sent
//     the one close and no second.
// It also closes when the player presses Esc (834 SubDialogue/Close), walks
// past the NPC's reach, loses sight of it, or interacts with anything else;
// and before G opens a dialogue again, so the greeting is a change the
// client sees.
//
// Any NPC with a dialogue can use `open_npc_dialogue`; today the traders do
// (`open_trader_dialogue`), the herbalists whose F opens a dialogue
// (vendors.inl), and a freehold's well, whose purchase window opens on a node
// of its own (`start_node`, freeholds_.well_used). A store is opened for a
// trader (its own) and for a vendor
// (the one the choice names, docs/trading.md "Vendors"); any other NPC's
// store is not stocked here, and its choice closes the dialogue.

const aoc::world::DialogueCatalog& dialogue_catalog();
std::string dialogue_node_text(uint64_t node_id);
std::string dialogue_choices_text(const aoc::protocol::emit::DialogueInstanceWire& instance);
bool send_dialogue(ClientState& cs, const std::string& client_key,
                   const aoc::protocol::emit::DialogueInstanceWire& next, size_t& bits,
                   const aoc::protocol::emit::BunchWriter* then = nullptr);
bool close_dialogue(ClientState& cs, const std::string& client_key, std::string_view why,
                    const aoc::protocol::emit::BunchWriter* then = nullptr);
bool open_npc_dialogue(ClientState& cs, const std::string& client_key, const std::string& who,
                       const aoc::protocol::emit::FIntrepidNetworkGUID& npc, const std::string& npc_name,
                       uint64_t root_id, const std::string& outpost, double reach_cm, uint64_t target_node = 0,
                       uint64_t start_node = 0, const aoc::protocol::emit::PlainItemWireState* item = nullptr);
void open_item_dialogue(const std::string& client_key, const aoc::item_dialogue::ItemDialogueOpen& open);
std::string dialogue_hidden_text(uint64_t node_id, const aoc::world::DialogueContext* context);
void log_trader_dialogue();
void open_trader_dialogue(ClientState& cs, const std::string& client_key, const std::string& who,
                          const TraderSite& trader, const aoc::world::TradeOutpost& outpost);
bool run_ending_choice_actions(ClientState& cs, const std::string& client_key, const std::string& who,
                               const std::vector<const aoc::world::DialogueAction*>& quest_actions,
                               const std::string& picked, uint64_t teleport_response);
void handle_dialogue_response(ClientState& cs, const std::string& client_key, const uint8_t* data,
                              size_t data_len, size_t pos, uint64_t payload_bits);
void settle_dialogue(ClientState& cs, const std::string& client_key);
