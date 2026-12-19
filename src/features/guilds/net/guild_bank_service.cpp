#include "features/guilds/net/guild_bank_service.h"

#include "features/client_mod/wire/mod_channel.h"
#include "protocol/emit/guid_hex.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <limits>
#include <sstream>

namespace aoc::guilds {

using aoc::protocol::emit::GuidHex;

namespace {

std::string error(const char* code) { return std::string("bank:error ") + code; }

/// The whitespace-separated tokens of `text` (spaces only; the mod sends single spaces).
std::vector<std::string_view> tokens_of(std::string_view text) {
    std::vector<std::string_view> out;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t start = text.find_first_not_of(' ', pos);
        if (start == std::string_view::npos) break;
        const size_t end = std::min(text.find(' ', start), text.size());
        out.push_back(text.substr(start, end - start));
        pos = end;
    }
    return out;
}

/// A name for a row: ';' and ',' are the reply's separators.
std::string clean(const std::string& name) {
    std::string out;
    for (const char c : name)
        if (c != ';' && c != ',') out += c;
    return out;
}

/// A whole decimal token from 0 to INT64_MAX.
std::optional<int64_t> bounded_int64(std::string_view token) {
    int64_t value = 0;
    const auto [end, parsed] = std::from_chars(token.data(), token.data() + token.size(), value);
    if (token.empty() || parsed != std::errc() || end != token.data() + token.size() || value < 0) return std::nullopt;
    return value;
}

/// A whole decimal token in [low, high]; nothing for anything else (a sign, a letter, a gap, a number past the range).
std::optional<int> bounded_int(std::string_view token, int low, int high) {
    int value = 0;
    const auto [end, parsed] = std::from_chars(token.data(), token.data() + token.size(), value);
    if (token.empty() || parsed != std::errc() || end != token.data() + token.size() || value < low || value > high) return std::nullopt;
    return value;
}

}  // namespace

int GuildBankService::permissions(const GuildRecord& guild, const std::string& character) {
    if (guild.leader == character) return kBitsAll;
    int bits = 0;
    if (rank_permits(guild, character, kPermissionViewBank)) bits |= kBitView;
    if (rank_permits(guild, character, kPermissionDepositBank)) bits |= kBitDeposit;
    if (rank_permits(guild, character, kPermissionWithdrawBank)) bits |= kBitWithdraw;
    if (rank_permits(guild, character, kPermissionViewLedger)) bits |= kBitLedger;
    if (rank_permits(guild, character, kPermissionManageBankAccounts)) bits |= kBitManage;
    return bits;
}

int64_t GuildBankService::balance_of(const Guid& guild) const {
    const auto it = balances_.find(GuidHex::format(guild));
    return it == balances_.end() ? 0 : it->second;
}

BankSettings GuildBankService::settings_of(const std::string& guild_hex) const {
    const auto it = settings_.find(guild_hex);
    return it == settings_.end() ? BankSettings{} : it->second;
}

void GuildBankService::set_closes_at(int64_t unix_seconds) {
    closes_at_ = unix_seconds;
    if (!closes_at_) return;
    const std::time_t at = static_cast<std::time_t>(closes_at_);
    std::tm utc{};
#if defined(_MSC_VER)
    gmtime_s(&utc, &at);
#else
    gmtime_r(&at, &utc);
#endif
    std::ostringstream iso;
    iso << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    spdlog::info("[GuildBank] closing: withdrawals until {}, locked after", iso.str());
}

std::string GuildBankService::refuse_closing(const GuildCharacter& who, const char* what) const {
    spdlog::info("[GuildBank] {} may not {}: the bank is closing", who.name, what);
    return error("off");
}

std::optional<BankTax> GuildBankService::tax_for(const std::string& character_id, int source_bit, int64_t income, const std::string& client_key) const {
    const auto* guild = registry_.guild_of(character_id);
    if (!guild || income <= 0) return std::nullopt;
    if (closes_at_) return std::nullopt;  // closing: the balance only goes down
    if (!client_key.empty() && sink_.probation(client_key)) return std::nullopt;
    const std::string guild_hex = GuidHex::format(guild->guid);
    const auto rule = settings_of(guild_hex);
    if (rule.percent <= 0 || !(rule.sources & source_bit)) return std::nullopt;
    // floor(income * percent / 100) without forming income * percent, which can pass int64 (and MSVC has no __int128):
    // with income = 100q + r, it is q * percent + r * percent / 100, each part in range for percent <= 100.
    const int64_t percent = rule.percent;
    const auto to_bank = (income / 100) * percent + (income % 100) * percent / 100;
    if (to_bank <= 0 || balance_of(guild->guid) > std::numeric_limits<int64_t>::max() - to_bank) return std::nullopt;
    return BankTax{guild_hex, to_bank};
}

std::string GuildBankService::handle(const std::string& client_key, std::string_view request) {
    if (locked()) {  // from the deadline on, whatever the request
        spdlog::info("[GuildBank] {} refused: the bank is closed", client_key);
        return error("off");
    }
    const auto words = tokens_of(request);
    if (words.empty() || (words[0] != "open" && words[0] != "deposit" && words[0] != "withdraw" && words[0] != "ledger" && words[0] != "settings"))
        return error("usage");
    const auto who = sink_.character(client_key);
    const auto* guild = who ? registry_.guild_of(who->id) : nullptr;
    if (!who || !guild) return error("noguild");
    const int perms = permissions(*guild, who->id);

    if (words[0] == "open") {
        if (words.size() != 1) return error("usage");
        if (!(perms & kBitView)) return error("perm");
        return state(GuidHex::format(guild->guid), perms);
    }
    if (words[0] == "ledger") {
        const auto before = words.size() == 2 ? bounded_int64(words[1]) : std::nullopt;
        if (!before) return error("usage");
        if (!(perms & kBitLedger)) return error("perm");
        return with_rows("bank:ledger", sink_.ledger(GuidHex::format(guild->guid), *before, kLedgerFetch));
    }
    if (words[0] == "settings") return settings_reply(*who, *guild, perms, words);
    const bool deposit = words[0] == "deposit";
    if (deposit && closes_at_) return refuse_closing(*who, "deposit");
    if (!(perms & (deposit ? kBitDeposit : kBitWithdraw))) return error("perm");
    if (const auto refusal = sink_.corrupted_refusal(client_key)) {
        spdlog::info("[GuildBank] {} may not {}: the character is Corrupted", who->name, deposit ? "deposit" : "withdraw");
        sink_.send_callout(client_key, *refusal);
        return error("corrupted");
    }
    // Probation (docs/accounts.md "Probation"): after the rank's right, so that a member who has none is told so; before anything is read or moved.
    if (const auto probation = sink_.probation(client_key)) {
        spdlog::info("[GuildBank] {} may not {}: the account is on probation", who->name, deposit ? "deposit" : "withdraw");
        sink_.send_callout(client_key, *probation);
        return error("probation");
    }
    // "exactly one decimal token": a missing or an extra argument is an amount that is not one.
    return move(client_key, *who, *guild, deposit, words.size() == 2 ? words[1] : std::string_view());
}

std::string GuildBankService::with_rows(const std::string& head, std::vector<BankLedgerRow> rows) {
    const auto build = [&] {
        std::string out = head;
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            out += i == 0 ? " " : ";";
            out += std::to_string(row.id) + "," + std::to_string(row.at) + "," + row.kind + "," + (row.delta > 0 ? "+" : "") +
                   std::to_string(row.delta) + "," + std::to_string(row.balance_after) + "," + clean(row.player_name);
        }
        return out;
    };
    auto reply = build();
    while (!rows.empty() && reply.size() > aoc::client_mod::kReplyBudget) {  // the oldest rows go first
        rows.pop_back();
        reply = build();
    }
    return reply;
}

std::string GuildBankService::state(const std::string& guild_hex, int perms) {
    if (!(perms & kBitLedger)) return state(guild_hex, perms, {});
    return state(guild_hex, perms, sink_.ledger(guild_hex, 0, kLedgerFetch));
}

std::string GuildBankService::state(const std::string& guild_hex, int perms, const std::vector<BankLedgerRow>& rows) const {
    const auto balance = balances_.find(guild_hex);
    const auto rule = settings_of(guild_hex);
    const std::string head = "bank:state " + std::to_string(balance == balances_.end() ? 0 : balance->second) + " " + std::to_string(perms) + " " +
                             std::to_string(rule.percent) + " " + std::to_string(rule.sources);
    if (!(perms & kBitLedger)) return head;
    return with_rows(head, rows);
}

void GuildBankService::announce(const GuildRecord& guild, const std::string& actor_id) {
    const std::string guild_hex = GuidHex::format(guild.guid);
    std::optional<std::vector<BankLedgerRow>> rows;  // read once, when the first member who may see them is online
    int sent = 0, failed = 0;
    for (const auto& member : guild.members) {
        if (member.character_id == actor_id) continue;
        const int perms = permissions(guild, member.character_id);
        if (!(perms & kBitView)) continue;
        const auto key = sink_.client_of(member.character_id);
        if (!key) continue;
        if ((perms & kBitLedger) && !rows) rows = sink_.ledger(guild_hex, 0, kLedgerFetch);
        if (sink_.push(*key, state(guild_hex, perms, (perms & kBitLedger) ? *rows : std::vector<BankLedgerRow>{})))
            ++sent;
        else
            ++failed;
    }
    if (sent + failed > 0) spdlog::info("[GuildBank] The new state of {} went to {} online members ({} could not be sent)", guild.name, sent, failed);
}

std::string GuildBankService::settings_reply(const GuildCharacter& who, const GuildRecord& guild, int perms,
                                             const std::vector<std::string_view>& words) {
    const std::string guild_hex = GuidHex::format(guild.guid);
    const auto reply = [](const BankSettings& rule) { return "bank:settings " + std::to_string(rule.percent) + " " + std::to_string(rule.sources); };
    if (words.size() == 1) return (perms & kBitView) ? reply(settings_of(guild_hex)) : error("perm");
    const auto percent = words.size() == 3 ? bounded_int(words[1], 0, 100) : std::nullopt;
    const auto sources = words.size() == 3 ? bounded_int(words[2], 0, kSourcesAll) : std::nullopt;
    if (!percent || !sources) return error("usage");
    if (closes_at_) return refuse_closing(who, "change the tax settings");
    if (!(perms & kBitManage)) return error("perm");
    if (!sink_.save_settings(guild_hex, *percent, *sources)) return error("store");
    settings_[guild_hex] = {*percent, *sources};  // only after the commit
    spdlog::info("[GuildBank] {} sets the tax of {} to {}% on sources {}", who.name, guild.name, *percent, *sources);
    return reply(settings_[guild_hex]);
}

std::string GuildBankService::move(const std::string& client_key, const GuildCharacter& who, const GuildRecord& guild, bool deposit,
                                   std::string_view argument) {
    int64_t amount = 0;
    const auto [end, parsed] = std::from_chars(argument.data(), argument.data() + argument.size(), amount);
    if (argument.empty() || parsed != std::errc() || end != argument.data() + argument.size() || amount <= 0) return error("amount");

    constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
    const auto wallet = sink_.wallet(client_key);
    const std::string guild_hex = GuidHex::format(guild.guid);
    const int64_t bank = balance_of(guild.guid);
    if (!wallet) return error("wallet");
    if (deposit) {
        if (amount > *wallet) return error("wallet");
        if (bank > kMax - amount) return error("overflow");
    } else {
        if (amount > bank) return error("funds");
        if (*wallet > kMax - amount) return error("overflow");
    }
    const auto after = sink_.transfer(client_key, guild_hex, deposit ? amount : -amount);
    if (!after) return error("store");
    balances_[guild_hex] = after->bank;  // only after the commit
    spdlog::info("[GuildBank] {} {} {} copper {} {}: the bank holds {}, the wallet {}", who.name, deposit ? "deposits" : "withdraws", amount,
                 deposit ? "into" : "from", guild.name, after->bank, after->wallet);
    announce(guild, who.id);
    return "bank:ok " + std::to_string(after->bank) + " " + std::to_string(after->wallet);
}

}  // namespace aoc::guilds
