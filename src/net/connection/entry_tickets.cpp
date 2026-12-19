#include "net/connection/entry_tickets.h"

#include "protocol/wire/ue5_primitives.h"
#include "util/secure_random.h"

#include <algorithm>
#include <cstring>

namespace aoc::net {

size_t EntryTickets::TokenHash::operator()(const Token& token) const {
    // The token is 128 random bits: its first 8 bytes already are a uniform hash.
    size_t value = 0;
    std::memcpy(&value, token.data(), sizeof(value));
    return value;
}

EntryTickets::Check EntryTickets::judge(const Ticket* ticket, std::string_view char_id, AccountClaim account,
                                        Clock::time_point now) {
    if (!ticket) return Check::Unknown;
    if (now >= ticket->expires) return Check::Expired;
    if (ticket->char_id != char_id) return Check::WrongCharacter;
    if (account && ticket->account != *account) return Check::WrongAccount;
    return ticket->redeemed ? Check::Spent : Check::Ok;
}

std::optional<EntryTickets::Issued> EntryTickets::issue(std::string_view account, std::string_view char_id,
                                                        std::string_view world_id, Clock::time_point now,
                                                        std::string_view session, std::optional<uint64_t> expected_generation) {
    if (account.size() > kMaxIdLength || char_id.size() > kMaxIdLength || world_id.size() > kMaxIdLength ||
        session.size() > kMaxIdLength)
        return std::nullopt;
    std::lock_guard<std::mutex> lock(mutex_);
    if (expected_generation && *expected_generation != issuance_generation_) {
        if (*expected_generation < evicted_generation_) return std::nullopt;
        for (const auto& rev : revocations_) {
            if (rev.generation <= *expected_generation) continue;
            if ((!rev.account.empty() && rev.account == account) ||
                (!rev.session.empty() && !session.empty() && rev.session == session))
                return std::nullopt;
        }
    }
    // One pass drops the expired and the character's older unredeemed tickets.
    // ponytail: a full scan per issue (<= 8192 entries, once per Play click); add a char_id index if issue ever
    // becomes hot.
    for (auto it = tickets_.begin(); it != tickets_.end();) {
        const Ticket& ticket = it->second;
        if (now >= ticket.expires || (!ticket.redeemed && ticket.char_id == char_id))
            it = tickets_.erase(it);
        else
            ++it;
    }
    if (tickets_.size() >= kCapacity) return std::nullopt;

    Issued issued;
    do {
        aoc::util::secure_random(issued.token.data(), issued.token.size());
    } while (tickets_.count(issued.token) != 0);  // 2^-128 per live ticket, but it costs one lookup
    issued.serial = next_serial_++;

    Ticket& ticket = tickets_[issued.token];
    ticket.serial = issued.serial;
    ticket.account = std::string(account);
    ticket.session = std::string(session);
    ticket.char_id = std::string(char_id);
    ticket.world_id = std::string(world_id);
    ticket.issued = now;
    ticket.expires = now + kIssuedTtl;
    return issued;
}

uint64_t EntryTickets::issuance_generation() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return issuance_generation_;
}

void EntryTickets::revoke_session(std::string_view session) {
    if (session.empty()) return;  // an accountless development ticket has no launcher session
    std::lock_guard<std::mutex> lock(mutex_);
    ++issuance_generation_;
    revocations_.push_back({issuance_generation_, {}, std::string(session)});
    if (revocations_.size() > kRevocationHistory) {
        evicted_generation_ = revocations_.front().generation;
        revocations_.pop_front();
    }
    std::erase_if(tickets_, [&](const auto& row) { return row.second.session == session; });
}

void EntryTickets::revoke_account(std::string_view account) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++issuance_generation_;
    revocations_.push_back({issuance_generation_, std::string(account), {}});
    if (revocations_.size() > kRevocationHistory) {
        evicted_generation_ = revocations_.front().generation;
        revocations_.pop_front();
    }
    std::erase_if(tickets_, [&](const auto& row) { return row.second.account == account; });
}

EntryTickets::Check EntryTickets::challenge(const Token& token, std::string_view char_id, AccountClaim account,
                                            Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = tickets_.find(token);
    Ticket* ticket = it == tickets_.end() ? nullptr : &it->second;
    const Check result = judge(ticket, char_id, account, now);
    if (result != Check::Ok) return result;
    const double elapsed = std::chrono::duration<double>(now - ticket->challenge_last).count();
    if (ticket->challenge_last != Clock::time_point{} && elapsed > 0)
        ticket->challenge_tokens = std::min(kChallengeBurst, ticket->challenge_tokens + elapsed * kChallengeRate);
    ticket->challenge_last = now;
    if (ticket->challenge_tokens < 1) return Check::Throttled;
    ticket->challenge_tokens -= 1;
    return Check::Ok;
}

EntryTickets::Check EntryTickets::redeem(const Token& token, std::string_view char_id, AccountClaim account,
                                         std::string_view key, uint64_t* serial, Clock::time_point now,
                                         std::string* ticket_char_id, bool* first_redeem, std::string* ticket_account) {
    if (first_redeem) *first_redeem = false;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = tickets_.find(token);
    Ticket* ticket = it == tickets_.end() ? nullptr : &it->second;
    Check result = judge(ticket, char_id, account, now);
    if (result == Check::Spent && ticket->redeemed_by == key) result = Check::Ok;  // a resent Response
    if (result != Check::Ok) return result;
    if (!ticket->redeemed) {
        ticket->redeemed = true;
        ticket->redeemed_by = std::string(key);
        ticket->expires = now + kRedeemedTtl;
        if (first_redeem) *first_redeem = true;
    }
    if (serial) *serial = ticket->serial;
    if (ticket_char_id) *ticket_char_id = ticket->char_id;
    if (ticket_account) *ticket_account = ticket->account;
    return Check::Ok;
}

void EntryTickets::purge(Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = tickets_.begin(); it != tickets_.end();) {
        if (now >= it->second.expires)
            it = tickets_.erase(it);
        else
            ++it;
    }
}

size_t EntryTickets::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tickets_.size();
}

std::string format_token(const EntryTickets::Token& token) {
    return ue5::guid_to_hex(token.data());
}

std::optional<EntryTickets::Token> parse_token(std::string_view text) {
    if (text.size() != 32) return std::nullopt;
    const auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    // The inverse of guid_to_hex: each 8-digit group is one little-endian uint32 of the raw bytes, so the
    // group's last byte is the raw word's first.
    EntryTickets::Token token;
    for (size_t word = 0; word < 4; ++word) {
        for (size_t byte = 0; byte < 4; ++byte) {
            const size_t digit = word * 8 + (3 - byte) * 2;
            const int high = nibble(text[digit]);
            const int low = nibble(text[digit + 1]);
            if (high < 0 || low < 0) return std::nullopt;
            token[word * 4 + byte] = static_cast<uint8_t>(high << 4 | low);
        }
    }
    return token;
}

}  // namespace aoc::net
