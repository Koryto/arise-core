#pragma once
// The guild bank (docs/guilds.md "Guild bank"): a guild's gold, moved by the Arise client mod over its mod channel
// (features/client_mod/wire/mod_channel.h) as the requests `bank:open`, `bank:deposit <copper>`, `bank:withdraw <copper>`, `bank:ledger <before_id>`
// and `bank:settings [<percent> <sources>]`, each answered with one `bank:...` reply (formats below). There is no retail wire for it: retail's bank window was never captured, so the mod is the only client
// and the server decides everything -- membership, rights, amounts -- from its own state; the mod is untrusted.
//
// Rights: the rank flags the client's guild window edits (guild_types.h kPermissionViewBank .. kPermissionManageBankAccounts, the same flags the
// guild storage uses); the guild's leader always holds all of them. bManageGuildBankAccounts (there are no sub-accounts) gates the tax settings.
//
// The guild tax (docs/guilds.md "The tax"): a guild has a tax percent 0..100 and four source switches (loot 1, quest 2, vendor 4, crate 8). Only
// vendor sales (bit 4) and trade crate sales (bit 8) pay COPPER and are taxed (tax_for, called by net/game_server/guild.inl's tax_credit); loot
// and quests pay Glint items, which are NOT taxed, so bits 1 and 2 are stored and reported and have no hook. Loot-box copper is not taxed.
//
// The service never touches a socket or a database: the character, the carried copper and the transfer go through IGuildBankSink, which GameServer
// implements (net/game_server/guild.inl). Like the guild registry it caches what it loaded (every balance) and changes the cache only AFTER the
// transaction that moved the copper has committed. Every call is made with the server's client_mu_ held.
//
// Replies (each well under the 1024 characters of the FString, ChatMessageCodec):
//   bank:state <balance> <perms> <percent> <sources> <row>;<row>;...
//                                                  perms: bit0 view, bit1 deposit, bit2 withdraw, bit3 ledger, bit4 manage accounts (leader 31);
//                                                  a row is <id>,<unix>,<kind>,<+/-delta>,<balance_after>,<name> (kind: deposit withdraw tax_loot
//                                                  tax_quest tax_vendor tax_crate; name last, ';' and ',' removed), newest first, only with the ledger
//                                                  bit; the fifth field is absent without rows. The first page holds as many rows as fit in 900
//                                                  characters (12 are fetched and the oldest go).
//   bank:ledger <row>;<row>;...                    the next page for `ledger <before_id>` (rows with an id below it, 0 = from the newest), the same
//                                                  row format and budget; "bank:ledger" alone when the end is reached. Needs the ledger bit.
//   bank:settings <percent> <sources>              for `settings` (view bit) and after `settings <percent> <sources>` (manage bit) has been stored
//   bank:ok <bank balance> <wallet copper>         after a deposit or a withdrawal; every OTHER online member with the view bit is then
//                                                  sent a `bank:state` (its own bits and rows) unasked (announce)
//   bank:error <code>                              off usage noguild perm amount wallet funds overflow busy store probation
//                                                  (probation: the account is new, linked to a ban or still being checked, docs/accounts.md "Probation"; the mod has no text for it yet)
#include "features/guilds/data/guild_bank_types.h"
#include "features/guilds/net/guild_registry.h"
#include "features/guilds/net/guild_service.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::guilds {

class IGuildBankSink {
public:
    virtual ~IGuildBankSink() = default;
    virtual std::optional<GuildCharacter> character(const std::string& client_key) = 0;
    /// The copper the character carries; nullopt until its wallet has been read.
    virtual std::optional<int64_t> wallet(const std::string& client_key) = 0;
    /// Whether the account behind the connection is on probation (features/accounts/data/probation_rules.h): the text the player is told when it may neither deposit nor
    /// withdraw, nothing when it may. A new account, one linked to a ban and one whose check is still pending are (fail closed). The default is a sink with no accounts: everybody may.
    /// A member on probation also pays no guild tax (tax_for).
    virtual std::optional<std::string> probation(const std::string& client_key) { (void)client_key; return std::nullopt; }
    /// Non-empty callout text when a Corrupted player is refused guild bank deposits/withdrawals.
    virtual std::optional<std::string> corrupted_refusal(const std::string& client_key) { (void)client_key; return std::nullopt; }
    /// A callout line (type 1, the gathering callout's state) to that player only; best effort. The reply stays `bank:error probation` (the mod has no text for it yet).
    virtual void send_callout(const std::string& client_key, const std::string& text) { (void)client_key; (void)text; }
    /// `to_bank` copper from the character's wallet into the guild's bank (negative: out of it), in ONE transaction, then the wallet is replicated;
    /// the two balances after it, or nullopt (nothing changed) when the database refused. `guild` is the guild's guid in 32 hex digits.
    virtual std::optional<BankBalances> transfer(const std::string& client_key, const std::string& guild, int64_t to_bank) = 0;
    /// `limit` rows of the guild's ledger, newest first, the ones with an id below `before_id` (0: from the newest); empty when it could not be read.
    virtual std::vector<BankLedgerRow> ledger(const std::string& guild, int64_t before_id, int limit) = 0;
    /// Stores the guild's tax rule; false (nothing changed) when the database refused it.
    virtual bool save_settings(const std::string& guild, int percent, int sources) = 0;
    /// The connection of the character while it is online; nothing when it is not.
    virtual std::optional<std::string> client_of(const std::string& character_id) = 0;
    /// `reply` (with its "bank:" prefix) down the mod channel to that player, unasked; best effort, false when it could not go out.
    virtual bool push(const std::string& client_key, const std::string& reply) = 0;
    /// The wall clock, unix seconds: the closing deadline (set_closes_at) is read against it.
    virtual int64_t now_unix() = 0;
};

/// What a taxed income pays: `to_bank` copper into the bank of `guild` (guid in 32 hex digits).
struct BankTax {
    std::string guild;
    int64_t to_bank = 0;
};

class GuildBankService {
public:
    /// The permission bits of a `bank:state` reply.
    static constexpr int kBitView = 1, kBitDeposit = 2, kBitWithdraw = 4, kBitLedger = 8, kBitManage = 16, kBitsAll = 31;
    /// Rows fetched for a page of the ledger; the reply keeps as many of them as fit in the channel's kReplyBudget (mod_channel.h).
    static constexpr int kLedgerFetch = 12;
    /// Both outlive the service. `balances` is every guild's bank and `settings` every guild's tax rule by guild guid in 32 hex digits
    /// (GuildBankStore::balances, ::settings).
    GuildBankService(const GuildRegistry& registry, IGuildBankSink& sink, std::map<std::string, int64_t> balances,
                     std::map<std::string, BankSettings> settings)
        : registry_(registry), sink_(sink), balances_(std::move(balances)), settings_(std::move(settings)) {}

    /// The request text after "bank:" (`open`, `deposit 100`, `withdraw 5`, `ledger 120`, `settings 10 12`) from `client_key`; the reply,
    /// with its "bank:" prefix. The mod channel's rate limit (features/client_mod/net/request_gate.h) is already passed.
    std::string handle(const std::string& client_key, std::string_view request);

    /// What the guild's bank holds (0 for one that never had a row).
    int64_t balance_of(const Guid& guild) const;
    /// What `income` copper earned by `character_id` from the source `source_bit` (BankSource) pays into its guild's bank: floor(income * percent / 100).
    /// Nothing when the character is in no guild, the percent is 0, the source is off, the share is 0, or the bank could not take it (past bigint's
    /// ceiling. The caller stores the share in the same transaction as the income and then calls adopt(). A member whose connection `client_key` is on probation pays
    /// no tax -- the full income stays with the member, as the bank is closed to it (docs/accounts.md "Probation") -- an empty `client_key` asks nothing of the sink.
    std::optional<BankTax> tax_for(const std::string& character_id, int source_bit, int64_t income, const std::string& client_key = {}) const;
    /// Closing (docs/guilds.md "Guild bank", AOC_GUILD_BANK_CLOSES_AT): a deadline in unix seconds, 0 = not closing. From the moment it is set the balance can only go down: a deposit
    /// and a change of the tax settings are answered `bank:error off` and tax_for pays nothing. From the deadline on, every request is answered `bank:error off`. Balances,
    /// ledger and settings stay loaded and in the database; may_disband holds back a disband throughout. Logs the deadline.
    void set_closes_at(int64_t unix_seconds);

    /// The bank of `guild` (guid in 32 hex digits) holds `balance` after a transaction that moved copper through it has committed.
    void adopt(const std::string& guild, int64_t balance) { balances_[guild] = balance; }

    /// A guild with copper in its bank cannot be disbanded: the copper would be lost.
    bool may_disband(const Guid& guild) const { return balance_of(guild) == 0; }

private:
    /// The permission bits of `character` in `guild`: the leader holds all, anyone else what the rank's flags say.
    static int permissions(const GuildRecord& guild, const std::string& character);
    BankSettings settings_of(const std::string& guild_hex) const;
    /// Closing and its deadline has passed.
    bool locked() { return closes_at_ != 0 && sink_.now_unix() >= closes_at_; }
    /// `bank:error off` for a request that closing refuses; `what` is logged.
    std::string refuse_closing(const GuildCharacter& who, const char* what) const;
    /// `head` plus the rows (" " before the first, ";" between), the oldest dropped until the reply is within the channel's kReplyBudget.
    static std::string with_rows(const std::string& head, std::vector<BankLedgerRow> rows);
    std::string state(const std::string& guild_hex, int perms);
    /// The same reply with ledger rows already read (used only with the ledger bit).
    std::string state(const std::string& guild_hex, int perms, const std::vector<BankLedgerRow>& rows) const;
    /// After a committed deposit or withdrawal by `actor_id`: every other online member of `guild` whose rank may view the bank is sent the
    /// new `bank:state` unasked, with its own permission bits, so an open bank page shows the balance and the ledger row at once. The actor
    /// is left out: it has its `bank:ok`, and the mod asks `open` after it. The ledger is read once, for all of them.
    void announce(const GuildRecord& guild, const std::string& actor_id);
    std::string settings_reply(const GuildCharacter& who, const GuildRecord& guild, int perms, const std::vector<std::string_view>& words);
    std::string move(const std::string& client_key, const GuildCharacter& who, const GuildRecord& guild, bool deposit, std::string_view argument);

    const GuildRegistry& registry_;
    IGuildBankSink& sink_;
    std::map<std::string, int64_t> balances_;  // guild guid hex -> copper; a guild without an entry holds 0
    std::map<std::string, BankSettings> settings_;  // guild guid hex -> tax rule; a guild without an entry pays no tax
    int64_t closes_at_ = 0;  // unix seconds, 0: the bank is not closing
};

}  // namespace aoc::guilds
