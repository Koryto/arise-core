#pragma once
// What the server does with a player's 834 ServerSelectDialogueChoice
// (docs/trading.md "Dialogue"), decided apart from the sending so the
// rules can be tested: GameServer::handle_dialogue_response (dialogue.inl)
// carries the step out.
//
//   a choice       on the node shown, one of those offered, from beside the
//                  NPC: what the graph makes of it (world/dialogue_catalog.h)
//                  -- the next node sent, the store opened with the dialogue
//                  left as it is, or the dialogue closed (an action response
//                  this server does not do, or an exhausted node). A choice
//                  not offered now is ignored; one from past the NPC's
//                  reach closes the dialogue.
//   Esc            SubDialogue with QuestResponse Close: the dialogue closes.
//   Yes / Accept   SubDialogue with QuestResponse Accept or Decline, naming no
//                  node (the client's HandleSubDialogueResponse, exe
//                  protocol-ref): the answer to the sub-dialogue queued first
//                  -- a Confirmation, a quest to accept -- the caller's to
//                  carry out.
//   a window shut  DialogueActionWindow: a store the dialogue opened is
//                  closed and the dialogue stays usable, as retail's did
//                  (the Caravansary helper, caravan session pkt25371 and
//                  pkt25457); NodeSummary, which follows every close of the
//                  dialogue window, needs no answer.
#include "protocol/emit/dialogue_codec.h"
#include "world/dialogue_catalog.h"

#include <string>

namespace aoc::world {

struct DialogueStep {
    enum class Do {
        Nothing,      // no answer
        Send,         // `next` goes out: the dialogue advanced
        OpenStore,    // the store `outcome` names; the dialogue stays
        StoreClosed,  // the store the dialogue opened is gone; the dialogue stays
        Close,        // every leaf back to its default
        SubDialogue,  // `outcome.next` is a Confirmation, AcceptQuest or TurnIn node: the caller queues it
        Answer,       // the queued sub-dialogue is answered: `accept` or not
    };
    Do action = Do::Nothing;
    bool accept = false;                         // Answer: Accept (Yes), else Decline (No)
    protocol::emit::DialogueInstanceWire next;  // Send
    DialogueOutcome outcome;                     // a choice's, for the store and the log
    std::string why;                             // for the log
};

/// The step for `response`, from a connection that holds `sent`, with a
/// dialogue open on it (`open`) or not, a store open from it
/// (`store_open`), and the player within the NPC's reach and sight
/// (`beside`) or not. `context` is the player the requirements are
/// evaluated for (world/dialogue_requirements.h); without one a choice with
/// requirements is never taken.
inline DialogueStep answer_dialogue(const DialogueCatalog& catalog, const protocol::emit::DialogueInstanceWire& sent,
                                    bool open, bool store_open, bool beside,
                                    const protocol::emit::DialogueResponse& response,
                                    const DialogueContext* context = nullptr) {
    using Codec = protocol::emit::DialogueCodec;
    using Do = DialogueStep::Do;
    DialogueStep step;
    switch (response.type) {
    case Codec::kResponseChoice:
        break;
    case Codec::kResponseSubDialogue:
        // HandleSubDialogueResponse (exe protocol-ref) names no node: the
        // answer is to the sub-dialogue queued first.
        if (response.quest == Codec::kQuestClose) {
            step.action = Do::Close;
            step.why = "the player closed it";
        } else if (!open || sent.sub_dialogues.empty()) {
            step.why = "a sub-dialogue answer, and none is queued here";
        } else if (response.quest == Codec::kQuestAccept || response.quest == Codec::kQuestDecline) {
            step.action = Do::Answer;
            step.accept = response.quest == Codec::kQuestAccept;
            step.why = step.accept ? "accepted" : "declined";
        } else {
            step.why = "a sub-dialogue answer of an unknown kind";
        }
        return step;
    case Codec::kResponseActionWindow:
        if (response.window == Codec::kWindowVendor && open && store_open) {
            step.action = Do::StoreClosed;
            step.why = "the store the dialogue opened closes; the dialogue stays";
        } else {
            step.why = std::string("the ") + std::string(Codec::window_name(response.window)) +
                       " window closed; nothing to answer";
        }
        return step;
    default:
        step.why = "ResponseType None";
        return step;
    }
    if (!open) {
        // The client holds a dialogue the server has let go of: close it.
        if (!sent.empty()) step.action = Do::Close;
        step.why = "no dialogue is open here";
        return step;
    }
    bool offered = false;
    for (const auto& each : sent.choices)
        if (each.node == response.node && each.index == response.index) offered = true;
    if (response.node != sent.response_node || !offered) {
        step.why = "not a choice the dialogue offers now";
        return step;
    }
    if (!beside) {
        step.action = Do::Close;
        step.why = "the player is no longer beside the NPC";
        return step;
    }
    // Offered, so taken as offered: its requirements are not asked again (a
    // roll that offered it is not rolled a second time).
    step.outcome = catalog.choose(response.node, response.index, context, true);
    step.why = step.outcome.why;
    switch (step.outcome.kind) {
    case DialogueOutcome::Kind::Advance:
        step.action = Do::Send;
        step.next = catalog.advanced_instance(sent, response.index, step.outcome.next, context);
        break;
    case DialogueOutcome::Kind::OpenVendor:
        step.action = Do::OpenStore;
        break;
    case DialogueOutcome::Kind::ActionResponse:
        step.action = Do::Close;
        step.why = step.outcome.response_name + " is not done on this server";
        break;
    case DialogueOutcome::Kind::Close:
        step.action = Do::Close;
        if (step.outcome.choice) step.why = "\"" + step.outcome.choice->text + "\"";
        break;
    case DialogueOutcome::Kind::SubDialogue:
        step.action = Do::SubDialogue;
        break;
    case DialogueOutcome::Kind::Refused:
        break;
    }
    return step;
}

}  // namespace aoc::world
