#pragma once
// The freehold well's purchase window, as the dialogue the client draws it from. Values and lookups only: no network, no database,
// no state.
//
// The client draws the window from the first dialogue system's copy of Freehold_Purchase_Dialog, the DialogueRoot
// zLegacy_Freehold_Purchase_Dialog, which design generator lists and design/dialogues.json holds (docs/freeholds.md,
// "The purchase window"). Its TOP node asks five questions of the player that this server's dialogue evaluator cannot answer
// (src/world/dialogue_requirements.h has no Freehold_*, Node_GetLevel or EnumInt), so the TOP is never walked: top_choice_for names
// the choice the TOP would take from the refusal the purchase rules give, node_after reads from the catalog where that choice leads,
// and the machinery every NPC dialogue uses shows that node (DialogueCatalog::dynamic_instance) and answers its 834s
// (answer_dialogue, src/world/dialogue_session.h). "A server choice" marks what is this server's own and not a read of retail.
#include "features/freeholds/data/freehold_purchase_result.h"

#include <cstdint>
#include <optional>

namespace aoc::world {
class DialogueCatalog;  // src/world/dialogue_catalog.h
}

namespace aoc::freeholds {

class FreeholdPurchaseDialogue {
public:
    /// The DialogueRoot zLegacy_Freehold_Purchase_Dialog, 6064634349883576962: design/dialogues.json ("roots"), docs/freeholds.md:500-501.
    static constexpr uint64_t kRoot = 0x5429e8cf35715282ULL;

    /// Its TOPNode, 6064634349883576963: an Automatic node with no text and six choices (docs/freeholds.md:507-519).
    static constexpr uint64_t kTopNode = 0x5429e8cf35715283ULL;

    /// The ActionResponse the confirmation node's "Yes!" carries, 6064632757397028914: ActionResponse_PurchaseFreehold, whose
    /// ResponseType is PurchaseFreeholdEstate (design/dialogues.json, the first choice of node 0x5429e8cf35715292;
    /// docs/freeholds.md:537,542-544; client type layout). It is not on the wire: the node carries it, and a
    /// DialogueOutcome names it as `response` when the 834 picks that choice.
    static constexpr uint64_t kPurchaseResponse = 0x5429e75c6dd90032ULL;

    /// How far from the well a player may stand with the window open, in centimetres. A server choice: ICD_DefaultInteract's 230
    /// (radius plus tolerance, which the well uses having no ICD of its own: src/world/quest_objects.h:371-375) plus the 200 an
    /// object's dialogue gets (`quest_objects_.reach_cm(o) + 200` in `finish_quest_object_use`, src/net/game_server/quest_objects.inl).
    /// docs/freeholds.md:636-638.
    static constexpr double kWellReachCm = 430.0;

    /// The TOP choice (its index in the node's list, which is also the ChoiceIndex) the dialogue takes for `refusal`, the purchase
    /// rules' answer for the estate (`nullopt`: nothing refuses). The TOP takes the first of five questions that holds and, when
    /// none does, its sixth choice; the purchase rules refuse in the same order (docs/freeholds.md:553-561):
    ///
    ///   OwnsThisEstate                     0   "Welcome home!" and its topics
    ///   HeldByAnother                      1   "This freehold has already been purchased."
    ///   OwnsAnotherEstate, AccountOwnsOne  2   "You already own a freehold. ..." (the account half is a server choice: the TOP asks
    ///                                          Freehold_ClientPlayerOwnsAnyEstate, and this server holds a character and an account to one)
    ///   NodeBelowVillage                   3   "The local node must have gown to be a village or larger ..."
    ///   LevelTooLow                        4   "You must be at least level 20 ..."
    ///   no refusal, or reason None         5   the offer, which asks for the confirmation
    ///
    /// Any other reason has no node that fits (the estate is unknown or has no box, the character, the owners or the node's level
    /// are not known, and every reason of the payment and the write, which the TOP never asks): `nullopt`, and the caller tells the
    /// player another way.
    static std::optional<int32_t> top_choice_for(const std::optional<FreeholdPurchase>& refusal);

    /// Where TOP choice `top_choice` leads in `catalog`, its NextNode: the node to open the window on. For choice 5 that is the
    /// Automatic offer node, which DialogueCatalog::dynamic_instance passes on to the confirmation. `nullopt` when the catalog does
    /// not hold the dialogue (design/dialogues.json missing, or written before the root was listed) or the TOP has no such choice.
    static std::optional<uint64_t> node_after(const world::DialogueCatalog& catalog, int32_t top_choice);
};

}  // namespace aoc::freeholds
