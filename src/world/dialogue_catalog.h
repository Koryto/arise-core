#pragma once
// NPC dialogues as the server walks them (docs/trading.md "Dialogue"):
// design/dialogues.json, written from the client's CacheDB by
// design generator.
//
// A dialogue is a root naming its first node, TOPNode; each node offers
// choices, and a choice leads to another node, does something (opens a
// store, fires an action response), or both, or neither -- then the node is
// exhausted and the dialogue closes (EDialogueExhaustBehavior::
// CloseAndClear, every node here). An Automatic node shows nothing: it is
// passed through by its first choice whose requirements pass.
//
// A choice's requirements (FNarrativeCriteriaV2: quest states, node checks,
// items, expressions) are evaluated for the player when the walk is given a
// DialogueContext (world/dialogue_requirements.h): a choice is offered when
// they pass, and an Automatic node takes its first choice whose do -- the
// Lionhold guard greets a player who is no citizen "What do you need? Make it
// quick.", and Gatewatcher Bronsen a player not on Welcome to Verra "Make
// your way to Lionhold or Samia's Hope". A requirement the server cannot
// answer hides its choice. Without a context -- the walk as it was, and the
// captured greetings test_dialogue_catalog holds it to -- every choice with
// requirements is hidden, which is what a player without those quests sees
// (the storage clerk's "I have a delivery"), and an Automatic node whose
// every choice has requirements takes its first one, as retail's Caravan
// Master did for its (citizen) recorder (captured_dialogue_caravan_pkt508).
//
// What goes to the client is FDialogueInstance (protocol/emit/
// dialogue_codec.h); `greeting_instance` and `advanced_instance` build it
// from the graph the way retail's were built, which test_dialogue_catalog
// holds against the captured greetings and advances bit for bit.
#include "protocol/emit/dialogue_codec.h"
#include "world/dialogue_requirements.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// One of a choice's DialogueActions.
struct DialogueAction {
    std::string type;         // EDialogueActionType: OpenWindow, ActionResponse, ...
    std::string window;       // OpenWindow's EDialogueActionWindowType: Vendor, ...
    uint64_t vendor_def = 0;  // OpenWindow Vendor: the store
    std::string vendor_def_name;
    uint64_t response = 0;    // ActionResponse: the action response record (t10)
    std::string response_name;
    uint64_t quest = 0, objective = 0;  // an objective action's (CompleteDialogueObjective, ...)
    std::string objective_name;
    std::vector<uint64_t> rewards;      // GiveItems: the reward tables
    /// An ActionResponse whose record is a RemoveItem: the items it takes
    /// (Sir Riktor Hagglin's "Turn over the goods.", the goblin goods; the
    /// Heartwood Beat turn-ins' twelve Ancient Splinters) -- every one held
    /// with `all`, else `quantity`.
    struct Remove {
        uint64_t item = 0;
        uint32_t quantity = 1;
        bool all = false;
    };
    std::vector<Remove> remove;
    struct GrantItem {
        uint64_t item = 0;
        uint32_t quantity = 1;
    };
    std::vector<GrantItem> grant_items;
    /// An ActionResponse whose record is a RevealObjective: the objectives it
    /// reveals (Rebel Rousers' "Locate" and "Speak to" steps).
    std::vector<uint64_t> reveal;
    /// An ActionResponse whose record is an AssignAlignment or an UnassignAlignment (EActionResponse 54 and 55,
    /// client type layout): the record's `ResponseType`, its `Context`
    /// ("NPC" or "Player", EActionResponseContext :1836) and the alignment it names. Elder Zinjala's "Let's finish
    /// this" carries three of Context NPC (world/creature_alignments.h).
    std::string response_type, context;
    uint64_t alignment = 0;
    /// SetCertificationLevel (EDialogueActionType 5, client type layout): the profession's FCharacterProfessionsId
    /// guid and the ECertificationAction, "Promote" or "Demote" (:5402-5407). The profession is not a leveling type; the caller
    /// resolves it (CraftingRecipes::leveling_type_of, else GatheringCatalog::leveling_type_of).
    uint64_t profession = 0;
    std::string certification;
    bool sets_certification() const { return type == "SetCertificationLevel" && profession && !certification.empty(); }
    bool opens_vendor() const { return type == "OpenWindow" && window == "Vendor"; }
    bool action_response() const { return type == "ActionResponse" && response; }
    /// An AssignAlignment or UnassignAlignment of Context NPC: the dialogue's NPC gets the alignment or loses it
    /// (world/creature_alignments.h). One of Context Player is the player's own and is not run.
    bool changes_npc_alignment() const {
        return type == "ActionResponse" && alignment && context == "NPC" &&
               (response_type == "AssignAlignment" || response_type == "UnassignAlignment");
    }
    bool assigns_alignment() const { return response_type == "AssignAlignment"; }
    /// An action response the story quests carry out (story_quests.inl
    /// run_story_dialogue_actions): items taken, objectives revealed, an NPC's alignment changed, a relic spawned.
    bool story_response() const {
        return type == "ActionResponse" &&
               (!remove.empty() || !reveal.empty() || changes_npc_alignment() || !grant_items.empty());
    }
    /// An action on a quest's objective, GiveItems, or an action response the
    /// story quests carry out: the story quests' (world/story_quest_state.h
    /// StoryQuestBook::dialogue_action).
    bool quest_action() const {
        return type == "CompleteDialogueObjective" || type == "IncrementDialogueObjective" ||
               type == "ActivateObjective" || type == "RevealObjective" || type == "FailObjective" ||
               type == "GiveItems" || story_response();
    }
};

struct DialogueChoice {
    int32_t index = 0;        // its place in the node's list: the ChoiceIndex both ways
    std::string text;         // for the log; the client shows its own
    uint64_t next = 0;        // NextNode, 0 for none
    uint32_t requirements = 0;  // how many it has; any, and it is offered only when they pass
    std::string requirement;  // their AutoDescription, for the log
    /// The requirements themselves: the criteria and the TokenStream that
    /// combines them (world/dialogue_requirements.h). Empty in a file
    /// written before they were kept: then they cannot pass.
    std::vector<DialogueCriterion> criteria;
    std::vector<uint8_t> tokens;
    std::vector<DialogueAction> actions;
};

struct DialogueNode {
    uint64_t id = 0;
    std::string name;
    std::string type;         // EDialogueNodeType: Response, Automatic, ...
    std::string exhaust;      // EDialogueExhaustBehavior: CloseAndClear, ReEnterGreeting
    std::string text;
    std::vector<DialogueChoice> choices;
    std::vector<DialogueAction> on_enter, on_exit;  // OnEnterDialogueActions, OnExitDialogueActions
    uint64_t on_success = 0;  // OnSuccessNode: where a Confirmation's Yes and an AcceptQuest's Accept go
    uint64_t quest = 0;       // an AcceptQuest's or a TurnIn's quest
    std::vector<uint64_t> objectives;
    std::string confirm_header, confirm_text, deny_text;
    bool automatic() const { return type == "Automatic"; }
    /// AcceptQuest, TurnIn, Confirmation, BuyOrderFulfillment: a node that
    /// is shown through a sub-dialogue (QueuedSubDialogues, the treasure
    /// map's pkt63), not as a plain response: the caller sends it
    /// (dialogue.inl), and a walk the catalog makes alone stops at it.
    bool needs_sub_dialogue() const { return type != "Response" && type != "Automatic"; }
    const DialogueChoice* choice(int32_t index) const {
        for (const auto& each : choices)
            if (each.index == index) return &each;
        return nullptr;
    }
};

/// A choice's quest actions that wait for the hand-over of the TurnIn node it leads into, and run after it: every one
/// is an objective action of that node's quest. Cleaning the Books' "I've done my part." (Emiguel_DLG_6, #1769)
/// completes the quest's QuestCompletionObjective and leads into the TurnIn node that takes the 15 manifests; run
/// first, the actions ended the quest and the hand-over found nothing to take. Retail's order is in no capture: ours.
inline bool waits_for_hand_in(const std::vector<const DialogueAction*>& actions, const DialogueNode* next) {
    if (actions.empty() || !next || next->type != "TurnIn") return false;
    for (const auto* a : actions)
        if (!a->quest || !a->objective || a->quest != next->quest) return false;
    return true;
}

struct DialogueRoot {
    uint64_t id = 0;
    std::string name;
    uint64_t top = 0;         // TOPNode
};

/// Where following a node through its Automatic successors lands: the first
/// node that shows, and the last Automatic hop taken on the way there (the
/// node and the choice it was left by), which retail names as the previous
/// node and choice (captured_dialogue_caravan_pkt508).
struct DialogueLanding {
    uint64_t node = 0;
    uint64_t hop_node = 0;
    int32_t hop_index = 0;
    /// Every Automatic node passed and the choice it took, in order: a
    /// choice taken so carries actions of its own (Bindur Flatfoot's
    /// "Completes 0010", IncrementDialogueObjective, the legacy side quests'
    /// talk objectives), which run as the walk passes (hop_actions).
    std::vector<std::pair<uint64_t, int32_t>> hops;
    bool through_automatic() const { return hop_node != 0; }
};

/// What following a node through its Automatic successors came to (DialogueCatalog::walk): the hops it made, and either
/// the node it landed on or where it stopped without landing.
struct DialogueWalk {
    DialogueLanding landing;  // the hops made; `node` is the landing only when `landed`
    bool landed = false;
    /// A walk that did not land and stopped on a dead end: that Automatic node's first passing choice, which leads
    /// nowhere (Distant Relatives' Emiguel_DLG_18, whose choice completes the quest's closing objective). Null at a node
    /// the file lacks, at a loop, and at a node none of whose choices passes.
    const DialogueChoice* closing = nullptr;
};

/// What a choice comes to.
struct DialogueOutcome {
    enum class Kind {
        Advance,         // on to `next`: its choices are offered
        OpenVendor,      // the store `vendor_def`; the dialogue stays as it is
        ActionResponse,  // `response`, which this server may not do; the dialogue closes
        Close,           // nothing more: the node is exhausted
        Refused,         // no such choice here, or not one that was offered (`why`)
        SubDialogue,     // on to `next`, a Confirmation, AcceptQuest or TurnIn node the caller shows as one
    };
    Kind kind = Kind::Refused;
    DialogueLanding next;             // Advance, SubDialogue
    /// The choice's objective actions and GiveItems, the story quests' to
    /// carry out (world/story_quest_state.h).
    std::vector<const DialogueAction*> quest_actions;
    uint64_t vendor_def = 0;          // OpenVendor
    std::string vendor_def_name;
    uint64_t response = 0;            // ActionResponse
    std::string response_name;
    /// The choice's actions this server does not carry out (a quest
    /// objective, an item, a certification): named for the log.
    std::vector<std::string> not_done;
    /// The choice's SetCertificationLevel, which the caller carries out (features/professions/net/certification_trainer.h).
    const DialogueAction* certification = nullptr;
    std::string why;
    const DialogueChoice* choice = nullptr;
};

inline std::string_view dialogue_outcome_name(DialogueOutcome::Kind kind) {
    switch (kind) {
    case DialogueOutcome::Kind::Advance: return "advance";
    case DialogueOutcome::Kind::OpenVendor: return "open the store";
    case DialogueOutcome::Kind::ActionResponse: return "action response";
    case DialogueOutcome::Kind::Close: return "close";
    case DialogueOutcome::Kind::Refused: return "refused";
    case DialogueOutcome::Kind::SubDialogue: return "sub-dialogue";
    }
    return "refused";
}

class DialogueCatalog {
public:
    /// How many Automatic nodes a landing passes through at most: a loop in
    /// the data stops there rather than hanging the server.
    static constexpr int kMaxAutomaticHops = 16;

    static uint64_t record_id(const nlohmann::json& value) {
        const auto text = value.get<std::string>();
        size_t used = 0;
        const uint64_t id = std::stoull(text, &used, 0);
        if (used != text.size() || !id) throw std::runtime_error("not a record id: " + text);
        return id;
    }

    static DialogueCatalog from_json(const nlohmann::json& document) {
        DialogueCatalog catalog;
        for (const auto& row : document.at("nodes")) {
            DialogueNode node;
            node.id = record_id(row.at("id"));
            node.name = row.value("name", std::string{});
            node.type = row.at("type").get<std::string>();
            node.exhaust = row.value("exhaust", std::string{});
            node.text = row.value("text", std::string{});
            std::set<int32_t> indices;
            for (const auto& entry : row.at("choices")) {
                DialogueChoice choice;
                choice.index = entry.at("index").get<int32_t>();
                if (choice.index < 0 || !indices.insert(choice.index).second)
                    throw std::runtime_error(node.name + ": each choice index once");
                choice.text = entry.value("text", std::string{});
                if (entry.contains("next")) choice.next = record_id(entry.at("next"));
                choice.requirements = entry.value("requires", 0u);
                choice.requirement = entry.value("requirement", std::string{});
                for (const auto& row_criterion : entry.value("criteria", nlohmann::json::array())) {
                    DialogueCriterion criterion;
                    criterion.kind = row_criterion.at("kind").get<std::string>();
                    criterion.query = row_criterion.value("query", std::string{});
                    criterion.op = row_criterion.value("op", std::string{"GreaterThanOrEqual"});
                    criterion.value = row_criterion.value("value", int64_t{1});
                    if (row_criterion.contains("quest")) criterion.quest = record_id(row_criterion.at("quest"));
                    if (row_criterion.contains("objective"))
                        criterion.objective = record_id(row_criterion.at("objective"));
                    if (row_criterion.contains("currency"))
                        criterion.currency = record_id(row_criterion.at("currency"));
                    for (const auto& item : row_criterion.value("items", nlohmann::json::array()))
                        criterion.items.push_back(record_id(item));
                    criterion.expression = row_criterion.value("expression", std::string{});
                    criterion.variable = row_criterion.value("variable", std::string{});
                    choice.criteria.push_back(std::move(criterion));
                }
                const auto tokens = entry.value("tokens", std::string{});
                if (tokens.size() % 2) throw std::runtime_error(node.name + ": a TokenStream of odd length");
                for (size_t i = 0; i < tokens.size(); i += 2)
                    choice.tokens.push_back(static_cast<uint8_t>(std::stoul(tokens.substr(i, 2), nullptr, 16)));
                for (const auto& act : entry.value("actions", nlohmann::json::array()))
                    choice.actions.push_back(action_of(act));
                node.choices.push_back(std::move(choice));
            }
            for (const auto& act : row.value("on_enter_actions", nlohmann::json::array()))
                node.on_enter.push_back(action_of(act));
            for (const auto& act : row.value("on_exit_actions", nlohmann::json::array()))
                node.on_exit.push_back(action_of(act));
            if (row.contains("on_success")) node.on_success = record_id(row.at("on_success"));
            if (row.contains("quest")) node.quest = record_id(row.at("quest"));
            for (const auto& o : row.value("objectives", nlohmann::json::array())) node.objectives.push_back(record_id(o));
            if (row.contains("confirmation")) {
                const auto& c = row.at("confirmation");
                node.confirm_header = c.value("header", std::string{});
                node.confirm_text = c.value("confirm", std::string{});
                node.deny_text = c.value("deny", std::string{});
            }
            if (node.choices.size() > protocol::emit::DialogueCodec::kMaxChoices)
                throw std::runtime_error(node.name + ": more choices than a dialogue sends");
            const auto id = node.id;
            if (!catalog.nodes_.emplace(id, std::move(node)).second)
                throw std::runtime_error("a dialogue node is listed once");
        }
        for (const auto& row : document.at("roots")) {
            DialogueRoot root;
            root.id = record_id(row.at("id"));
            root.name = row.value("name", std::string{});
            root.top = record_id(row.at("top"));
            if (!catalog.nodes_.count(root.top))
                throw std::runtime_error(root.name + ": its TOPNode is not listed");
            const auto id = root.id;
            if (!catalog.roots_.emplace(id, std::move(root)).second)
                throw std::runtime_error("a dialogue root is listed once");
        }
        // Every choice leads to a node the file has, so a walk never falls
        // off the graph.
        for (const auto& [id, node] : catalog.nodes_) {
            for (const auto& choice : node.choices)
                if (choice.next && !catalog.nodes_.count(choice.next))
                    throw std::runtime_error(node.name + ": a choice leads to a node not listed");
            if (node.on_success && !catalog.nodes_.count(node.on_success))
                throw std::runtime_error(node.name + ": its OnSuccessNode is not listed");
        }
        for (const auto& row : document.value("dynamic", nlohmann::json::array()))
            catalog.dynamic_.insert(record_id(row.at("id")));
        return catalog;
    }

    static DialogueAction action_of(const nlohmann::json& act) {
        DialogueAction action;
        action.type = act.at("type").get<std::string>();
        action.window = act.value("window", std::string{});
        if (act.contains("vendor_def")) action.vendor_def = record_id(act.at("vendor_def"));
        action.vendor_def_name = act.value("vendor_def_name", std::string{});
        if (act.contains("response")) action.response = record_id(act.at("response"));
        action.response_name = act.value("response_name", std::string{});
        if (act.contains("quest")) action.quest = record_id(act.at("quest"));
        if (act.contains("objective")) action.objective = record_id(act.at("objective"));
        action.objective_name = act.value("objective_name", std::string{});
        for (const auto& r : act.value("rewards", nlohmann::json::array())) action.rewards.push_back(record_id(r));
        for (const auto& r : act.value("remove", nlohmann::json::array()))
            action.remove.push_back({record_id(r.at("item")), std::max(1u, r.value("quantity", 1u)), r.value("all", false)});
        for (const auto& g : act.value("grant_items", nlohmann::json::array()))
            action.grant_items.push_back({record_id(g.at("item")), std::max(1u, g.value("quantity", 1u))});
        for (const auto& o : act.value("reveal", nlohmann::json::array())) action.reveal.push_back(record_id(o));
        action.response_type = act.value("response_type", std::string{});
        action.context = act.value("context", std::string{});
        if (act.contains("alignment")) action.alignment = record_id(act.at("alignment"));
        if (act.contains("profession") && act.at("profession").is_string()) action.profession = record_id(act.at("profession"));
        action.certification = act.value("certification", std::string{});
        return action;
    }

    /// Whether `node` is a dynamic entry: where a quest offer or a talk
    /// objective opens.
    bool dynamic(uint64_t node) const { return dynamic_.count(node) > 0; }

    /// An absent file is an empty catalog: no NPC talks, and the server says so.
    static DialogueCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return roots_.empty(); }
    size_t root_count() const { return roots_.size(); }
    size_t node_count() const { return nodes_.size(); }

    const DialogueRoot* root(uint64_t id) const {
        const auto it = roots_.find(id);
        return it == roots_.end() ? nullptr : &it->second;
    }
    const DialogueNode* node(uint64_t id) const {
        const auto it = nodes_.find(id);
        return it == nodes_.end() ? nullptr : &it->second;
    }

    /// Whether a choice's requirements let `context`'s player take it. A
    /// choice with none always passes; without a context, or with
    /// requirements the file does not spell out, one with any never does.
    static bool passes(const DialogueChoice& choice, const DialogueContext* context) {
        if (!choice.requirements) return true;
        if (!context || (choice.criteria.empty() && choice.tokens.empty())) return false;
        return evaluate_requirements(choice.criteria, choice.tokens, *context).value_or(false);
    }

    /// The choices of `node` offered to a player: those whose requirements
    /// pass (without a context, those with none), in the node's order,
    /// keeping their own indices.
    std::vector<int32_t> offered(uint64_t node_id, const DialogueContext* context = nullptr) const {
        std::vector<int32_t> out;
        if (const auto* found = node(node_id))
            for (const auto& choice : found->choices)
                if (passes(choice, context)) out.push_back(choice.index);
        return out;
    }

    /// `node_id` followed through its Automatic successors: each takes its
    /// first choice that leads somewhere and whose requirements pass. Without
    /// a context: its first with no requirements that leads somewhere, else
    /// its first that leads somewhere. Nothing when the walk ends on nothing
    /// or loops (`walk`, which `choose` makes too, reports what it did on the way).
    std::optional<DialogueLanding> land(uint64_t node_id, const DialogueContext* context = nullptr) const {
        auto walked = walk(node_id, context);
        if (!walked.landed) return std::nullopt;
        return std::move(walked.landing);
    }

    /// The quest actions (DialogueAction::quest_action) of the choices the
    /// Automatic nodes a landing passed took, in order: the story quests' to
    /// carry out before the node it lands on shows (its OnEnter).
    std::vector<const DialogueAction*> hop_actions(const DialogueLanding& landing) const {
        std::vector<const DialogueAction*> out;
        for (const auto& [hop, index] : landing.hops)
            if (const auto* at = node(hop))
                if (const auto* choice = at->choice(index))
                    for (const auto& action : choice->actions)
                        if (action.quest_action()) out.push_back(&action);
        return out;
    }

    /// The node a dialogue opens on: its root's TOPNode, landed.
    std::optional<DialogueLanding> greeting(uint64_t root_id, const DialogueContext* context = nullptr) const {
        const auto* found = root(root_id);
        if (!found) return std::nullopt;
        const auto landing = land(found->top, context);
        // A greeting that is a quest offer or a turn-in is the sub-dialogue's
        // to show (DialogueNode::needs_sub_dialogue): none here yet.
        if (landing && node(landing->node)->needs_sub_dialogue()) return std::nullopt;
        return landing;
    }

    /// What choice `index` on `node_id` comes to. Only an offered choice is
    /// taken (the client cannot pick one it was not sent): asked again here,
    /// unless the caller has seen it among the choices it sent (`offered`) --
    /// a choice offered on a roll (the Lionhold guards' RandIntRange(1, 5) ==
    /// 1) is not rolled again when it is picked.
    DialogueOutcome choose(uint64_t node_id, int32_t index, const DialogueContext* context = nullptr,
                           bool offered = false) const {
        DialogueOutcome out;
        const auto* at = node(node_id);
        if (!at) {
            out.why = "no such node";
            return out;
        }
        const auto* choice = at->choice(index);
        if (!choice) {
            out.why = "the node has no such choice";
            return out;
        }
        out.choice = choice;
        if (!offered && !passes(*choice, context)) {
            out.why = context ? "the choice's requirements do not pass, and it was not offered"
                              : "the choice has requirements this server does not evaluate, and was not offered";
            return out;
        }
        const DialogueAction* vendor = nullptr;
        const DialogueAction* response = nullptr;
        for (const auto& action : choice->actions) {
            if (action.opens_vendor() && !vendor) vendor = &action;
            else if (action.sets_certification() && !out.certification) out.certification = &action;
            else if (action.story_response()) out.quest_actions.push_back(&action);
            else if (action.action_response() && !response) response = &action;
            else if (action.quest_action()) out.quest_actions.push_back(&action);
            else out.not_done.push_back(action.type + (action.window.empty() ? "" : " " + action.window));
        }
        if (vendor) {
            out.vendor_def = vendor->vendor_def;
            out.vendor_def_name = vendor->vendor_def_name;
        }
        if (response) {
            out.response = response->response;
            out.response_name = response->response_name;
        }
        if (choice->next) {
            // A choice that also acts and leads on (the Caravan Master's
            // "Yes", AR_ResetCaravans then back to its greeting) advances;
            // what it does is the caller's to carry out or log.
            const auto walked = walk(choice->next, context);
            // The Automatic nodes it passes on the way take their choices'
            // actions too, after the choice's own.
            for (const auto* action : hop_actions(walked.landing)) out.quest_actions.push_back(action);
            if (!walked.landed) {
                // A chain of Automatic nodes that ends on one whose choice leads on nowhere (Distant Relatives'
                // Emiguel_DLG_14 -> _16 -> _18, whose last choice completes the quest's closing objective): the
                // dialogue closes there, after the actions of each choice the chain took and of that last one.
                if (walked.closing)
                    for (const auto& action : walked.closing->actions)
                        if (action.quest_action()) out.quest_actions.push_back(&action);
                out.kind = DialogueOutcome::Kind::Close;
                out.why = "it leads to an Automatic node that goes nowhere";
                return out;
            }
            if (const auto* landed = node(walked.landing.node); landed && landed->needs_sub_dialogue()) {
                // A Confirmation, an AcceptQuest or a TurnIn: shown as a
                // sub-dialogue, which is the caller's to send.
                out.kind = DialogueOutcome::Kind::SubDialogue;
                out.next = walked.landing;
                out.why = "it leads to the " + landed->type + " node " + landed->name;
                return out;
            }
            out.kind = DialogueOutcome::Kind::Advance;
            out.next = walked.landing;
            return out;
        }
        if (vendor) out.kind = DialogueOutcome::Kind::OpenVendor;
        else if (response) out.kind = DialogueOutcome::Kind::ActionResponse;
        else {
            out.kind = DialogueOutcome::Kind::Close;
            out.why = at->exhaust.empty() ? "the node is exhausted" : "the node is exhausted (" + at->exhaust + ")";
        }
        return out;
    }

    /// The instance a dialogue opens with: the greeting's offered choices,
    /// the NPC as its source, the greeting as the response shown, in
    /// greeting -- CurrentNode stays 0 (tank pkt125, caravan pkt239).
    std::optional<protocol::emit::DialogueInstanceWire> greeting_instance(
        uint64_t root_id, const protocol::emit::FIntrepidNetworkGUID& npc,
        const DialogueContext* context = nullptr) const {
        const auto landing = greeting(root_id, context);
        if (!landing) return std::nullopt;
        protocol::emit::DialogueInstanceWire out;
        out.choices = choices_of(landing->node, context);
        out.source = npc;
        out.response_node = landing->node;
        out.in_greeting = true;
        return out;
    }

    /// The instance after choice `index` on the node `shown` shows advanced
    /// to `next`: the previous node is the one shown before (0 from the
    /// greeting), or the last Automatic hop; the previous choice the one
    /// made, or that hop's (mage pkt181, caravan pkt431 and pkt508).
    protocol::emit::DialogueInstanceWire advanced_instance(const protocol::emit::DialogueInstanceWire& shown,
                                                           int32_t index, const DialogueLanding& next,
                                                           const DialogueContext* context = nullptr) const {
        protocol::emit::DialogueInstanceWire out = shown;
        if (next.through_automatic()) {
            out.previous_node = next.hop_node;
            out.previous_choice_node = next.hop_node;
            out.previous_choice_index = next.hop_index;
        } else {
            out.previous_node = shown.current_node;
            out.previous_choice_node = shown.response_node;
            out.previous_choice_index = index;
        }
        out.current_node = next.node;
        out.response_node = next.node;
        out.choices = choices_of(next.node, context);
        out.in_greeting = false;
        return out;
    }

    /// A node's offered choices as FDialogueInstance lists them, each of
    /// EDialogChoiceType `type` (a quest offer's or a talk objective's node
    /// marks its own: docs/starter-quests.md "Story quests").
    std::vector<protocol::emit::DialogueChoiceWire> choices_of(uint64_t node_id,
                                                               const DialogueContext* context = nullptr,
                                                               uint8_t type = 0) const {
        std::vector<protocol::emit::DialogueChoiceWire> out;
        for (const auto index : offered(node_id, context)) out.push_back({node_id, index, type});
        return out;
    }

    /// The instance a dialogue opens with on a dynamic node -- where a quest
    /// offer or a talk objective opens, the character's greeting in their
    /// stead: its offered choices marked `type`, the NPC as its source, the
    /// node as the response shown, in greeting. Nothing when the node lands
    /// nowhere.
    std::optional<protocol::emit::DialogueInstanceWire> dynamic_instance(
        uint64_t node_id, const protocol::emit::FIntrepidNetworkGUID& npc, uint8_t type,
        const DialogueContext* context = nullptr) const {
        const auto landing = land(node_id, context);
        if (!landing) return std::nullopt;
        protocol::emit::DialogueInstanceWire out;
        out.choices = choices_of(landing->node, context, type);
        out.source = npc;
        out.response_node = landing->node;
        out.in_greeting = true;
        return out;
    }

private:
    /// The one walk through Automatic nodes, which `land` and `choose` both make: each Automatic node takes its first
    /// passing choice that leads somewhere (without a context: its first with no requirements that leads somewhere,
    /// else its first that leads somewhere), and the walk lands on the first node that is not Automatic. It stops
    /// without landing at a node the file lacks, at one it has already taken a choice of (a loop), after
    /// kMaxAutomaticHops, and at a dead end: an Automatic node no passing choice of which leads on, whose first
    /// passing choice (it leads nowhere) is reported as `closing`. The hops made are reported either way.
    DialogueWalk walk(uint64_t node_id, const DialogueContext* context) const {
        DialogueWalk out;
        for (int hops = 0; hops <= kMaxAutomaticHops; ++hops) {
            const auto* at = node(node_id);
            if (!at) return out;
            if (!at->automatic()) {
                out.landing.node = node_id;
                out.landed = true;
                return out;
            }
            const auto& made = out.landing.hops;
            if (std::any_of(made.begin(), made.end(), [node_id](const auto& hop) { return hop.first == node_id; })) return out;
            const DialogueChoice* taken = nullptr;
            for (const auto& choice : at->choices)
                if (choice.next && passes(choice, context)) { taken = &choice; break; }
            if (!taken && !context)
                for (const auto& choice : at->choices)
                    if (choice.next) { taken = &choice; break; }
            if (!taken) {
                for (const auto& choice : at->choices)
                    if (passes(choice, context)) { out.closing = &choice; break; }
                return out;
            }
            out.landing.hop_node = node_id;
            out.landing.hop_index = taken->index;
            out.landing.hops.push_back({node_id, taken->index});
            node_id = taken->next;
        }
        return out;
    }

    std::unordered_map<uint64_t, DialogueNode> nodes_;
    std::unordered_map<uint64_t, DialogueRoot> roots_;
    std::set<uint64_t> dynamic_;
};

}  // namespace aoc::world
