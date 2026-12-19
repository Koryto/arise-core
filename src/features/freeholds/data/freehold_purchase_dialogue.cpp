#include "features/freeholds/data/freehold_purchase_dialogue.h"

#include "world/dialogue_catalog.h"

namespace aoc::freeholds {

namespace {

// The TOP node's six choices, by index (design/dialogues.json, node 0x5429e8cf35715283; docs/freeholds.md:514-519): each of the
// first five holds a question about the player and the estate, the sixth holds none.
constexpr int32_t kOwnerChoice = 0;       // Freehold_ClientIsEstateOwner(GetCurrentFreeholdEstate(GetPlayer()), GetPlayer())
constexpr int32_t kOwnedChoice = 1;       // Freehold_ClientIsEstateOwned(GetCurrentFreeholdEstate(GetPlayer()))
constexpr int32_t kOwnsAnyChoice = 2;     // Freehold_ClientPlayerOwnsAnyEstate(GetPlayer())
constexpr int32_t kNodeLevelChoice = 3;   // EnumInt(Node_GetLevel(GetCurrentNode(GetPlayer()))) < EnumInt(ENodeLevel::Village)
constexpr int32_t kLevelChoice = 4;       // GetCharacterLevel(GetPlayer()) < 20
constexpr int32_t kOfferChoice = 5;       // no requirement

}  // namespace

std::optional<int32_t> FreeholdPurchaseDialogue::top_choice_for(const std::optional<FreeholdPurchase>& refusal) {
    if (!refusal) return kOfferChoice;
    // Every reason is named, none by a default, so that a reason added to the enum is a warning here until it is placed.
    switch (refusal->reason) {
    case FreeholdReason::None: return kOfferChoice;
    case FreeholdReason::OwnsThisEstate: return kOwnerChoice;
    case FreeholdReason::HeldByAnother: return kOwnedChoice;
    case FreeholdReason::OwnsAnotherEstate:
    case FreeholdReason::AccountOwnsOne: return kOwnsAnyChoice;
    case FreeholdReason::NodeBelowVillage: return kNodeLevelChoice;
    case FreeholdReason::LevelTooLow: return kLevelChoice;
    case FreeholdReason::UnknownEstate:
    case FreeholdReason::NoBox:
    case FreeholdReason::NoHouse:
    case FreeholdReason::PositionUnknown:
    case FreeholdReason::NoEstateHere:
    case FreeholdReason::SeveralEstatesHere:
    case FreeholdReason::TooLittleGold:
    case FreeholdReason::NoCharacter:
    case FreeholdReason::WalletNotRead:
    case FreeholdReason::PriceUnreadable:
    case FreeholdReason::NodeLevelUnknown:
    case FreeholdReason::OwnersUnavailable:
    case FreeholdReason::StoreFailed:
    case FreeholdReason::OutcomeUnknown: return std::nullopt;
    }
    return std::nullopt;  // not reached for a value of the enum
}

std::optional<uint64_t> FreeholdPurchaseDialogue::node_after(const world::DialogueCatalog& catalog, int32_t top_choice) {
    const world::DialogueNode* top = catalog.node(kTopNode);
    if (!top) return std::nullopt;
    const world::DialogueChoice* choice = top->choice(top_choice);
    if (!choice || !choice->next) return std::nullopt;
    return choice->next;
}

}  // namespace aoc::freeholds
