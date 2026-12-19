#pragma once
// Game entry tickets: what the lobby hands a player at PlayReply and the game port asks for again.
//
// XClient's on_play issues a ticket for (account, character, world) and sends its 16-byte token to the client,
// which puts the token into the Initial packet's Intrepid extension (ue5_handshake.cpp: 16 raw bytes read as a
// GUID). The handshake then asks the table whether that token was issued, is still fresh, was issued for this
// character and was not already used by someone else. Nothing here is persisted: a server restart ends every UDP
// session anyway (secure-connections plan, 1.1).
//
// One mutex guards one hash map. `challenge` is for the receive path and allocates nothing; `issue` and `redeem`
// are per login. Lifetimes: an issued ticket lives 120 s; a redeemed one is kept 30 s more so that a resent Response
// from the same address is answered again instead of refused.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace aoc::net {

/// The ticket account of the development account; a real account's tickets carry its own 32-hex id.
inline constexpr std::string_view kLocalAccount = "local";

class EntryTickets {
public:
    using Clock = std::chrono::steady_clock;
    using Token = std::array<uint8_t, 16>;

    /// What a lookup says. Ok is the only answer that lets a connection in.
    enum class Check { Ok, Unknown, Expired, WrongCharacter, WrongAccount, Spent, Throttled };

    struct Issued {
        Token token;
        uint64_t serial;  ///< For logs: "ticket #N". The token itself is never logged.
    };

    /// An Issued ticket lives this long; a Redeemed one this long after its redemption.
    static constexpr std::chrono::seconds kIssuedTtl{120};
    static constexpr std::chrono::seconds kRedeemedTtl{30};
    /// Past this many live tickets `issue` refuses (after purging the expired ones).
    static constexpr size_t kCapacity = 8192;
    /// `issue` refuses an account, character or world id longer than this: the ids come from the client's
    /// request, and the table keeps them for the ticket's lifetime. A character id is 32 hex digits.
    static constexpr size_t kMaxIdLength = 64;
    /// Challenges one ticket may have signed: a burst, then a steady rate.
    static constexpr double kChallengeBurst = 6;
    static constexpr double kChallengeRate = 2;  // per second

    /// A new ticket for `char_id` from the OS CSPRNG; the character's older, still unredeemed tickets are revoked
    /// (revocation is per character, not per account: before accounts exist they share one). Expired tickets are
    /// dropped on the way. Empty when the table is full, an id is too long, or a revocation arrived after
    /// `expected_generation` was read. The lobby reads that generation BEFORE checking the game token, so a
    /// delayed successful authority read cannot issue after the corresponding revocation was consumed.
    /// `session` is the launcher's session UUID; empty for the development account and standalone fixtures.
    std::optional<Issued> issue(std::string_view account, std::string_view char_id, std::string_view world_id,
                                Clock::time_point now = Clock::now(), std::string_view session = {},
                                std::optional<uint64_t> expected_generation = std::nullopt);

    /// A short-lived issuance permit, not a cached account verdict. Tracks revocations by account/session since the
    /// permit was read so another player's logout does not abort an unrelated in-flight Play.
    uint64_t issuance_generation() const;
    /// Remove issued and redeemed tickets. Each call invalidates outstanding issuance permits even if it found
    /// no ticket; otherwise a delayed Play could mint the first one after the notice was drained.
    void revoke_session(std::string_view session);
    void revoke_account(std::string_view account);

    /// The account a datagram's source claims, for `challenge` and `redeem`: nullopt is "no claim" (a plaintext
    /// source proves nothing about an account), and then the ticket's account is not compared at all.
    using AccountClaim = std::optional<std::string_view>;

    /// What the handshake asks before it signs a Challenge: would `token` let `char_id` (and, if `account` is
    /// set, that account) in, and on
    /// Ok one Challenge charged to the ticket. It neither spends a ticket nor binds it to an address, so the
    /// charge is what stops one ticket sent from many forged sources from taking the server's whole Challenge
    /// budget: each ticket gets at most kChallengeBurst Challenges and kChallengeRate more per second (a client
    /// sends an Initial and retries a few times while connecting), so draining the budget takes as many live
    /// tickets, which issuance bounds. Throttled is returned instead of Ok once the ticket's allowance is used
    /// up; every other verdict charges nothing. Allocation-free.
    Check challenge(const Token& token, std::string_view char_id, AccountClaim account,
                    Clock::time_point now = Clock::now());

    /// Judge and, on Ok, spend the ticket for `key` (the client address). Redeeming again with the same key
    /// while the ticket is Redeemed is Ok too (a resent Response, or a replayed one); another key gets Spent.
    /// Concurrent redeems of one token yield exactly one Ok per key. `serial` and `ticket_char_id` (the
    /// character the ticket was issued for, which is what the session must be opened for) may be null; both are
    /// written on Ok only. `first` (may be null) is written on every call: true only for the one call that
    /// spent the ticket, false for a repeat Ok and for every refusal. Only that call may open or restart a
    /// connection record; a repeat may at most resend the Ack, because it cannot tell a lost Ack from a
    /// Response an attacker saved and sends again inside the cookie's window. `ticket_account` (may be null) is
    /// the account the ticket was issued for, written on Ok with `serial`.
    Check redeem(const Token& token, std::string_view char_id, AccountClaim account, std::string_view key,
                 uint64_t* serial = nullptr, Clock::time_point now = Clock::now(),
                 std::string* ticket_char_id = nullptr, bool* first = nullptr, std::string* ticket_account = nullptr);

    /// Drop every ticket whose lifetime is over. `issue` calls this itself, so a server that never calls it
    /// still stays bounded by kCapacity.
    void purge(Clock::time_point now = Clock::now());

    size_t size() const;

private:
    struct Ticket {
        uint64_t serial = 0;
        std::string account;
        std::string session;
        std::string char_id;
        std::string world_id;
        Clock::time_point issued;
        Clock::time_point expires;
        bool redeemed = false;
        std::string redeemed_by;
        double challenge_tokens = kChallengeBurst;
        Clock::time_point challenge_last;
    };
    struct TokenHash {
        size_t operator()(const Token& token) const;
    };

    // Shared by challenge and redeem, called with mutex_ held. `ticket` is null for Unknown.
    static Check judge(const Ticket* ticket, std::string_view char_id, AccountClaim account, Clock::time_point now);

    struct Revocation {
        uint64_t generation = 0;
        std::string account;
        std::string session;
    };
    static constexpr size_t kRevocationHistory = 512;

    mutable std::mutex mutex_;
    std::unordered_map<Token, Ticket, TokenHash> tickets_;
    uint64_t next_serial_ = 1;
    uint64_t issuance_generation_ = 0;
    uint64_t evicted_generation_ = 0;
    std::deque<Revocation> revocations_;
};

/// The verdict as a word, for a log line and nothing else: it names what is wrong with the ticket, never the ticket.
inline const char* check_name(EntryTickets::Check check) {
    switch (check) {
    case EntryTickets::Check::Ok: return "Ok";
    case EntryTickets::Check::Unknown: return "Unknown";
    case EntryTickets::Check::Expired: return "Expired";
    case EntryTickets::Check::WrongCharacter: return "WrongCharacter";
    case EntryTickets::Check::WrongAccount: return "WrongAccount";
    case EntryTickets::Check::Spent: return "Spent";
    case EntryTickets::Check::Throttled: return "Throttled";
    }
    return "?";
}

/// The one conversion between a token and the string PlayReply carries: the token is the 16 raw bytes exactly as
/// the Initial's extension carries them, and the string is what the client makes of them, ue5::guid_to_hex (four
/// little-endian uint32, %08x, no dashes; probe P4, protocol notes, 298/298 live Initials). The same convention
/// holds for the character id.
std::string format_token(const EntryTickets::Token& token);
/// The inverse of format_token: 32 hex digits of either case, nothing else.
std::optional<EntryTickets::Token> parse_token(std::string_view text);

}  // namespace aoc::net
