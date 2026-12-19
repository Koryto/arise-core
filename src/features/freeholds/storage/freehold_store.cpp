#include "features/freeholds/storage/freehold_store.h"


#include <stdexcept>
#include <utility>

namespace aoc::storage::pg {

namespace {

using aoc::storage::FreeholdWrite;
using aoc::storage::FreeholdWriteOutcome;

// The estate's id as the numeric column takes it: unsigned decimal digits, the way node.node_levels' guid is written.
std::string estate_text(int64_t estate) {
    if (estate <= 0) throw std::invalid_argument("A freehold estate is a record id above zero");
    return std::to_string(static_cast<uint64_t>(estate));
}

// A claim through migration 173's node.freehold_claim: the turn-taking lock, the conflict reads (the estate's owner first, then whether the character or
// its account owns an estate: the order of the choices of Freehold_Purchase_Dialog, DialogueDef 6064632757113520147), the owner row and, for a purchase,
// the price, in one call. AR001 stores nothing.
FreeholdWrite claim(Session& session, int64_t estate, const std::string& character_id, uint64_t currency, int64_t copper) {
    const auto row = session.exec("select * from node.freehold_claim($1::numeric, $2::text, $3::bigint, $4::bigint)",
                                  {estate_text(estate), character_id, std::to_string(currency), std::to_string(copper)});
    const auto outcome = row.text(0, 0);
    if (outcome == "written") return FreeholdWrite{FreeholdWriteOutcome::Written, row.integer(0, 1)};
    if (outcome == "taken") return FreeholdWrite{FreeholdWriteOutcome::EstateTaken, 0};
    if (outcome == "owns_this") return FreeholdWrite{FreeholdWriteOutcome::CharacterOwnsThis, 0};
    if (outcome == "owns_other") return FreeholdWrite{FreeholdWriteOutcome::CharacterOwnsOther, 0};
    if (outcome == "account_owns") return FreeholdWrite{FreeholdWriteOutcome::AccountOwns, 0};
    throw std::invalid_argument("The character " + character_id + " does not exist: it can own no estate");
}

}  // namespace

std::vector<aoc::storage::FreeholdOwnership> FreeholdStore::load_all() {
    auto session = database_.session();
    const auto rows = session.exec("select estate, owner_character, replace(owner_account::text, '-', '')"
                                   " from node.freehold_owners order by estate");
    std::vector<aoc::storage::FreeholdOwnership> owned;
    owned.reserve(static_cast<size_t>(rows.rows()));
    for (int row = 0; row < rows.rows(); ++row) {
        aoc::storage::FreeholdOwnership found;
        found.estate = static_cast<int64_t>(rows.identifier(row, 0));
        found.character = rows.text(row, 1);
        found.account = rows.text(row, 2);
        owned.push_back(std::move(found));
    }
    return owned;
}

std::optional<std::string> FreeholdStore::account_of(const std::string& character_id) {
    auto session = database_.session();
    const auto rows = session.exec("select replace(account_id::text, '-', '') from player.characters where id = $1",
                                   {character_id});
    if (rows.empty()) return std::nullopt;
    return rows.text(0, 0);
}

FreeholdWrite FreeholdStore::purchase(int64_t estate, const std::string& character_id, uint64_t currency, int64_t copper) {
    if (copper <= 0) throw std::invalid_argument("A purchase has a price: an estate given for nothing is a grant");
    if (!currency || currency > static_cast<uint64_t>(INT64_MAX)) throw std::invalid_argument("A purchase needs a storable CurrencyDef");
    try {
        auto session = database_.session();
        return claim(session, estate, character_id, currency, copper);
    } catch (const DatabaseError& error) {
        if (error.is(kInsufficientFunds)) return FreeholdWrite{FreeholdWriteOutcome::InsufficientFunds, 0};
        throw;
    }
}

FreeholdWrite FreeholdStore::grant(int64_t estate, const std::string& character_id) {
    auto session = database_.session();
    return claim(session, estate, character_id, 0, 0);
}

bool FreeholdStore::remove(int64_t estate) {
    auto session = database_.session();
    return session.exec("select node.freehold_release($1::numeric)", {estate_text(estate)}).boolean(0, 0);
}

}  // namespace aoc::storage::pg
