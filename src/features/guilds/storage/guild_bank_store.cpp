#include "features/guilds/storage/guild_bank_store.h"

#include "storage/postgres/character_state_store.h"

namespace aoc::storage::pg {

using aoc::guilds::BankBalances;
using aoc::guilds::BankLedgerRow;
using aoc::guilds::BankSettings;
using aoc::guilds::kKindDeposit;
using aoc::guilds::kKindWithdraw;

std::map<std::string, int64_t> GuildBankStore::balances() {
    auto session = database_.session();
    const auto rows = session.exec("select guild, copper from guild.bank_accounts where copper > 0");
    std::map<std::string, int64_t> out;
    for (int row = 0; row < rows.rows(); ++row) out[rows.text(row, 0)] = rows.integer(row, 1);
    return out;
}

std::map<std::string, BankSettings> GuildBankStore::settings() {
    auto session = database_.session();
    const auto rows = session.exec("select guild, tax_percent, sources from guild.bank_settings");
    std::map<std::string, BankSettings> out;
    for (int row = 0; row < rows.rows(); ++row)
        out[rows.text(row, 0)] = {static_cast<int>(rows.integer(row, 1)), static_cast<int>(rows.integer(row, 2))};
    return out;
}

void GuildBankStore::save_settings(const std::string& guild, int percent, int sources) {
    auto session = database_.session();
    // Migration 166: guild.bank_settings_save, the row made or replaced; the table's CHECKs refuse an out-of-range value (23514).
    session.exec("select guild.bank_settings_save($1, $2::smallint, $3::smallint)", {guild, std::to_string(percent), std::to_string(sources)});
}

std::vector<BankLedgerRow> GuildBankStore::ledger(const std::string& guild, int64_t before_id, int limit) {
    auto session = database_.session();
    const auto rows = session.exec(
        "select id, at, kind, delta, balance_after, player_name from guild.bank_ledger"
        " where guild = $1 and ($2::bigint = 0 or id < $2::bigint) order by id desc limit $3::integer",
        {guild, std::to_string(before_id), std::to_string(limit)});
    std::vector<BankLedgerRow> out;
    for (int row = 0; row < rows.rows(); ++row)
        out.push_back({rows.integer(row, 0), rows.integer(row, 1), rows.text(row, 2), rows.integer(row, 3), rows.integer(row, 4), rows.text(row, 5)});
    return out;
}

int64_t GuildBankStore::tax(Session& session, const std::string& guild, const std::string& character_id, const std::string& name, int64_t to_bank,
                            std::string_view kind) {
    return session.exec("select guild.bank_adjust($1, $2, $3, $4::bigint, $5)", {guild, character_id, name, std::to_string(to_bank), std::string(kind)})
        .integer(0, 0);
}

BankBalances GuildBankStore::transfer(const std::string& guild, const std::string& character_id, const std::string& name, uint64_t currency,
                                      int64_t to_bank) {
    auto session = database_.session();
    Transaction transaction(session);
    BankBalances out;
    // The wallet first (the row lock order), then the bank; a throw leaves the transaction to roll back.
    out.wallet = WalletStore::adjust(session, character_id, currency, -to_bank,
                                     {to_bank > 0 ? MoneyReason::GuildDeposit : MoneyReason::GuildWithdraw, PartyKind::Guild, guild});
    out.bank = session.exec("select guild.bank_adjust($1, $2, $3, $4::bigint, $5)",
                            {guild, character_id, name, std::to_string(to_bank), std::string(to_bank > 0 ? kKindDeposit : kKindWithdraw)})
                   .integer(0, 0);
    transaction.commit();
    return out;
}

}  // namespace aoc::storage::pg
