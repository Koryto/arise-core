#pragma once
// Who owns which freehold estate, kept across a restart: the boundary FreeholdService
// (features/freeholds/net/freehold_service.h) reads and writes it through, and
// features/freeholds/storage/freehold_store.h implements (docs/code-conventions.md: persistence goes through an interface
// in src/storage). A row is node.freehold_owners (migration 89).
//
// The three rules the database keeps -- an estate has one owner, a character owns one estate, an account owns one (the
// shared development account does not count) -- are the primary key, the unique owner_character and the partial unique
// owner_account of that table. The writes below classify a conflict from the rows themselves, in the transaction that
// would write, and so decide it for every process that serves the world.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::storage {

/// One owned estate.
struct FreeholdOwnership {
    int64_t estate = 0;     // the FFreeholdEstateRecord's id (design/freehold-estates.json)
    std::string character;  // the owner: player.characters.id
    std::string account;    // its account, 32 lowercase hex digits (the spelling of aoc::accounts::kDevAccountId)

    bool operator==(const FreeholdOwnership&) const = default;
};

/// What a write found. The refusals come in the order retail's purchase dialogue refuses in.
enum class FreeholdWriteOutcome : uint8_t {
    Written,             // the row is stored (and, for a purchase, the price taken with it)
    EstateTaken,         // another character owns the estate
    CharacterOwnsThis,   // the character owns this very estate
    CharacterOwnsOther,  // the character owns another estate
    AccountOwns,         // another character of the character's account owns an estate (the development account is exempt)
    InsufficientFunds,   // the wallet cannot pay the price (a purchase only)
};

struct FreeholdWrite {
    FreeholdWriteOutcome outcome = FreeholdWriteOutcome::Written;
    int64_t balance = 0;  // Written by a purchase: the wallet's balance after the price, in copper
};

class IFreeholdRepository {
public:
    virtual ~IFreeholdRepository() = default;

    /// Every owned estate. Throws when the store cannot answer.
    virtual std::vector<FreeholdOwnership> load_all() = 0;

    /// The account a character belongs to, 32 lowercase hex digits; nullopt for a character the store does not hold.
    /// Throws when the store cannot answer.
    virtual std::optional<std::string> account_of(const std::string& character_id) = 0;

    /// `copper` of `currency` taken from the character and the estate made its own, in ONE transaction: both or neither.
    /// Throws, nothing stored, when the store fails or the character does not exist; a conflict or a purse that cannot pay
    /// is an outcome, not a throw. The wallet's new balance is `balance` of a Written result.
    virtual FreeholdWrite purchase(int64_t estate, const std::string& character_id, uint64_t currency, int64_t copper) = 0;

    /// The estate made the character's own for nothing, under the same rules (a game master's gift). Throws, nothing
    /// stored, when the store fails or the character does not exist.
    virtual FreeholdWrite grant(int64_t estate, const std::string& character_id) = 0;

    /// The estate's owner removed, nothing given back. False when the estate had no owner. Throws when the store fails.
    virtual bool remove(int64_t estate) = 0;
};

}  // namespace aoc::storage
