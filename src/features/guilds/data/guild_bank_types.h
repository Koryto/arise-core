#pragma once
// The guild bank as the server keeps it (docs/guilds.md "Guild bank"): a row of its ledger and the two balances a transfer ends with. Plain
// values, no network and no database: the tables are features/guilds/storage/guild_bank_store.h, the rules features/guilds/net/guild_bank_service.h.
#include <cstdint>
#include <string>
#include <string_view>

namespace aoc::guilds {

/// The kinds of a ledger row (guild.bank_ledger.kind, migration 79): a member's deposit or withdrawal, or the tax a taxed income paid. Only
/// tax_vendor and tax_crate are written today; loot and quests pay Glint items, which are not taxed (docs/guilds.md "The tax").
inline constexpr std::string_view kKindDeposit = "deposit", kKindWithdraw = "withdraw", kKindTaxLoot = "tax_loot", kKindTaxQuest = "tax_quest",
                                  kKindTaxVendor = "tax_vendor", kKindTaxCrate = "tax_crate";

/// The income sources of a guild's tax settings (guild.bank_settings.sources, migration 79). Loot and quest are stored and reported but have no
/// hook: they pay Glint items, which are not taxed. Vendor sales and trade crate sales pay copper and are.
enum BankSource : int { kSourceLoot = 1, kSourceQuest = 2, kSourceVendor = 4, kSourceCrate = 8, kSourcesAll = 15 };

/// A guild's tax rule: `percent` 0..100 of a taxed income goes to the bank, `sources` is the OR of BankSource.
struct BankSettings {
    int percent = 0;
    int sources = 0;
    bool operator==(const BankSettings&) const = default;
};

/// One row of guild.bank_ledger (migration 78, kind from 79): `delta` is signed (+ a deposit or a tax, - a withdrawal), `balance_after` the bank
/// after it, `at` unix seconds, `id` its place in the guild's order (newest has the highest).
struct BankLedgerRow {
    int64_t id = 0;
    int64_t at = 0;
    std::string kind;
    int64_t delta = 0;
    int64_t balance_after = 0;
    std::string player_name;
    bool operator==(const BankLedgerRow&) const = default;
};

/// What a committed transfer left: the character's copper and the bank's.
struct BankBalances {
    int64_t wallet = 0;
    int64_t bank = 0;
    bool operator==(const BankBalances&) const = default;
};

}  // namespace aoc::guilds
