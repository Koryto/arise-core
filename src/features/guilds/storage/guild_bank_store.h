#pragma once
// A guild's bank: its copper and the ledger of what went in and out (migration 78, docs/guilds.md "Guild bank", docs/persistence.md "Guilds").
// The tables are written only by guild.bank_adjust, which the server's role may execute (tools/db/roles.sql): the balance never goes below zero
// (AR001) and every change has its ledger row, with its kind (deposit, withdraw, tax_*: migration 79). A guild's tax rule is guild.bank_settings,
// written by guild.bank_settings_save (migration 166).
//
// A transfer is ONE transaction with the character's wallet, shaped like WarehouseStore::purchase: economy.adjust on the wallet first, then
// guild.bank_adjust, then commit -- the copper is in the wallet or in the bank, never in both and never in neither. Lock order is always the
// wallet row, then the bank row.
#include "features/guilds/data/guild_bank_types.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::storage::pg {

class GuildBankStore {
public:
    explicit GuildBankStore(Database& database) : database_(database) {}

    /// Every guild's balance by guild guid (32 hex digits); a guild with no row holds 0 and is not in the map.
    std::map<std::string, int64_t> balances();
    /// Every guild's tax rule by guild guid; a guild with no row pays no tax and is not in the map.
    std::map<std::string, aoc::guilds::BankSettings> settings();
    /// Stores the guild's tax rule (insert or replace). Throws a DatabaseError (23503 for a guild that does not exist, 23514 for a value out of range).
    void save_settings(const std::string& guild, int percent, int sources);
    /// `limit` rows of the guild's ledger, newest first, the ones with an id below `before_id` (0: from the newest).
    std::vector<aoc::guilds::BankLedgerRow> ledger(const std::string& guild, int64_t before_id, int limit);
    /// `to_bank` copper moves from the character's `currency` into the guild's bank (negative: out of it), in one transaction. Throws a DatabaseError
    /// (kInsufficientFunds when either side would go below zero, 22003 past bigint's ceiling) with nothing changed.
    aoc::guilds::BankBalances transfer(const std::string& guild, const std::string& character_id, const std::string& name, uint64_t currency,
                                       int64_t to_bank);

    /// A taxed income's share, inside the caller's transaction (the `also` of CharacterPersistence::store_with_money, AFTER economy.adjust: the lock
    /// order is the wallet row, then the bank row): `to_bank` copper into the guild's bank as a ledger row of `kind` (kKindTaxVendor, kKindTaxCrate). The bank's
    /// balance after it; the caller adopts it once the transaction has committed.
    static int64_t tax(Session& session, const std::string& guild, const std::string& character_id, const std::string& name, int64_t to_bank,
                       std::string_view kind);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
