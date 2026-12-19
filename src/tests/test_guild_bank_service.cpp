// GuildBankService (features/guilds/net/guild_bank_service.h, docs/guilds.md "Guild bank") through a fake sink, no database: the three requests'
// parse edges, membership, the rights of a rank (the leader always holds all), every refusal code, the 250 ms rate limit, the rows of `bank:state`
// (only with the ledger bit, inside 900 characters), the ledger's pages, the tax settings (read with view, written with manage accounts or by the
// leader), the tax a source pays (tax_for), the caches that change only after a committed write, and the new state a move pushes to the other
// online members who may view the bank (#1442).
#undef NDEBUG
#include "features/client_mod/wire/mod_channel.h"
#include "features/guilds/data/guild_captured_ranks.h"
#include "features/guilds/net/guild_bank_service.h"

#include "protocol/emit/guid_hex.h"
#include "tests/source_pins.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace aoc::guilds;

namespace {

constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
const std::string kAnna = "00000000000000000000000000000a01", kBert = "00000000000000000000000000000a02", kCara = "00000000000000000000000000000a03";
const Guid kGuild{1, 2, 3, 4};
const std::string kGuildHex = aoc::protocol::emit::GuidHex::format(kGuild);

class FakeSink final : public IGuildBankSink {
public:
    std::string who_id = kAnna;
    bool known = true;
    std::optional<int64_t> carried = 1000;
    bool fail_transfer = false;
    std::vector<BankLedgerRow> rows;  // newest first, ids falling
    bool fail_settings = false;
    int settings_saved = 0;
    std::string settings_guild;
    BankSettings settings_last;
    int transfers = 0;
    int64_t last_delta = 0;
    std::string last_guild;
    int64_t bank = 0;  // what the fake database holds
    std::optional<std::string> probation_text;   // set: the account is on probation, and this is what it is told
    std::optional<std::string> corrupted_text;   // set: the character is Corrupted and refused guild bank transfers
    std::vector<std::pair<std::string, std::string>> callouts;   // (key, text) of every send_callout
    bool record_rows = false;                    // set: a transfer writes its ledger row, as guild.bank_adjust does
    int ledger_reads = 0;
    std::map<std::string, std::string> online;   // character id -> connection
    std::vector<std::pair<std::string, std::string>> pushed;   // (key, reply) of every push
    bool fail_push = false;
    int64_t now = 1770000000;                    // the fake wall clock, unix seconds
    int64_t now_unix() override { return now; }

    std::optional<std::string> client_of(const std::string& character_id) override {
        const auto it = online.find(character_id);
        return it == online.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
    bool push(const std::string& key, const std::string& reply) override {
        pushed.emplace_back(key, reply);
        return !fail_push;
    }

    std::optional<std::string> probation(const std::string&) override { return probation_text; }
    std::optional<std::string> corrupted_refusal(const std::string&) override { return corrupted_text; }
    void send_callout(const std::string& key, const std::string& text) override { callouts.emplace_back(key, text); }

    std::optional<GuildCharacter> character(const std::string&) override {
        if (!known) return std::nullopt;
        return GuildCharacter{who_id, who_id == kAnna ? "Anna" : "Other", {0xa01, 0, 0, 0}, "Cleric", 12};
    }
    std::optional<int64_t> wallet(const std::string&) override { return carried; }
    std::optional<BankBalances> transfer(const std::string&, const std::string& guild, int64_t to_bank) override {
        ++transfers;
        if (fail_transfer) return std::nullopt;
        last_guild = guild;
        last_delta = to_bank;
        bank += to_bank;
        *carried -= to_bank;
        if (record_rows) {
            const int64_t id = rows.empty() ? 1 : rows.front().id + 1;
            rows.insert(rows.begin(), BankLedgerRow{id, 1770000000 + id, to_bank > 0 ? "deposit" : "withdraw", to_bank, bank,
                                                    who_id == kAnna ? "Anna" : "Other"});
        }
        return BankBalances{*carried, bank};
    }
    std::vector<BankLedgerRow> ledger(const std::string&, int64_t before_id, int limit) override {
        ++ledger_reads;
        std::vector<BankLedgerRow> out;
        for (const auto& row : rows)
            if ((before_id == 0 || row.id < before_id) && out.size() < static_cast<size_t>(limit)) out.push_back(row);
        return out;
    }
    bool save_settings(const std::string& guild, int percent, int sources) override {
        if (fail_settings) return false;
        ++settings_saved;
        settings_guild = guild;
        settings_last = {percent, sources};
        return true;
    }
};

GuildRank rank_with(const std::string& name, std::initializer_list<size_t> flags) {
    GuildRank rank;
    rank.name = name;
    for (const auto flag : flags) rank.permissions[flag] = true;
    return rank;
}

// Ranks: 0 nothing, 1 view only, 2 view + deposit, 3 view + withdraw + ledger, 4 view + deposit + withdraw + ledger + manage.
GuildRecord guild_of(const std::vector<std::pair<std::string, uint8_t>>& members) {
    GuildRecord guild;
    guild.guid = kGuild;
    guild.name = "Eisenfaust";
    guild.leader = kAnna;
    guild.ranks = {rank_with("None", {}), rank_with("Viewer", {kPermissionViewBank}),
                   rank_with("Depositor", {kPermissionViewBank, kPermissionDepositBank}),
                   rank_with("Withdrawer", {kPermissionViewBank, kPermissionWithdrawBank, kPermissionViewLedger}),
                   rank_with("Banker", {kPermissionViewBank, kPermissionDepositBank, kPermissionWithdrawBank, kPermissionViewLedger,
                                        kPermissionManageBankAccounts})};
    for (const auto& [id, rank] : members) guild.members.push_back({id, "x", "Cleric", 12, rank, 1770000000});
    return guild;
}

struct Fixture {
    FakeSink sink;
    GuildRegistry registry;
    std::unique_ptr<GuildBankService> service;
    explicit Fixture(GuildRecord guild = guild_of({{kAnna, 4}, {kBert, 1}, {kCara, 0}}), std::map<std::string, int64_t> balances = {},
                     std::map<std::string, BankSettings> settings = {}) {
        GuildSnapshot snapshot;
        snapshot.guilds.push_back(std::move(guild));
        registry.load(std::move(snapshot));
        service = std::make_unique<GuildBankService>(registry, sink, std::move(balances), std::move(settings));
    }
    std::string ask(const std::string& request, const std::string& key = "c") {
        return service->handle(key, request);
    }
};

void the_requests_parse_exactly() {
    Fixture f;
    f.sink.carried = 1000;
    assert(f.ask("") == "bank:error usage");
    assert(f.ask("dance") == "bank:error usage");
    assert(f.ask("open 5") == "bank:error usage");
    assert(f.ask("deposit") == "bank:error amount");
    assert(f.ask("deposit -5") == "bank:error amount");
    assert(f.ask("deposit 0") == "bank:error amount");
    assert(f.ask("deposit 12x") == "bank:error amount");
    assert(f.ask("deposit +5") == "bank:error amount");
    assert(f.ask("deposit 5 6") == "bank:error amount");
    assert(f.ask("deposit 99999999999999999999") == "bank:error amount");  // 20 digits
    assert(f.ask("deposit 9223372036854775808") == "bank:error amount");   // INT64_MAX + 1
    assert(f.ask("withdraw -1") == "bank:error amount");
    assert(f.sink.transfers == 0);
    assert(f.ask("deposit 100") == "bank:ok 100 900");
    assert(f.ask("withdraw 40") == "bank:ok 60 940");
}

void only_a_member_may_ask() {
    Fixture f;
    f.sink.known = false;
    assert(f.ask("open") == "bank:error noguild");
    f.sink.known = true;
    f.sink.who_id = "00000000000000000000000000000f00";  // a character in no guild
    assert(f.ask("open") == "bank:error noguild");
    assert(f.ask("deposit 5") == "bank:error noguild");
    assert(f.sink.transfers == 0);
}

void a_rank_holds_what_its_flags_say() {
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}, {kCara, 2}}));
    f.sink.who_id = kBert;  // view only
    assert(f.ask("open") == "bank:state 0 1 0 0");
    assert(f.ask("deposit 5") == "bank:error perm");
    assert(f.ask("withdraw 5") == "bank:error perm");
    f.sink.who_id = kCara;  // view + deposit
    assert(f.ask("open") == "bank:state 0 3 0 0");
    assert(f.ask("deposit 5") == "bank:ok 5 995");
    assert(f.ask("withdraw 5") == "bank:error perm");
    assert(f.sink.transfers == 1);
}

void a_rank_without_view_cannot_open() {
    Fixture f(guild_of({{kAnna, 4}, {kBert, 0}}));
    f.sink.who_id = kBert;
    assert(f.ask("open") == "bank:error perm");
    assert(f.ask("deposit 1") == "bank:error perm");
}

void the_leader_holds_all_whatever_the_rank() {
    Fixture f(guild_of({{kAnna, 0}, {kBert, 1}}));  // Anna leads and her rank has no flag at all
    assert(f.ask("open") == "bank:state 0 31 0 0");
    assert(f.ask("deposit 10") == "bank:ok 10 990");
    assert(f.ask("withdraw 10") == "bank:ok 0 1000");
}

void the_wallet_and_the_bank_bound_a_move() {
    Fixture f(guild_of({{kAnna, 4}}), {{kGuildHex, 50}});
    f.sink.carried = 100;
    assert(f.ask("deposit 101") == "bank:error wallet");
    assert(f.ask("withdraw 51") == "bank:error funds");
    f.sink.carried = std::nullopt;  // not read yet
    assert(f.ask("deposit 1") == "bank:error wallet");
    assert(f.ask("withdraw 1") == "bank:error wallet");
    assert(f.sink.transfers == 0);
}

void a_balance_past_int64_is_refused_on_both_sides() {
    Fixture f(guild_of({{kAnna, 4}}), {{kGuildHex, kMax - 5}});
    f.sink.carried = 100;
    assert(f.ask("deposit 6") == "bank:error overflow");  // bank + 6 > INT64_MAX
    f.sink.carried = kMax - 5;
    assert(f.ask("withdraw 6") == "bank:error overflow");  // wallet + 6 > INT64_MAX
    assert(f.sink.transfers == 0);
    f.sink.carried = 100;
    f.sink.bank = kMax - 5;
    assert(f.ask("deposit 5") == "bank:ok 9223372036854775807 95");
}

void a_failed_transfer_leaves_the_cache_alone() {
    Fixture f(guild_of({{kAnna, 4}}), {{kGuildHex, 70}});
    f.sink.carried = 100;
    f.sink.fail_transfer = true;
    assert(f.ask("deposit 10") == "bank:error store");
    assert(f.ask("withdraw 10") == "bank:error store");
    assert(f.service->balance_of(kGuild) == 70 && f.ask("open") == "bank:state 70 31 0 0");
    f.sink.fail_transfer = false;
    f.sink.bank = 70;
    assert(f.ask("deposit 10") == "bank:ok 80 90" && f.service->balance_of(kGuild) == 80);
    assert(f.sink.last_guild == kGuildHex && f.sink.last_delta == 10);
}

BankLedgerRow row_of(int64_t id, int64_t at, const char* kind, int64_t delta, int64_t after, const std::string& name) {
    return {id, at, kind, delta, after, name};
}

size_t rows_in(const std::string& reply) {
    size_t rows = 1;
    for (const char c : reply) rows += c == ';';
    return rows;
}

void rows_come_only_with_the_ledger_right() {
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}, {kCara, 3}}));
    f.sink.rows = {row_of(9, 1770000300, "withdraw", -50, 150, "Anna"), row_of(8, 1770000200, "tax_vendor", 200, 200, "Bert, the; Bold")};
    const std::string rows = "9,1770000300,withdraw,-50,150,Anna;8,1770000200,tax_vendor,+200,200,Bert the Bold";
    assert(f.ask("open") == "bank:state 0 31 0 0 " + rows);
    f.sink.who_id = kBert;
    assert(f.ask("open") == "bank:state 0 1 0 0");
    f.sink.who_id = kCara;
    assert(f.ask("open") == "bank:state 0 13 0 0 " + rows);
}

void the_first_page_keeps_as_many_rows_as_fit_in_900() {
    Fixture f;
    for (int i = 0; i < 20; ++i)
        f.sink.rows.push_back(row_of(100 - i, 1770000000 + i, i % 2 ? "tax_crate" : "deposit", kMax, kMax, std::string(100, static_cast<char>('a' + i))));
    const auto reply = f.ask("open");
    assert(reply.size() <= aoc::client_mod::kReplyBudget);
    assert(reply.rfind("bank:state 0 31 0 0 100,1770000000,deposit,+", 0) == 0);
    // Newest first, the oldest dropped: fewer than the 12 fetched survive 100-character names, and the one that would not fit is gone whole.
    assert(rows_in(reply) >= 1 && rows_in(reply) < 12);
    // With ordinary names all 12 fetched stay, never more.
    f.sink.rows.clear();
    for (int i = 0; i < 20; ++i) f.sink.rows.push_back(row_of(100 - i, 1770000000 + i, "deposit", 5, 5, "Anna"));
    const auto short_reply = f.ask("open");
    assert(rows_in(short_reply) == 12 && short_reply.size() <= aoc::client_mod::kReplyBudget);
}

void the_ledger_pages_by_id() {
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}, {kCara, 3}}));
    for (int i = 0; i < 30; ++i) f.sink.rows.push_back(row_of(30 - i, 1770000000 + i, "deposit", 5, 5, "Anna"));
    // The state shows ids 30..19; the next page starts below the last id seen.
    const auto first = f.ask("open");
    assert(first.find(" 30,") != std::string::npos && first.find(";19,") != std::string::npos && first.find(";18,") == std::string::npos);
    const auto second = f.ask("ledger 19");
    assert(second.rfind("bank:ledger 18,", 0) == 0 && second.find(";7,") != std::string::npos && second.find(";6,") == std::string::npos);
    assert(rows_in(second) == 12 && second.size() <= aoc::client_mod::kReplyBudget);
    const auto last = f.ask("ledger 7");
    assert(last.rfind("bank:ledger 6,", 0) == 0 && last.find(";1,") != std::string::npos && rows_in(last) == 6);
    assert(f.ask("ledger 1") == "bank:ledger");  // the end: no rows, nothing after the word
    assert(f.ask("ledger 0").rfind("bank:ledger 30,", 0) == 0);  // 0: from the newest
    // The same row budget as the state's.
    f.sink.rows.clear();
    for (int i = 0; i < 30; ++i) f.sink.rows.push_back(row_of(30 - i, 1770000000 + i, "tax_vendor", kMax, kMax, std::string(100, 'x')));
    const auto fat = f.ask("ledger 0");
    assert(fat.size() <= aoc::client_mod::kReplyBudget && rows_in(fat) >= 1 && rows_in(fat) < 12);
    // The ledger needs its bit, and a before_id that is a whole non-negative number.
    f.sink.who_id = kBert;  // view only
    assert(f.ask("ledger 5") == "bank:error perm");
    f.sink.who_id = kAnna;
    for (const char* bad : {"ledger", "ledger -1", "ledger x", "ledger 5 6", "ledger 1.5", "ledger +3", "ledger 9223372036854775808"})
        assert(f.ask(bad) == "bank:error usage");
}

void the_settings_are_read_with_view_and_written_with_manage() {
    Fixture f(guild_of({{kAnna, 0}, {kBert, 1}, {kCara, 2}, {"00000000000000000000000000000a04", 4}}),
              {}, {{kGuildHex, {10, 12}}});
    // Anna leads (rank 0 has no flag); Bert views; Cara views and deposits; Dora (rank 4) manages.
    assert(f.ask("open") == "bank:state 0 31 10 12");
    assert(f.ask("settings") == "bank:settings 10 12");
    f.sink.who_id = kBert;
    assert(f.ask("settings") == "bank:settings 10 12");
    assert(f.ask("settings 5 4") == "bank:error perm");
    f.sink.who_id = kCara;  // a depositor may not set the tax
    assert(f.ask("settings 5 4") == "bank:error perm");
    assert(f.sink.settings_saved == 0 && f.ask("settings") == "bank:settings 10 12");
    f.sink.who_id = "00000000000000000000000000000a04";  // manage accounts
    assert(f.ask("settings 0 0") == "bank:settings 0 0" && f.sink.settings_last == (BankSettings{0, 0}) && f.sink.settings_guild == kGuildHex);
    f.sink.who_id = kAnna;  // the leader always
    assert(f.ask("settings 100 15") == "bank:settings 100 15" && f.sink.settings_last == (BankSettings{100, 15}));
    assert(f.ask("open") == "bank:state 0 31 100 15" && f.ask("settings") == "bank:settings 100 15");
    // A rank without view cannot read them.
    Fixture g(guild_of({{kAnna, 4}, {kBert, 0}}));
    g.sink.who_id = kBert;
    assert(g.ask("settings") == "bank:error perm" && g.ask("settings 1 1") == "bank:error perm");
    g.sink.who_id = "00000000000000000000000000000f00";
    assert(g.ask("settings") == "bank:error noguild");
}

void the_settings_are_bounded_and_the_cache_follows_the_commit() {
    Fixture f(guild_of({{kAnna, 4}}), {}, {{kGuildHex, {10, 12}}});
    for (const char* bad : {"settings 101 0", "settings -1 0", "settings 5 16", "settings 5 -1", "settings 5", "settings 5 1 2", "settings x 1", "settings 5 y",
                            "settings 1.5 1", "settings +5 1", "settings 5 +1", "settings 99999999999999999999 1"})
        assert(f.ask(bad) == "bank:error usage");
    assert(f.sink.settings_saved == 0 && f.ask("settings") == "bank:settings 10 12");
    assert(f.ask("settings 100 0") == "bank:settings 100 0" && f.ask("settings 0 15") == "bank:settings 0 15");  // the edges
    assert(f.sink.settings_saved == 2);
    f.sink.fail_settings = true;
    assert(f.ask("settings 50 3") == "bank:error store");
    assert(f.ask("settings") == "bank:settings 0 15");  // the cache did not move
}

void a_source_pays_the_floor_of_its_share() {
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}}), {{kGuildHex, 100}}, {{kGuildHex, {10, kSourceVendor | kSourceCrate}}});
    const auto vendor = f.service->tax_for(kBert, kSourceVendor, 99);
    assert(vendor && vendor->guild == kGuildHex && vendor->to_bank == 9);  // 99 at 10% -> 9
    assert(f.service->tax_for(kBert, kSourceCrate, 1000)->to_bank == 100);
    assert(!f.service->tax_for(kBert, kSourceVendor, 9));                  // 9 at 10% -> 0: nothing
    assert(!f.service->tax_for(kBert, kSourceVendor, 0) && !f.service->tax_for(kBert, kSourceVendor, -5));
    // Loot and quest are off here; and even switched on they pay nothing that is called today (no hook), but tax_for answers for any bit.
    assert(!f.service->tax_for(kBert, kSourceLoot, 1000) && !f.service->tax_for(kBert, kSourceQuest, 1000));
    assert(!f.service->tax_for("00000000000000000000000000000f00", kSourceVendor, 1000));  // in no guild
    // 100% takes it all; a very large income is computed without overflow.
    f.ask("settings 100 15");
    assert(f.service->tax_for(kBert, kSourceVendor, 77)->to_bank == 77);
    f.service->adopt(kGuildHex, 0);
    assert(f.service->tax_for(kBert, kSourceQuest, kMax)->to_bank == kMax);
    f.ask("settings 99 15");
    assert(f.service->tax_for(kBert, kSourceVendor, kMax)->to_bank == int64_t{9131138316486228048});  // floor((2^63 - 1) * 99 / 100)
    // Percent 0 pays nothing whatever the sources.
    f.ask("settings 0 15");
    assert(!f.service->tax_for(kBert, kSourceVendor, 1000));
}

void a_share_the_bank_cannot_hold_is_not_taken() {
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}}), {{kGuildHex, kMax - 5}}, {{kGuildHex, {10, kSourceVendor}}});
    assert(f.service->tax_for(kBert, kSourceVendor, 50)->to_bank == 5);    // bank + 5 == INT64_MAX: fits
    assert(!f.service->tax_for(kBert, kSourceVendor, 60));                 // bank + 6 passes it: the character keeps the whole income
    f.service->adopt(kGuildHex, 0);
    assert(f.service->balance_of(kGuild) == 0 && f.service->tax_for(kBert, kSourceVendor, 60)->to_bank == 6);
    f.service->adopt(kGuildHex, 70);
    assert(f.service->balance_of(kGuild) == 70 && f.ask("open") == "bank:state 70 31 10 4");
}

void a_guild_with_copper_cannot_be_disbanded() {
    Fixture f(guild_of({{kAnna, 4}}), {{kGuildHex, 1}});
    f.sink.bank = 1;
    assert(f.service->balance_of(kGuild) == 1 && !f.service->may_disband(kGuild));
    assert(f.ask("withdraw 1") == "bank:ok 0 1001");
    assert(f.service->may_disband(kGuild));
    assert(f.ask("deposit 3") == "bank:ok 3 998" && !f.service->may_disband(kGuild));
    assert(f.service->may_disband(Guid{9, 9, 9, 9}));
}

}  // namespace

// #1442: the ledger did not update live. A deposit or withdrawal was answered to the member who made it, and the other members' open bank
// pages showed the old balance and ledger until they reopened it. Now every other online member whose rank may view the bank is sent the new
// `bank:state` unasked, with its own bits (rows only with the ledger bit), inside the request that moved the copper.
void a_move_reaches_every_other_member_who_may_view_the_bank() {
    const std::string kDora = "00000000000000000000000000000a04", kEmil = "00000000000000000000000000000a05";
    // Anna leads; Bert views only; Cara views, withdraws and reads the ledger; Dora may not view; Emil reads the ledger but is offline.
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}, {kCara, 3}, {kDora, 0}, {kEmil, 3}}));
    f.sink.record_rows = true;
    f.sink.rows = {row_of(1, 1770000001, "deposit", 1, 1, "Anna")};
    f.sink.bank = 1;
    f.service->adopt(kGuildHex, 1);
    f.sink.online = {{kAnna, "ka"}, {kBert, "kb"}, {kCara, "kc"}, {kDora, "kd"}};
    using Pushes = std::vector<std::pair<std::string, std::string>>;

    // Member A deposits; member B (and C) receive the new balance and C the new ledger row without asking for anything.
    f.sink.who_id = kAnna;
    f.sink.ledger_reads = 0;
    assert(f.ask("deposit 25", "ka") == "bank:ok 26 975");
    assert((f.sink.pushed == Pushes{{"kb", "bank:state 26 1 0 0"},
                                    {"kc", "bank:state 26 13 0 0 2,1770000002,deposit,+25,26,Anna;1,1770000001,deposit,+1,1,Anna"}}));
    assert(f.sink.ledger_reads == 1);  // read once for everyone who may see it
    // What a member is pushed is what its own `open` answers.
    f.sink.who_id = kCara;
    assert(f.ask("open", "kc") == f.sink.pushed[1].second);

    // A withdrawal by Cara reaches Anna (all bits, the new row first) and Bert, not Cara herself.
    f.sink.pushed.clear();
    assert(f.ask("withdraw 6", "kc") == "bank:ok 20 981");
    assert((f.sink.pushed.size() == 2 && f.sink.pushed[0].first == "ka" && f.sink.pushed[1] == Pushes::value_type{"kb", "bank:state 20 1 0 0"}));
    assert(f.sink.pushed[0].second.rfind("bank:state 20 31 0 0 3,1770000003,withdraw,-6,20,Other;2,", 0) == 0);

    // Nothing moved, nothing pushed: a refusal, a failed transfer, a read.
    f.sink.pushed.clear();
    f.sink.who_id = kBert;
    assert(f.ask("deposit 5", "kb") == "bank:error perm");
    f.sink.who_id = kAnna;
    f.sink.fail_transfer = true;
    assert(f.ask("deposit 5", "ka") == "bank:error store");
    f.sink.fail_transfer = false;
    assert(f.ask("open", "ka").rfind("bank:state 20 31", 0) == 0 && f.ask("ledger 0", "ka").rfind("bank:ledger 3,", 0) == 0);
    assert(f.sink.pushed.empty());

    // A push that cannot go out does not change the mover's answer.
    f.sink.fail_push = true;
    assert(f.ask("deposit 1", "ka") == "bank:ok 21 980" && f.sink.pushed.size() == 2);
    // Alone online, nobody is pushed and the ledger is not read for it.
    f.sink.fail_push = false;
    f.sink.pushed.clear();
    f.sink.online = {{kAnna, "ka"}};
    f.sink.ledger_reads = 0;
    assert(f.ask("withdraw 1", "ka") == "bank:ok 20 981" && f.sink.pushed.empty() && f.sink.ledger_reads == 0);
}
// Probation (docs/accounts.md "Probation", decided 2026-10-28): a player on probation can neither deposit nor withdraw, and is told `bank:error probation`; nothing is moved and no
// cache changes. Reading (open, ledger, settings) is not moving and stays allowed. The rank's right is read first: a member without it is told `perm`.
void an_account_on_probation_neither_deposits_nor_withdraws() {
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}}), {{kGuildHex, 50}});
    f.sink.carried = 100;
    f.sink.probation_text = "Your account is under review.";
    assert(f.ask("deposit 10") == "bank:error probation");
    assert(f.ask("withdraw 10") == "bank:error probation");
    assert(f.sink.transfers == 0 && f.service->balance_of(kGuild) == 50 && *f.sink.carried == 100);
    // The reply stays the code the mod knows; the player is also told why, in a callout.
    assert((f.sink.callouts == std::vector<std::pair<std::string, std::string>>{{"c", "Your account is under review."}, {"c", "Your account is under review."}}));
    assert(f.ask("open") == "bank:state 50 31 0 0");               // reading is allowed
    assert(f.ask("settings") == "bank:settings 0 0");
    assert(f.ask("ledger 0") == "bank:ledger");
    // A malformed move is still a malformed move; the right is read before probation, so a viewer without the right is told so.
    f.sink.who_id = kBert;
    assert(f.ask("deposit 10") == "bank:error perm");
    assert(f.sink.callouts.size() == 2);   // the rank's refusal says nothing of probation
    f.sink.who_id = kAnna;
    // Cleared (or past it, or pending resolved), the same requests move the copper.
    f.sink.probation_text.reset();
    const auto moved = f.ask("deposit 10");
    assert(moved.rfind("bank:ok", 0) == 0 && f.sink.transfers == 1);
}

// A member on probation pays no guild tax (docs/accounts.md "Probation"): the full income stays with the member, as the bank is closed to it. A member who is not on probation,
// and a call that names no connection, are taxed as before.
void a_member_on_probation_pays_no_guild_tax() {
    Fixture f(guild_of({{kAnna, 4}}), {{kGuildHex, 0}}, {{kGuildHex, BankSettings{10, kSourcesAll}}});
    const auto taxed = f.service->tax_for(kAnna, kSourceVendor, 1000, "c");
    assert(taxed && taxed->to_bank == 100);
    f.sink.probation_text = "under review";
    assert(!f.service->tax_for(kAnna, kSourceVendor, 1000, "c"));
    assert(!f.service->tax_for(kAnna, kSourceCrate, 1000, "c"));
    const auto unnamed = f.service->tax_for(kAnna, kSourceVendor, 1000);
    assert(unnamed && unnamed->to_bank == 100);   // no connection named: the sink is not asked
    f.sink.probation_text.reset();
    assert(f.service->tax_for(kAnna, kSourceVendor, 1000, "c"));
}

// Closing (AOC_GUILD_BANK_CLOSES_AT, docs/guilds.md "Guild bank"): until the deadline a balance can only go down, from it on everything is `off`, the disband hold stays.
void a_closing_bank_only_lets_the_balance_go_down() {
    constexpr int64_t kDeadline = 1770000000 + 3600;
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}}), {{kGuildHex, 500}}, {{kGuildHex, BankSettings{10, kSourcesAll}}});
    f.sink.bank = 500;
    f.service->set_closes_at(kDeadline);
    // Before the deadline: reads and withdrawals work, a deposit and a settings change are `off`, no tax share is taken.
    assert(f.ask("open") == "bank:state 500 31 10 15");
    assert(f.ask("settings") == "bank:settings 10 15");
    assert(f.ask("ledger 0") == "bank:ledger");
    assert(f.ask("deposit 10") == "bank:error off" && f.sink.transfers == 0);
    assert(f.ask("settings 50 3") == "bank:error off" && f.sink.settings_saved == 0);
    assert(f.ask("settings") == "bank:settings 10 15");
    assert(f.ask("withdraw 100") == "bank:ok 400 1100" && f.sink.last_delta == -100);
    assert(!f.service->tax_for(kBert, kSourceVendor, 1000) && !f.service->tax_for(kBert, kSourceCrate, 1000, "c"));
    assert(f.ask("deposit nonsense") == "bank:error off");   // closing is answered before the amount is read
    assert(!f.service->may_disband(kGuild));
    // The last second before the deadline is still open, the deadline itself is locked.
    f.sink.now = kDeadline - 1;
    assert(f.ask("withdraw 100") == "bank:ok 300 1200");
    f.sink.now = kDeadline;
    for (const char* request : {"open", "ledger 0", "settings", "settings 5 1", "deposit 1", "withdraw 1", "nonsense", ""})
        assert(f.ask(request) == "bank:error off");
    assert(f.sink.transfers == 2 && f.sink.settings_saved == 0);
    assert(f.service->balance_of(kGuild) == 300 && !f.service->may_disband(kGuild) && !f.service->tax_for(kBert, kSourceVendor, 1000));
    // Emptied before the lock, the guild may be disbanded; with copper in it, never.
    f.sink.now = kDeadline - 10;
    assert(f.ask("withdraw 300") == "bank:ok 0 1500" && f.service->may_disband(kGuild));
}

// Not closing (deadline 0, the default) is the bank as before.
void a_bank_without_a_deadline_is_not_closing() {
    Fixture f(guild_of({{kAnna, 4}, {kBert, 1}}), {{kGuildHex, 0}}, {{kGuildHex, BankSettings{10, kSourcesAll}}});
    f.service->set_closes_at(0);
    f.sink.now = std::numeric_limits<int64_t>::max();
    assert(f.ask("deposit 10") == "bank:ok 10 990");
    assert(f.ask("settings 20 15") == "bank:settings 20 15");
    assert(f.service->tax_for(kBert, kSourceVendor, 1000)->to_bank == 200);
}

void a_corrupted_member_cannot_deposit_or_withdraw() {
    Fixture f(guild_of({{kAnna, 4}}), {{kGuildHex, 500}}, {});
    f.sink.bank = 500;
    f.sink.corrupted_text = "You cannot use the guild bank while Corrupted.";
    assert(f.ask("open") == "bank:state 500 31 0 0");
    assert(f.ask("deposit 100") == "bank:error corrupted");
    assert(f.ask("withdraw 100") == "bank:error corrupted");
    assert(f.sink.transfers == 0 && f.sink.bank == 500 && *f.sink.carried == 1000);
    assert(f.sink.callouts.size() == 2 && f.sink.callouts[0].second == *f.sink.corrupted_text);
    f.sink.corrupted_text.reset();
    assert(f.ask("deposit 100") == "bank:ok 600 900" && f.sink.transfers == 1);
}

int main() {
    the_requests_parse_exactly();
    only_a_member_may_ask();
    a_rank_holds_what_its_flags_say();
    a_rank_without_view_cannot_open();
    the_leader_holds_all_whatever_the_rank();
    the_wallet_and_the_bank_bound_a_move();
    a_balance_past_int64_is_refused_on_both_sides();
    a_failed_transfer_leaves_the_cache_alone();
    rows_come_only_with_the_ledger_right();
    the_first_page_keeps_as_many_rows_as_fit_in_900();
    the_ledger_pages_by_id();
    the_settings_are_read_with_view_and_written_with_manage();
    the_settings_are_bounded_and_the_cache_follows_the_commit();
    a_source_pays_the_floor_of_its_share();
    a_share_the_bank_cannot_hold_is_not_taken();
    a_guild_with_copper_cannot_be_disbanded();
    an_account_on_probation_neither_deposits_nor_withdraws();
    a_member_on_probation_pays_no_guild_tax();
    a_closing_bank_only_lets_the_balance_go_down();
    a_bank_without_a_deadline_is_not_closing();
    a_corrupted_member_cannot_deposit_or_withdraw();
    a_move_reaches_every_other_member_who_may_view_the_bank();
    // GameServer's side of the push (net/game_server/guild.inl GuildBankRelay; GameServer needs a database to run, so its glue is pinned by its
    // text as test_guild_membership pins the guild relay's): a member is found among the connections, and the state goes down as the mod
    // channel's reply, the 208 answer_mod_request sends.
    {
        const auto inl = source_pins::read_source(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/guild.inl");
        const auto relay = source_pins::between(inl, "struct GuildBankRelay final", "GuildBankRelay guild_bank_relay_", "the guild bank's relay");
        const auto client_of = source_pins::between(relay, "client_of(const std::string& character_id) override", "\n", "the bank finds a member online");
        source_pins::pin(source_pins::has(client_of, "server.guild_client_of(character_id)"), "the bank finds a member online by its connections");
        const auto push = source_pins::between(relay, "bool push(const std::string& key, const std::string& reply) override", "\n    }", "the bank's push");
        source_pins::pin(source_pins::has(push, "aoc::client_mod::kReplyField, aoc::client_mod::reply_parameters(reply)"),
                         "the bank's push is the mod channel's 208 reply");
    }
    std::cout << "test_guild_bank_service: all passed\n";
    return 0;
}
