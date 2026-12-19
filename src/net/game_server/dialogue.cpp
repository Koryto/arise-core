// Out-of-line GameServer members split from dialogue.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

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

const aoc::world::DialogueCatalog& GameServer::dialogue_catalog() { return catalogs_.dialogue_catalog(config_.design_directory); }


/// A node as the log names it: its id, its record's name and its text.
std::string GameServer::dialogue_node_text(uint64_t node_id) {
    const auto* node = dialogue_catalog().node(node_id);
    if (!node) return fmt::format("{:#x}", node_id);
    return fmt::format("{:#x} {} \"{}\"", node_id, node->name, node->text);
}


/// The choices an instance offers, as the log names them: 0 "What is it
/// you do?", 1 "Take me to your wares.", ...
std::string GameServer::dialogue_choices_text(const aoc::protocol::emit::DialogueInstanceWire& instance) {
    std::string out;
    for (const auto& offered : instance.choices) {
        const auto* node = dialogue_catalog().node(offered.node);
        const auto* choice = node ? node->choice(offered.index) : nullptr;
        if (!out.empty()) out += ", ";
        out += fmt::format("{} \"{}\"", offered.index, choice ? choice->text : std::string("?"));
    }
    return out.empty() ? std::string("nothing") : out;
}


/// Takes this connection's CurrentDialogueInstance to `next`: the delta
/// against what it holds, on the controller channel, reliably. True when
/// the client now holds `next` (nothing to send counts); `bits` is what
/// went out. `then` is a block that goes out in the same bunch behind the
/// delta (or alone when there is no delta): a certification trainer's
/// answer is the dialogue's reset and the field-5 delta together (pkt387).
bool GameServer::send_dialogue(ClientState& cs, const std::string& client_key,
                   const aoc::protocol::emit::DialogueInstanceWire& next, size_t& bits,
                   const aoc::protocol::emit::BunchWriter* then) {
    namespace emit = aoc::protocol::emit;
    bits = 0;
    auto block = emit::DialogueCodec::instance_update(cs.dialogue.sent, next);
    if (!block && !then) return true;
    if (then) {
        emit::BunchWriter whole;
        if (block) whole.write_bit_range(block->data(), 0, block->bit_pos());
        whole.write_bit_range(then->data(), 0, then->bit_pos());
        block = std::move(whole);
    }
    if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel, *block)) return false;
    bits = block->bit_pos();
    cs.dialogue.sent = next;
    return true;
}


/// Closes this connection's dialogue: every leaf of the instance back to
/// its default, so the client's window closes. Once is enough: a dialogue
/// already closed sends nothing (the client's Esc can arrive twice in one
/// packet, caravan session pkt26726). `then` goes out in the same bunch
/// behind the reset (`send_dialogue`), and alone when the dialogue is
/// already closed. False when the bunch could not be sent.
///
/// Every close of a dialogue comes here -- a choice that ends it, Esc, the player walking away, a dialogue that opens
/// again over it -- and the OnExit actions of the nodes it showed run when it does, after the reset (`story_dialogue_exited`):
/// a rule of ours, approved on 2026-10-17 (#46 round 4; world/dialogue_exit.h). They run when the bunch could not
/// be sent too: the dialogue is over on this side either way. A client that disconnects or times out never comes here:
/// `forget_connection_locked` erases its record, dialogue and all, and takes the character out of the world, so no exit
/// runs for it (nothing calls close_dialogue on that path, and the quest state is saved as it stands).
bool GameServer::close_dialogue(ClientState& cs, const std::string& client_key, std::string_view why,
                    const aoc::protocol::emit::BunchWriter* then) {
    size_t bits = 0;
    if (cs.dialogue.sent.empty() && !cs.dialogue.active) return !then || send_dialogue(cs, client_key, {}, bits, then);
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const std::string npc = cs.dialogue.active ? cs.dialogue.active->npc_name : std::string("an NPC");
    // The nodes it showed, out of the dialogue before the reset takes it.
    std::vector<uint64_t> visited;
    if (cs.dialogue.active) visited = std::move(cs.dialogue.active->visited);
    const bool closed = send_dialogue(cs, client_key, {}, bits, then);
    cs.dialogue.active.reset();
    if (closed)
        spdlog::info("[Dialogue] {}'s dialogue with {} closes: {} ({} bits)", who, npc, why, bits);
    else
        spdlog::warn("[Dialogue] {}'s dialogue with {} could not be closed ({}): the controller channel "
                     "takes nothing yet", who, npc, why);
    story_dialogue_exited(cs, client_key, visited);
    return closed;
}


/// Opens dialogue `root` on this connection, from the NPC standing as
/// `npc` (its actor, which the instance names as its source): the root's
/// greeting and the choices it offers. A dialogue still open is closed
/// first, or a greeting the client already holds would send nothing and
/// open no window -- and before the context and the greeting are walked: the
/// close runs the OnExit actions of the nodes the old dialogue showed
/// (close_dialogue), which move the quest book those ask (#46 round 4,
/// review F3; test_dialogue_reopen). `outpost` is a trader's, empty for any other NPC;
/// `reach_cm` is how far a choice is taken from and where the dialogue
/// closes. `target_node` is the node the NPC belongs to (0: none), which
/// Node_GetActorCityNode(GetInteractionTarget()) answers for the whole
/// dialogue. `start_node` (0: none) opens the dialogue on that node, the way
/// a dynamic entry is opened (DialogueCatalog::dynamic_instance), instead of
/// on the root's greeting, and walks it with no context: only the choices
/// with no requirements are offered. The freehold well's purchase window
/// opens so, on the node its refusal names, for the questions of the TOP node
/// are ones this server cannot answer (FreeholdPurchaseDialogue). `item` (an
/// item's dialogue, features/item_dialogue: `npc` null) is the instance's
/// source instead of an actor, h155 SourceType 1 and h157, as retail's pkt63
/// names the treasure map. False when there is no such dialogue or it could
/// not be sent.
bool GameServer::open_npc_dialogue(ClientState& cs, const std::string& client_key, const std::string& who,
                       const aoc::protocol::emit::FIntrepidNetworkGUID& npc, const std::string& npc_name,
                       uint64_t root_id, const std::string& outpost, double reach_cm, uint64_t target_node,
                       uint64_t start_node, const aoc::protocol::emit::PlainItemWireState* item) {
    // First: a dialogue the client holds ends here, its OnExit actions run, and only then is the new one walked for the
    // player the book now describes (test_dialogue_reopen).
    if (!cs.dialogue.sent.empty()) close_dialogue(cs, client_key, "it opens again");
    const auto& catalog = dialogue_catalog();
    const auto* root = catalog.root(root_id);
    // Walked for this player: a choice whose requirements pass is offered, an
    // Automatic node takes the first that does (world/dialogue_requirements.h).
    const auto context = dialogue_context_for(cs, client_key, target_node);
    auto greeting = start_node ? catalog.dynamic_instance(start_node, npc, 0)
                               : catalog.greeting_instance(root_id, npc, &context);
    if (!root || !greeting) {
        spdlog::info("[Dialogue] {} talks to {}: dialogue {:#x} {}; nothing sent", who, npc_name, root_id,
                     root ? "leads to no node that shows" : "is not in design/dialogues.json");
        return false;
    }
    if (item) {
        greeting->source_type = aoc::protocol::emit::DialogueCodec::kSourceItem;
        greeting->item_source = *item;
    }
    size_t bits = 0;
    if (!send_dialogue(cs, client_key, *greeting, bits)) {
        spdlog::warn("[Dialogue] {}'s dialogue with {} could not be sent: the controller channel takes nothing "
                     "yet", who, npc_name);
        return false;
    }
    cs.dialogue.active = ClientState::DialogueReplication::Active{npc.ObjectId, npc_name, root_id, outpost, reach_cm,
                                                                  false};
    cs.dialogue.active->target_node = target_node;
    if (item) cs.dialogue.active->item = item->instance.variant.item_id;
    const auto landing = start_node ? catalog.land(start_node) : catalog.greeting(root_id, &context);
    spdlog::info("[Dialogue] {} talks to {}: {}, node {}{}; offers {}{} ({} bits)", who, npc_name, root->name,
                 dialogue_node_text(greeting->response_node),
                 landing && landing->through_automatic()
                     ? fmt::format(" (through the Automatic node {:#x}, choice {})", landing->hop_node,
                                   landing->hop_index)
                     : std::string{},
                 dialogue_choices_text(*greeting), dialogue_hidden_text(greeting->response_node, &context), bits);
    // The Automatic nodes' choices it passed, then its OnEnter actions (story_quests.inl); the node is visited either way.
    story_node_shown(cs, client_key, greeting->response_node,
                     !landing || !story_hops_taken(cs, client_key, *landing, root->name));
    return true;
}


/// An item's dialogue (features/item_dialogue, ItemDialogueRelay): its root opened with the item as the source.
void GameServer::open_item_dialogue(const std::string& client_key, const aoc::item_dialogue::ItemDialogueOpen& open) {
    auto* cs = clients_.find(client_key);
    const auto state = character_states_.snapshot(client_key);
    if (!cs || !state) return;
    open_npc_dialogue(*cs, client_key, state->identity.name, {}, open.item_name, open.root, "", 0, 0, 0, &open.source);
}


/// The choices of a node its requirements hide from this player, for the
/// log: "; hides 2 \"I have a delivery\" (AND{ ... })". Empty when none.
std::string GameServer::dialogue_hidden_text(uint64_t node_id, const aoc::world::DialogueContext* context) {
    const auto* node = dialogue_catalog().node(node_id);
    if (!node) return {};
    std::string out;
    size_t hidden = 0;
    for (const auto& choice : node->choices) {
        if (aoc::world::DialogueCatalog::passes(choice, context)) continue;
        ++hidden;
        if (hidden <= 3)
            out += fmt::format("{}{} \"{}\"{}", out.empty() ? "" : ", ", choice.index, choice.text,
                               choice.requirement.empty() ? std::string{}
                                   : " (" + choice.requirement.substr(0, 120) + ")");
    }
    if (!hidden) return {};
    return fmt::format("; hides {} whose requirements do not pass: {}{}", hidden, out, hidden > 3 ? ", ..." : "");
}


/// At start-up, once the traders stand: the dialogue G opens at them, its
/// greeting and what it offers -- or why G will open nothing.
void GameServer::log_trader_dialogue() {
    const auto& vendor = trade_catalog().vendor();
    const auto& catalog = dialogue_catalog();
    const auto* root = vendor.dialogue_root ? catalog.root(vendor.dialogue_root) : nullptr;
    const auto greeting = catalog.greeting_instance(vendor.dialogue_root, {});
    if (!root || !greeting) {
        spdlog::warn("[Dialogue] G on the {} opens nothing: {}", vendor.display_name,
                     !vendor.dialogue_root ? std::string("design/trade-routes.json names no dialogue_root")
                     : !root ? fmt::format("its dialogue {:#x} is not in design/dialogues.json", vendor.dialogue_root)
                             : fmt::format("its dialogue {:#x} leads to no node that shows", vendor.dialogue_root));
        return;
    }
    spdlog::info("[Dialogue] G on the {} opens {} {:#x}: node {}; offers {}", vendor.display_name, root->name,
                 root->id, dialogue_node_text(greeting->response_node), dialogue_choices_text(*greeting));
}


/// G on a trader (handle_trader_interact, after its sight and reach
/// checks): the dialogue its population record names, the same at all
/// four outposts.
void GameServer::open_trader_dialogue(ClientState& cs, const std::string& client_key, const std::string& who,
                          const TraderSite& trader, const aoc::world::TradeOutpost& outpost) {
    const auto& vendor = trade_catalog().vendor();
    const std::string name = "the " + outpost.display_name + " trader";
    if (!vendor.dialogue_root) {
        spdlog::info("[Dialogue] {} talks to {}: design/trade-routes.json names no dialogue for the {}; nothing "
                     "sent", who, name, vendor.display_name);
        return;
    }
    open_npc_dialogue(cs, client_key, who, trader.actor, name, vendor.dialogue_root, outpost.key, vendor.reach_cm());
}


/// A choice that ends the dialogue -- it closes it, or fires a Teleport that
/// takes the player away: its quest actions run first, as any choice's do
/// (story_quests.inl). When they queued a quest's QuestComplete window, the
/// dialogue stays open for it and closes once it is answered (closing first
/// took the window away), and `teleport_response` (0: none), a Teleport the
/// choice fires, moves the player then (answer_story_sub_dialogue). True when
/// the window holds the choice's end.
bool GameServer::run_ending_choice_actions(ClientState& cs, const std::string& client_key, const std::string& who,
                               const std::vector<const aoc::world::DialogueAction*>& quest_actions,
                               const std::string& picked, uint64_t teleport_response) {
    if (!run_story_dialogue_actions(cs, client_key, quest_actions, picked) || !cs.dialogue.active ||
        !cs.dialogue.active->pending ||
        cs.dialogue.active->pending->type != aoc::protocol::emit::DialogueCodec::kSubQuestComplete)
        return false;
    cs.dialogue.active->pending->then_close = true;
    cs.dialogue.active->pending->then_teleport = teleport_response;
    spdlog::info("[Dialogue] {}'s {} queued a completion window; the dialogue closes once it is answered{}", who,
                 teleport_response ? "teleporting choice" : "closing choice",
                 teleport_response ? fmt::format(", and {:#x} moves the player then", teleport_response)
                                   : std::string{});
    return true;
}


/// 834 `ServerSelectDialogueChoice(FDialogueResponse)`: a choice picked in
/// the dialogue window, the window closed, or a window a choice opened
/// closed -- answered as world/dialogue_session.h decides.
void GameServer::handle_dialogue_response(ClientState& cs, const std::string& client_key, const uint8_t* data,
                              size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    using Do = aoc::world::DialogueStep::Do;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const auto response = emit::DialogueCodec::read_response(data, data_len, pos, payload_bits);
    if (!response) {
        spdlog::warn("[Dialogue] {} sent a dialogue response (ServerSelectDialogueChoice, 834) of {} bits this "
                     "server cannot read; ignored", who, payload_bits);
        return;
    }
    auto& dialogue = cs.dialogue;
    // A copy: closing the dialogue lets go of it.
    const auto active = dialogue.active;
    const std::string npc = active ? active->npc_name : std::string("an NPC");
    bool beside = false;
    std::optional<double> distance;
    if (active) {
        if (active->item) {
            // An item's dialogue (features/item_dialogue): read from the bags, it is beside the player wherever they are.
            beside = true;
        } else if (const auto object = object_dialogue_distance(cs, active->npc)) {
            // An object's dialogue (quest_objects.inl): the object open here.
            if (*object >= 0) distance = *object;
            beside = *object >= 0 && *object <= active->reach_cm;
        } else {
            distance = distance_to_trader(cs, active->npc);
            beside = npc_observed(cs, active->npc) && distance && *distance <= active->reach_cm;
        }
    }
    const auto& catalog = dialogue_catalog();
    const auto context = dialogue_context_for(cs, client_key);
    const auto step = aoc::world::answer_dialogue(catalog, dialogue.sent, active.has_value(),
                                                  active && active->store_open, beside, *response, &context);

    if (response->type != emit::DialogueCodec::kResponseChoice) {
        switch (step.action) {
        case Do::Close:
            close_dialogue(cs, client_key, step.why);
            break;
        case Do::StoreClosed:
            if (dialogue.active) dialogue.active->store_open = false;
            spdlog::info("[Dialogue] {}: {} ({})", who, step.why, npc);
            break;
        case Do::Answer:
            // A Confirmation's Yes/No, a quest's Accept/Decline (story_quests.inl).
            spdlog::info("[Dialogue] {} answers the sub-dialogue of {}: {} (834 SubDialogue)", who, npc, step.why);
            answer_story_sub_dialogue(cs, client_key, step.accept, "834 SubDialogue");
            break;
        default:
            spdlog::debug("[Dialogue] {} sent 834 {} (window {}): {}", who,
                          emit::DialogueCodec::response_type_name(response->type),
                          emit::DialogueCodec::window_name(response->window), step.why);
            break;
        }
        return;
    }

    // A choice: logged whatever comes of it.
    const auto* node = catalog.node(response->node);
    const auto* choice = node ? node->choice(response->index) : nullptr;
    const std::string picked = fmt::format("choice {} \"{}\" on node {:#x}{}", response->index,
                                           choice ? choice->text : std::string("?"), response->node,
                                           node ? " " + node->name : std::string{});
    if (active && !beside && step.action == Do::Close) {
        spdlog::info("[Dialogue] {} picks {} of {} from {}; refused", who, picked, npc,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f}", *distance, active->reach_cm)
                              : std::string("where the NPC is not known, or out of its sight"));
        close_dialogue(cs, client_key, step.why);
        return;
    }
    // An item giver's claim choice (features/item_givers): answered here with the item itself, not by the retail node's RemoveItem action, which
    // is never run. Only the choice the dialogue offers now, from beside the NPC.
    if (active && beside && item_givers_ && response->node == dialogue.sent.response_node &&
        item_givers_->on_choice(client_key, active->npc, response->node, response->index))
        return;
    if (!active || step.outcome.kind == aoc::world::DialogueOutcome::Kind::Refused) {
        spdlog::info("[Dialogue] {} picks {} of {}: {}; ignored", who, picked, npc,
                     step.why.empty() ? std::string("not taken") : step.why);
        if (step.action == Do::Close) close_dialogue(cs, client_key, step.why);
        return;
    }
    const auto& outcome = step.outcome;
    // A choice that hands a quest's items over ("Here." to Tomumua Rivermint)
    // and the items are not held: said, and the dialogue closes rather than
    // going on as if they had been (story_quests.inl).
    if (const auto refused = story_turn_in_refusal(cs, client_key, outcome.quest_actions)) {
        spdlog::info("[Dialogue] {} picks {} of {}: a turn-in, refused -- {}", who, picked, npc, *refused);
        send_trade_callout(cs, client_key, *refused);
        close_dialogue(cs, client_key, "the turn-in is refused");
        return;
    }
    std::string not_done;
    for (const auto& action : outcome.not_done) not_done += (not_done.empty() ? "" : ", ") + action;
    spdlog::info("[Dialogue] {} picks {} of {}: {}{}{}", who, picked, npc,
                 aoc::world::dialogue_outcome_name(outcome.kind),
                 outcome.why.empty() ? std::string{} : " -- " + outcome.why,
                 not_done.empty() ? std::string{} : " (not done here: " + not_done + ")");
    // A harbour NPC's action response (docs/harbours.md 5.3, harbours.inl): the
    // Harbor Master's window (283) goes out before the dialogue closes, as
    // retail's pkt271 orders them; the Caravan Master's caravan window;
    // AR_ResetShips before the greeting comes back.
    const bool harbour_done = outcome.response && harbour_action_response(cs, client_key, who, *active, outcome);
    if (harbour_done && step.action == Do::Close) {
        close_dialogue(cs, client_key, outcome.response_name + " (harbours.inl)");
        return;
    }
    switch (step.action) {
    case Do::Send: {
        // The Caravan Master's "Yes" to "delete any active or deploying vehicles" fires AR_ResetCaravans and goes on to the greeting (L__Delete_Caravans pkt200: the greeting at +96 ms, the
        // reset's blocks about a second after it): it is done below, once the greeting has gone out.
        const bool resets_caravans = outcome.response == aoc::net::CaravanMaster::kResetResponse;
        // AddNodeCitizenship / RemoveNodeCitizenship: the Citizenship Manager's (citizenship.inl).
        if (outcome.response && !harbour_done &&
            citizenship_action_response(client_key, outcome.response, static_cast<int64_t>(active->target_node))) {
            spdlog::info("[Dialogue] {}'s choice fires {} {:#x}: the citizenship dialog goes out", who,
                         outcome.response_name, outcome.response);
            cs.citizenship_manager = ClientState::CitizenshipManager{active->npc, active->target_node};  // for the 727
        }
        else if (resets_caravans)
            spdlog::info("[Dialogue] {}'s choice fires {} {:#x}: the character's active and deploying caravans are deleted after the greeting", who, outcome.response_name, outcome.response);
        // A Teleport that also leads on: the player is gone from beside the
        // NPC, so the dialogue closes rather than going on (action_teleports.inl).
        // The choice's quest actions run first, as a closing choice's do; the
        // node it led to never shows, so its OnEnter does not run.
        else if (const auto* teleport = outcome.response ? action_teleports().response(outcome.response) : nullptr) {
            if (!run_ending_choice_actions(cs, client_key, who, outcome.quest_actions, picked, teleport->response))
                run_action_teleport(cs, client_key, who, *teleport, picked + " of " + npc);
            return;
        }
        // AddNodeMayorCandidate: the Sheriff's "I'd like to register as a candidate" (elections.inl), the same registration
        // as the Citizenship window's 397. A refusal is said by a callout, and the dialogue closes rather than go on to the
        // "officially registered" it leads to.
        else if (outcome.response == aoc::elections::MayorElections::kAddCandidateResponse && mayor_elections_) {
            if (!mayor_elections_->on_dialogue_register(client_key, static_cast<int64_t>(active->target_node))) {
                close_dialogue(cs, client_key, "the registration as a candidate is refused");
                return;
            }
        }
        // PlayAbility: the Memorial Site's "Say a silent prayer" plays its prayer, whose hit blesses the player
        // (play_ability_responses.inl, docs/memorial-site-prayer.md); the dialogue goes on to "Go forth with her blessing".
        else if (outcome.response && !harbour_done && play_ability_action_response(client_key, who, outcome.response)) {
            // played, and logged, there
        }
        else if (outcome.response && !harbour_done)
            spdlog::info("[Dialogue] {}'s choice also fires {} {:#x}, which this server does not do", who,
                         outcome.response_name, outcome.response);
        size_t bits = 0;
        if (!send_dialogue(cs, client_key, step.next, bits)) {
            spdlog::warn("[Dialogue] {}'s dialogue with {} could not advance", who, npc);
            return;
        }
        const auto* root = catalog.root(active->root);
        spdlog::info("[Dialogue] {} talks to {}: {}, node {}{}; offers {}{} ({} bits)", who, npc,
                     root ? root->name : std::string("?"), dialogue_node_text(step.next.response_node),
                     outcome.next.through_automatic()
                         ? fmt::format(" (through the Automatic node {:#x})", outcome.next.hop_node)
                         : std::string{},
                     dialogue_choices_text(step.next), dialogue_hidden_text(step.next.response_node, &context),
                     bits);
        if (resets_caravans) caravan_master_.reset(client_key);
        // The choice's quest actions, then the node's OnEnter (story_quests.inl)
        // -- unless the choice's were held for a quest's completion window.
        // The node is visited whether they were held or not: it was sent.
        const bool held = run_story_dialogue_actions(cs, client_key, outcome.quest_actions, picked);
        story_node_shown(cs, client_key, step.next.response_node, !held);
        if (held && cs.dialogue.active && cs.dialogue.active->pending &&
            cs.dialogue.active->pending->type == aoc::protocol::emit::DialogueCodec::kSubQuestComplete)
            cs.dialogue.active->pending->then_node = step.next.response_node;
        return;
    }
    case Do::SubDialogue: {
        // A Confirmation, an AcceptQuest or a TurnIn node: queued over what
        // shows (story_quests.inl). Actions of the TurnIn's own quest run
        // with its hand-over, after it (waits_for_hand_in).
        const bool after = aoc::world::waits_for_hand_in(outcome.quest_actions, catalog.node(outcome.next.node));
        if (!after) run_story_dialogue_actions(cs, client_key, outcome.quest_actions, picked);
        queue_story_sub_dialogue(cs, client_key, who, dialogue.sent, outcome.next.node,
                                 after ? outcome.quest_actions : std::vector<const aoc::world::DialogueAction*>{});
        return;
    }
    case Do::OpenStore: {
        // A reagent vendor's dialogue (the herbalists' "What do you have for
        // sale?", docs/trading.md "Vendors"): the store the choice names, as
        // retail's 205 does, or the vendor's own when this server does not
        // stock that one.
        if (const auto* site = vendor_site_of(active->npc)) {
            const auto* vendor = vendor_catalog().vendor_for(site->population_id);
            if (!vendor) return;
            const auto* named = vendor_catalog().vendor_def(outcome.vendor_def);
            const uint64_t vd = named && !named->trade ? outcome.vendor_def : vendor->vendor_def;
            if (vd != outcome.vendor_def)
                spdlog::info("[Dialogue] The choice names {} {:#x}, which is not stocked here; {} opens its own "
                             "store, {:#x}", outcome.vendor_def_name, outcome.vendor_def, npc, vd);
            if (open_vendor_store(cs, client_key, who, *site, *vendor, vd) && dialogue.active)
                dialogue.active->store_open = true;
            return;
        }
        const auto* trader = trader_site_of(active->npc);
        // A node NPC's store: the Citizenship Manager's TownHallAdmin (43c1#12, docs/trading.md "TaxVouchers"),
        // selling for the node the NPC belongs to.
        if (const auto* named = vendor_catalog().vendor_def(outcome.vendor_def);
            !trader && active->target_node && named && !named->trade) {
            if (open_node_vendor(cs, client_key, who, active->npc, active->target_node, outcome.vendor_def) &&
                dialogue.active)
                dialogue.active->store_open = true;
            return;
        }
        const auto* outpost = trade_catalog().outpost(active->outpost);
        if (!trader || !outpost) {
            close_dialogue(cs, client_key, fmt::format("{} {:#x} is not stocked on this server",
                                                       outcome.vendor_def_name, outcome.vendor_def));
            return;
        }
        // The trader's own store, not the Citizen one the choice names: a
        // purchase is taken from the trader's VendorDef alone
        // (handle_vendor_purchase), and it lists the outpost's certificate.
        if (outcome.vendor_def != trade_catalog().vendor().vendor_def)
            spdlog::info("[Dialogue] The choice names {} {:#x}; {} opens its own store, {:#x}, instead",
                         outcome.vendor_def_name, outcome.vendor_def, npc, trade_catalog().vendor().vendor_def);
        if (open_trader_store(cs, client_key, who, *trader, *outpost) && dialogue.active)
            dialogue.active->store_open = true;
        return;
    }
    case Do::Close: {
        // A Teleport: the BOTTOM Elevator Attendant's "Ok." (ANV_Hammerrest_elevator_1) -- the dialogue closes and
        // the player is taken up the lift it stands at (action_teleports.inl).
        const auto* teleport = outcome.kind == aoc::world::DialogueOutcome::Kind::ActionResponse && outcome.response
                                   ? action_teleports().response(outcome.response)
                                   : nullptr;
        // A closing choice whose actions queued a quest's completion window
        // keeps the dialogue open for it; its answer closes it, and moves the
        // player when the choice teleports (answer_story_sub_dialogue,
        // story_quests.inl).
        if (run_ending_choice_actions(cs, client_key, who, outcome.quest_actions, picked,
                                      teleport ? teleport->response : 0))
            return;
        // The Storage Clerk's "access my storage" ends in AR_ServiceNPC_WarehouseClerk: the window opens (206, warehouse.inl)
        // as the dialogue closes.
        if (outcome.kind == aoc::world::DialogueOutcome::Kind::ActionResponse && outcome.response &&
            warehouse_action_response(cs, client_key, who, outcome.response, active->target_node)) {
            close_dialogue(cs, client_key, "the storage window opens");
            return;
        }
        // The Guild Storage Clerk's "I would like to acess my storage" ends in AR_ServiceNPC_GuildStorage: 198 goes first, the reset after
        // it (open_guild_storage.pcap pkt120: the 198 reliable, the reset unreliable, one packet), as the dialogue closes.
        if (outcome.kind == aoc::world::DialogueOutcome::Kind::ActionResponse && outcome.response &&
            guild_storage_action_response(client_key, who, outcome.response, active->target_node, active->npc)) {
            close_dialogue(cs, client_key, "the guild storage window opens");
            return;
        }
        // The Caravan Master's "I'd like to manage my caravans." ends in FTE_Caravan_Management: the window opens (283, caravan_master.inl) and
        // then the dialogue closes, in retail's order (L__Purchase_Caravan pkt132). A harbour's Caravan Master is the same dialogue (harbours.inl
        // leaves the response to this hook, unless config/harbours.json's caravan_master_window is off).
        if (outcome.kind == aoc::world::DialogueOutcome::Kind::ActionResponse && outcome.response &&
            caravan_master_action_response(cs, client_key, who, outcome.response, active->target_node)) {
            close_dialogue(cs, client_key, "the Caravan window opens");
            return;
        }
        // The certification trainers' SetCertificationLevel (certifications.inl): a promotion answers with the dialogue's
        // reset and the field-5 delta in one bunch, a demotion asks the client to confirm first, a refusal is a callout and
        // the reset.
        if (outcome.certification) {
            certification_choice(cs, client_key, who, *active, *outcome.certification, picked);
            return;
        }
        // The freehold well's purchase window: the "Yes!" of its confirmation carries ActionResponse_PurchaseFreehold
        // (FreeholdPurchaseDialogue::kPurchaseResponse). It buys the estate whose well is the dialogue's speaker and tells the outcome in
        // a callout (freehold_service.cpp), and then the dialogue closes: the one close the client is sent. A "No!" has no response and
        // takes the generic close below; Esc, a choice from past the well's reach and a dialogue already closed never get this far.
        if (outcome.kind == aoc::world::DialogueOutcome::Kind::ActionResponse &&
            outcome.response == aoc::freeholds::FreeholdPurchaseDialogue::kPurchaseResponse) {
            freeholds_.well_purchase(client_key, freehold_buildings_.estate_of_well(active->npc));
            close_dialogue(cs, client_key, "the purchase is answered");
            return;
        }
        if (teleport) {
            run_action_teleport(cs, client_key, who, *teleport, picked + " of " + npc);
            return;
        }
        // A closing choice that plays an ability on its player (play_ability_responses.inl): played, then the dialogue closes.
        if (outcome.kind == aoc::world::DialogueOutcome::Kind::ActionResponse && outcome.response)
            play_ability_action_response(client_key, who, outcome.response);
        close_dialogue(cs, client_key, step.why);
        return;
    }
    case Do::StoreClosed:
    case Do::Nothing:
    case Do::Answer:
        return;
    }
}


/// Every pass: a dialogue whose NPC the player has walked away from, or no
/// longer sees, closes -- past the NPC's reach, the ICD's InteractRadius
/// and its InteractTolerance, where a choice would be refused anyway.
void GameServer::settle_dialogue(ClientState& cs, const std::string& client_key) {
    if (!cs.dialogue.active) return;
    const auto active = *cs.dialogue.active;
    // An item's dialogue (features/item_dialogue) has no one to walk away from: it stays open until it closes itself or Esc.
    if (active.item) return;
    // A quest object's dialogue (a Dun statue's, a censer's: quest_objects.inl)
    // or a freehold well's is held by the object, open here, as an NPC's is.
    if (const auto object = object_dialogue_distance(cs, active.npc)) {
        if (*object >= 0 && *object <= active.reach_cm) return;
        close_dialogue(cs, client_key, *object < 0 ? std::string("the object is out of sight")
                                                   : fmt::format("the player walked away ({:.0f} cm, past {:.0f})",
                                                                 *object, active.reach_cm));
        return;
    }
    if (!npc_observed(cs, active.npc)) {
        close_dialogue(cs, client_key, "the NPC is out of sight");
        return;
    }
    const auto distance = distance_to_trader(cs, active.npc);
    if (distance && *distance <= active.reach_cm) return;
    close_dialogue(cs, client_key, distance ? fmt::format("the player walked away ({:.0f} cm, past {:.0f})",
                                                          *distance, active.reach_cm)
                                            : std::string("where the player or the NPC is is not known"));
}
