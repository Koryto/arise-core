#pragma once
// economy.adjust (migration 30, 131) on a session the caller already holds: the one place the wallet's SQL is spelled. It lives in a header of its own so
// that a store which only moves coin (MailStore) need not include character_state_store.h, and WalletStore::adjust is this call.
#include "storage/postgres/connection.h"
#include "storage/postgres/money_tag.h"

#include <climits>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace aoc::storage::pg {

/// One currency of one character moves by `delta` and never below zero; returns the new balance. Throws a DatabaseError with kInsufficientFunds (AR001)
/// when the debit is larger than the balance. `tag` is booked with the change in economy.money_ledger.
inline int64_t adjust_wallet(Session& session, const std::string& id, uint64_t currency, int64_t delta, const MoneyTag& tag) {
    // The column is a signed bigint: every CurrencyDef in use (0x5429...) is below 2^63.
    if (id.empty() || !currency || currency > static_cast<uint64_t>(INT64_MAX))
        throw std::invalid_argument("A wallet adjustment needs a character id and a storable CurrencyDef");
    const auto why = money_tag_parameters(tag);
    return session.exec("select economy.adjust($1, $2::bigint, $3::bigint, $4, $5, $6, $7)",
                        {id, std::to_string(currency), std::to_string(delta), why[0], why[1], why[2], why[3]}).integer(0, 0);
}

}  // namespace aoc::storage::pg
