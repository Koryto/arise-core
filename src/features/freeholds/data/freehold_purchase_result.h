#pragma once
// What a freehold purchase comes back as, and why. Values only: no network, no database, no state.
//
// FreeholdPurchaseResult is retail's EFreeholdPurchaseErrorType, value for value
// (client type layout): the code the client's purchase dialog is answered with.
// The SDK dump names the enum and nothing that carries it, and no capture holds a purchase, so no wire is written here;
// the values are kept so that the day the answer is sent, this is what it holds. Refund and FeatureDisabled are retail's and
// are never produced by this server: nothing is refunded (a removal gives nothing back) and the feature is not switched.
//
// FreeholdReason is the server's own reading and never goes on a wire: the same result can have several causes, and a
// game master reading the log or the chat reply needs the one that applied. The refusals come in retail's order, which is
// the order of the choices of the dialogue the purchase is made in (DialogueDef 6064632757113520147, Freehold_Purchase_Dialog);
// the choice ids below are that dialogue's.
#include <cstdint>

namespace aoc::freeholds {

enum class FreeholdPurchaseResult : uint8_t {
    Success = 0,
    Unavailable = 1,
    AccountAlreadyOwns = 2,
    CharacterAlreadyOwns = 3,
    InsufficientFunds = 4,
    Refund = 5,
    FeatureDisabled = 6,
    DatabaseFailure = 7,
    ServiceFailure = 8,
};

enum class FreeholdReason : uint8_t {
    None = 0,  // Success

    // ---- Unavailable ------------------------------------------------------------------------------------
    UnknownEstate,       // not one of design/freehold-estates.json's records
    NoBox,               // the estate is painted nowhere in the area map: no spot to buy it from
    NoHouse,             // no house stands there (no placement, or FreeholdLayout::house_stands fails): nothing to sell
    PositionUnknown,     // a purchase where the buyer stands, and its position is not known yet
    NoEstateHere,        // ... and no estate's box holds it
    SeveralEstatesHere,  // ... and several boxes hold it, so the buyer has to name one
    HeldByAnother,       // another character owns the estate (choice 6064632757144322070)
    NodeBelowVillage,    // the node whose zone holds the spot is below Village (choice 6064632757157756958)
    LevelTooLow,         // the character is below level 20 (choice 6064632757162999841)

    // ---- CharacterAlreadyOwns (choice 6064632757116207125) ----------------------------------------------------
    OwnsThisEstate,      // the buyer's character owns this very estate
    OwnsAnotherEstate,   // ... owns another one (a character holds one)

    // ---- AccountAlreadyOwns (choice 6064632757151989787) ------------------------------------------------------
    AccountOwnsOne,      // another character of the buyer's account owns one (an account holds one; the shared
                         // development account is exempt)

    // ---- InsufficientFunds ------------------------------------------------------------------------------------
    TooLittleGold,       // the wallet cannot pay the price

    // ---- ServiceFailure ---------------------------------------------------------------------------------------
    NoCharacter,         // the connection plays no character the server knows
    WalletNotRead,       // the character's wallet was not read this session: a price against it would be against nothing
    PriceUnreadable,     // the design data does not give the price
    NodeLevelUnknown,    // the spot lies in a node whose level is not known: the node levels are not loaded (not "below Village")

    // ---- DatabaseFailure --------------------------------------------------------------------------------------
    OwnersUnavailable,   // the store could not be read: the owners, or the buyer's account
    StoreFailed,         // the store failed the write, and the owners read again afterwards show it did not land
    OutcomeUnknown,      // the store failed the write and the owners could not be read afterwards: whether it landed is not known
};

/// One purchase or grant, answered.
struct FreeholdPurchase {
    FreeholdPurchaseResult result = FreeholdPurchaseResult::ServiceFailure;
    FreeholdReason reason = FreeholdReason::NoCharacter;
    int64_t estate = 0;  // the estate asked for (its record id); 0 when none was resolved
    int64_t paid = 0;    // copper taken: a bought estate's price on Success, 0 for a grant

    bool ok() const { return result == FreeholdPurchaseResult::Success; }
};

/// A removal, answered.
enum class FreeholdRemoval : uint8_t {
    Removed,         // the owner is gone and every holder of the map was told
    NotOwned,        // the estate had no owner: nothing changed
    StoreFailed,     // the store failed the removal, and the owners read again afterwards show the owner is still there
    OutcomeUnknown,  // the store failed the removal and the owners could not be read afterwards: whether it landed is not known
};

}  // namespace aoc::freeholds
