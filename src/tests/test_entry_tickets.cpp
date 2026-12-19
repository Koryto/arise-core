// EntryTickets (net/connection/entry_tickets.h): every Check value, the idempotent redeem, revocation per
// character, the capacity, exactly one winner among 16 concurrent redeemers, and a challenge() that allocates nothing.
#undef NDEBUG
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <latch>
#include <new>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "net/connection/entry_tickets.h"
#include "protocol/wire/ue5_primitives.h"

// Counts every global allocation while armed; challenge() must not make one.
static std::atomic<bool> g_count_allocations{false};
static std::atomic<size_t> g_allocations{0};
void* operator new(size_t size) {
    if (g_count_allocations.load(std::memory_order_relaxed)) g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

using aoc::net::EntryTickets;
using Check = EntryTickets::Check;
using Clock = EntryTickets::Clock;

namespace {

const auto kT0 = Clock::time_point{} + std::chrono::hours(1);
constexpr std::string_view kAccount = "local";

EntryTickets::Token other_token(EntryTickets::Token token) {
    token[0] ^= 1;
    return token;
}

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

}  // namespace

int main() {
    // ── Each Check value ────────────────────────────────────────────────────
    {
        EntryTickets tickets;
        const auto issued = tickets.issue(kAccount, "char-a", "world-1", kT0);
        assert(issued);
        const auto& token = issued->token;
        assert(tickets.challenge(token, "char-a", kAccount, kT0) == Check::Ok);
        assert(tickets.challenge(other_token(token), "char-a", kAccount, kT0) == Check::Unknown);
        assert(tickets.challenge(token, "char-b", kAccount, kT0) == Check::WrongCharacter);
        assert(tickets.challenge(token, "char-a", "someone-else", kT0) == Check::WrongAccount);
        // The last instant before the 120 s are over, and the first after.
        assert(tickets.challenge(token, "char-a", kAccount, kT0 + std::chrono::seconds(119)) == Check::Ok);
        assert(tickets.challenge(token, "char-a", kAccount, kT0 + EntryTickets::kIssuedTtl) == Check::Expired);
        // challenge() does not spend it.
        assert(tickets.challenge(token, "char-a", kAccount, kT0) == Check::Ok);
        uint64_t serial = 0;
        assert(tickets.redeem(token, "char-a", kAccount, "1.2.3.4:5", &serial, kT0) == Check::Ok);
        assert(serial == issued->serial);
        assert(tickets.challenge(token, "char-a", kAccount, kT0) == Check::Spent);
    }

    // ── No account claim (a plaintext source): the account is not compared, every other verdict stays ──────
    {
        EntryTickets tickets;
        const std::string real = "0123456789abcdef0123456789abcdef";   // what XClient issues for a real account
        const auto token = tickets.issue(real, "char-a", "w", kT0)->token;
        const auto none = EntryTickets::AccountClaim{};
        assert(tickets.challenge(token, "char-a", none, kT0) == Check::Ok);
        assert(tickets.challenge(token, "char-a", real, kT0) == Check::Ok);
        assert(tickets.challenge(token, "char-a", kAccount, kT0) == Check::WrongAccount);                 // another account's tunnel
        assert(tickets.challenge(token, "char-a", std::string_view(), kT0) == Check::WrongAccount);       // "": no live tunnel
        assert(tickets.challenge(token, "char-b", none, kT0) == Check::WrongCharacter);                   // A's ticket is not B's
        assert(tickets.challenge(other_token(token), "char-a", none, kT0) == Check::Unknown);
        assert(tickets.challenge(token, "char-a", none, kT0 + EntryTickets::kIssuedTtl) == Check::Expired);
        assert(tickets.redeem(token, "char-b", none, "k1", nullptr, kT0) == Check::WrongCharacter);
        assert(tickets.redeem(token, "char-a", kAccount, "k1", nullptr, kT0) == Check::WrongAccount);
        assert(tickets.redeem(token, "char-a", none, "k1", nullptr, kT0) == Check::Ok);
        assert(tickets.redeem(token, "char-a", none, "k2", nullptr, kT0) == Check::Spent);
        assert(tickets.challenge(token, "char-a", none, kT0) == Check::Spent);
        // The dev account's ticket passes with no claim and with its own.
        const auto dev = tickets.issue(kAccount, "char-d", "w", kT0)->token;
        assert(tickets.challenge(dev, "char-d", none, kT0) == Check::Ok && tickets.challenge(dev, "char-d", kAccount, kT0) == Check::Ok);
        assert(tickets.challenge(dev, "char-d", real, kT0) == Check::WrongAccount);
        // A real-account refusal path with no claim allocates nothing either.
        g_allocations = 0;
        g_count_allocations = true;
        const Check r = tickets.challenge(dev, "char-x", none, kT0);
        g_count_allocations = false;
        assert(g_allocations == 0 && r == Check::WrongCharacter);
    }

    // ── challenge(): the verdict plus a per-ticket allowance of 6 and 2 a second ─────────────────────────────
    {
        EntryTickets tickets;
        const auto token = tickets.issue(kAccount, "char-a", "w", kT0)->token;
        for (int i = 0; i < 6; ++i) assert(tickets.challenge(token, "char-a", kAccount, kT0) == Check::Ok);
        assert(tickets.challenge(token, "char-a", kAccount, kT0) == Check::Throttled);
        assert(tickets.challenge(token, "char-a", kAccount, kT0 + std::chrono::milliseconds(400)) == Check::Throttled);
        assert(tickets.challenge(token, "char-a", kAccount, kT0 + std::chrono::milliseconds(500)) == Check::Ok);   // +1 token
        assert(tickets.challenge(token, "char-a", kAccount, kT0 + std::chrono::milliseconds(500)) == Check::Throttled);
        // A long quiet refills to the burst, not beyond.
        for (int i = 0; i < 6; ++i) assert(tickets.challenge(token, "char-a", kAccount, kT0 + std::chrono::seconds(60)) == Check::Ok);
        assert(tickets.challenge(token, "char-a", kAccount, kT0 + std::chrono::seconds(60)) == Check::Throttled);
        // Every other verdict charges nothing.
        assert(tickets.challenge(other_token(token), "char-a", kAccount, kT0) == Check::Unknown);
        assert(tickets.challenge(token, "char-b", kAccount, kT0 + std::chrono::seconds(100)) == Check::WrongCharacter);
        assert(tickets.challenge(token, "char-a", kAccount, kT0 + EntryTickets::kIssuedTtl) == Check::Expired);
        // And no allocation.
        g_allocations = 0;
        g_count_allocations = true;
        const Check r = tickets.challenge(token, "char-a", kAccount, kT0 + std::chrono::seconds(110));
        g_count_allocations = false;
        assert(g_allocations == 0 && r == Check::Ok);
    }

    // ── Redeem: idempotent for its own key, Spent for another, wrong claims refused and not spent ───────
    {
        EntryTickets tickets;
        const auto token = tickets.issue(kAccount, "char-a", "w", kT0)->token;
        assert(tickets.redeem(other_token(token), "char-a", kAccount, "k1", nullptr, kT0) == Check::Unknown);
        assert(tickets.redeem(token, "char-b", kAccount, "k1", nullptr, kT0) == Check::WrongCharacter);
        assert(tickets.redeem(token, "char-a", "x", "k1", nullptr, kT0) == Check::WrongAccount);
        assert(tickets.challenge(token, "char-a", kAccount, kT0) == Check::Ok);  // none of that spent it
        // `first` is true for the one call that spent the ticket, false for a repeat Ok and for every refusal.
        bool first = true;
        assert(tickets.redeem(token, "char-b", kAccount, "k1", nullptr, kT0, nullptr, &first) == Check::WrongCharacter && !first);
        assert(tickets.redeem(token, "char-a", kAccount, "k1", nullptr, kT0, nullptr, &first) == Check::Ok && first);
        assert(tickets.redeem(token, "char-a", kAccount, "k1", nullptr, kT0 + std::chrono::seconds(5), nullptr, &first) ==
                   Check::Ok && !first);
        // The account the ticket was issued for comes back on Ok (the session watch kicks by it), and only then.
        std::string who = "untouched";
        assert(tickets.redeem(token, "char-b", kAccount, "k1", nullptr, kT0, nullptr, nullptr, &who) == Check::WrongCharacter && who == "untouched");
        assert(tickets.redeem(token, "char-a", kAccount, "k1", nullptr, kT0, nullptr, nullptr, &who) == Check::Ok && who == std::string(kAccount));
        assert(tickets.redeem(token, "char-a", kAccount, "k2", nullptr, kT0 + std::chrono::seconds(5), nullptr, &first) ==
                   Check::Spent && !first);
        // The same key with the wrong character is still wrong, not idempotent.
        assert(tickets.redeem(token, "char-b", kAccount, "k1", nullptr, kT0) == Check::WrongCharacter);
        // A redeemed ticket lives 30 s from its redemption, the 5 s repeat above did not extend it.
        assert(tickets.redeem(token, "char-a", kAccount, "k1", nullptr, kT0 + std::chrono::seconds(29)) == Check::Ok);
        assert(tickets.redeem(token, "char-a", kAccount, "k1", nullptr, kT0 + EntryTickets::kRedeemedTtl) ==
               Check::Expired);
    }

    // ── Revocation is per character; a redeemed ticket is not revoked ──────
    {
        EntryTickets tickets;
        const auto first = tickets.issue(kAccount, "char-a", "w", kT0)->token;
        const auto other = tickets.issue(kAccount, "char-b", "w", kT0)->token;
        const auto second = tickets.issue(kAccount, "char-a", "w", kT0)->token;
        assert(first != second);
        assert(tickets.challenge(first, "char-a", kAccount, kT0) == Check::Unknown);
        assert(tickets.challenge(second, "char-a", kAccount, kT0) == Check::Ok);
        assert(tickets.challenge(other, "char-b", kAccount, kT0) == Check::Ok);
        assert(tickets.redeem(second, "char-a", kAccount, "k1", nullptr, kT0) == Check::Ok);
        const auto third = tickets.issue(kAccount, "char-a", "w", kT0)->token;
        assert(tickets.challenge(second, "char-a", kAccount, kT0) == Check::Spent);  // kept for its Ack resends
        assert(tickets.challenge(third, "char-a", kAccount, kT0) == Check::Ok);
    }

    // ── Serials count up, tokens are all different ──────────────────────────
    {
        EntryTickets tickets;
        std::set<EntryTickets::Token> seen;
        uint64_t previous = 0;
        for (int i = 0; i < 1000; ++i) {
            const auto issued = tickets.issue(kAccount, "char-" + std::to_string(i), "w", kT0);
            assert(issued && issued->serial == previous + 1);
            previous = issued->serial;
            assert(seen.insert(issued->token).second);
        }
    }

    // ── Capacity: 8192 live tickets, then issue refuses; expiry makes room, and issue purges by itself ───
    {
        EntryTickets tickets;
        for (size_t i = 0; i < EntryTickets::kCapacity; ++i)
            assert(tickets.issue(kAccount, "char-" + std::to_string(i), "w", kT0));
        assert(tickets.size() == 8192);
        assert(!tickets.issue(kAccount, "one-more", "w", kT0));
        // A re-issue for a character that holds a ticket revokes it first, so it fits.
        assert(tickets.issue(kAccount, "char-0", "w", kT0));
        assert(tickets.size() == 8192);
        // 120 s later every ticket is dead; issue drops them on its own (nobody called purge).
        assert(tickets.issue(kAccount, "one-more", "w", kT0 + EntryTickets::kIssuedTtl));
        assert(tickets.size() == 1);
    }

    // ── purge ───────────────────────────────────────────────────────────────
    {
        EntryTickets tickets;
        tickets.issue(kAccount, "a", "w", kT0);
        tickets.issue(kAccount, "b", "w", kT0 + std::chrono::seconds(60));
        tickets.purge(kT0 + std::chrono::seconds(119));
        assert(tickets.size() == 2);
        tickets.purge(kT0 + std::chrono::seconds(120));
        assert(tickets.size() == 1);
        tickets.purge(kT0 + std::chrono::seconds(180));
        assert(tickets.size() == 0);
    }

    // ── 16 threads redeem one token: exactly one Ok among different keys, all Ok for one key ────────────
    for (int round = 0; round < 50; ++round) {
        EntryTickets tickets;
        const auto token = tickets.issue(kAccount, "char-a", "w", kT0)->token;
        std::atomic<int> ok{0}, spent{0}, go{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 16; ++t)
            threads.emplace_back([&, t] {
                while (!go.load()) std::this_thread::yield();
                const auto result = tickets.redeem(token, "char-a", kAccount, "key-" + std::to_string(t), nullptr, kT0);
                (result == Check::Ok ? ok : spent)++;
            });
        go = 1;
        for (auto& thread : threads) thread.join();
        assert(ok == 1 && spent == 15);
    }
    {
        EntryTickets tickets;
        const auto token = tickets.issue(kAccount, "char-a", "w", kT0)->token;
        std::atomic<int> ok{0}, firsts{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 16; ++t)
            threads.emplace_back([&] {
                for (int i = 0; i < 100; ++i) {
                    bool first = false;
                    if (tickets.redeem(token, "char-a", kAccount, "same-key", nullptr, kT0, nullptr, &first) == Check::Ok) ++ok;
                    if (first) ++firsts;
                }
            });
        for (auto& thread : threads) thread.join();
        assert(ok == 1600 && firsts == 1);   // exactly one call opens a connection
    }

    // ── challenge() allocates nothing, for every outcome ────────────────────────
    {
        EntryTickets tickets;
        const auto token = tickets.issue(kAccount, "char-a", "world-with-a-long-name-0123456789", kT0)->token;
        const auto stranger = other_token(token);
        const std::string_view long_char = "char-a";
        g_allocations = 0;
        g_count_allocations = true;
        const Check results[] = {
            tickets.challenge(token, long_char, kAccount, kT0),
            tickets.challenge(stranger, long_char, kAccount, kT0),
            tickets.challenge(token, "char-b", kAccount, kT0),
            tickets.challenge(token, long_char, "other", kT0),
            tickets.challenge(token, long_char, kAccount, kT0 + EntryTickets::kIssuedTtl),
        };
        g_count_allocations = false;
        assert(g_allocations == 0);
        assert(results[0] == Check::Ok && results[1] == Check::Unknown && results[2] == Check::WrongCharacter &&
               results[3] == Check::WrongAccount && results[4] == Check::Expired);
    }

    // ── Ids come from the client's request: over 64 bytes is refused, 64 is not ───────────────────────
    {
        EntryTickets tickets;
        const std::string longest(EntryTickets::kMaxIdLength, 'c');
        const std::string too_long(EntryTickets::kMaxIdLength + 1, 'c');
        assert(tickets.issue(kAccount, longest, longest, kT0));
        assert(!tickets.issue(kAccount, too_long, "w", kT0));
        assert(!tickets.issue(kAccount, "c", too_long, kT0));
        assert(!tickets.issue(too_long, "c", "w", kT0));
        assert(tickets.size() == 1);  // the refusals left nothing behind
    }

    // ── The token <-> string conversion is ue5::guid_to_hex (probe P4, protocol notes: 298/298 live Initials) ─────────────
    {
        // Four little-endian uint32 printed %08x: "11223344" is the raw bytes 44 33 22 11.
        const auto parsed = aoc::net::parse_token("11223344556677889900aabbccddeeff");
        assert(parsed);
        const EntryTickets::Token expected = {0x44, 0x33, 0x22, 0x11, 0x88, 0x77, 0x66, 0x55,
                                              0xbb, 0xaa, 0x00, 0x99, 0xff, 0xee, 0xdd, 0xcc};
        assert(*parsed == expected);
        assert(aoc::net::format_token(expected) == "11223344556677889900aabbccddeeff");
        assert(aoc::net::format_token(expected) == ue5::guid_to_hex(expected.data()));
        assert(aoc::net::parse_token("11223344556677889900AABBCCDDEEFF") == expected);
        assert(!aoc::net::parse_token(""));
        assert(!aoc::net::parse_token("11223344556677889900aabbccddeef"));    // 31 digits
        assert(!aoc::net::parse_token("11223344556677889900aabbccddeeff0"));  // 33 digits
        assert(!aoc::net::parse_token("11223344556677889900aabbccddeefg"));
        EntryTickets tickets;
        for (int i = 0; i < 1000; ++i) {
            const auto token = tickets.issue(kAccount, "c" + std::to_string(i), "w", kT0)->token;
            const std::string text = aoc::net::format_token(token);
            assert(text.size() == 32);
            assert(aoc::net::parse_token(text) == token);
        }
    }

    // AUTH-02: revocation covers both pending admission and a redeemed ticket's lost-Ack retry, without
    // revoking a replacement session, another account, or a tokenless development session.
    {
        EntryTickets tickets;
        const auto permit = tickets.issuance_generation();
        const auto pending = tickets.issue("account-a", "a", "w", kT0, "old-session", permit)->token;
        const auto spent = tickets.issue("account-a", "b", "w", kT0, "old-session", permit)->token;
        const auto fresh = tickets.issue("account-a", "c", "w", kT0, "new-session", permit)->token;
        const auto other = tickets.issue("account-b", "d", "w", kT0, "other-session", permit)->token;
        const auto dev = tickets.issue(kAccount, "e", "w", kT0)->token;
        assert(tickets.redeem(spent, "b", std::nullopt, "old-key", nullptr, kT0) == Check::Ok);
        tickets.revoke_session("old-session");
        assert(tickets.challenge(pending, "a", std::nullopt, kT0) == Check::Unknown);
        assert(tickets.redeem(spent, "b", std::nullopt, "old-key", nullptr, kT0) == Check::Unknown);
        assert(tickets.challenge(fresh, "c", std::nullopt, kT0) == Check::Ok);
        tickets.revoke_account("account-a");
        assert(tickets.challenge(fresh, "c", std::nullopt, kT0) == Check::Unknown);
        assert(tickets.challenge(other, "d", std::nullopt, kT0) == Check::Ok);
        assert(tickets.challenge(dev, "e", std::nullopt, kT0) == Check::Ok);
        assert(!tickets.issue("account-a", "a", "w", kT0, "old-session", permit));
        // No persistent account ban is stored: after reinstatement a new authority check can issue normally.
        const auto after = tickets.issue("account-a", "a", "w", kT0, "third-session", tickets.issuance_generation());
        assert(after && tickets.challenge(after->token, "a", std::nullopt, kT0) == Check::Ok);
        tickets.revoke_session("");  // development has no launcher session
        assert(tickets.challenge(dev, "e", std::nullopt, kT0) == Check::Ok);
        assert(!tickets.issue("account-a", "x", "w", kT0, std::string(EntryTickets::kMaxIdLength + 1, 's')));
    }
    // A delayed positive authority read cannot create the first ticket AFTER its revocation was consumed.
    // The latches force that ordering, with no timing sleeps and no pre-existing ticket needed.
    {
        EntryTickets tickets;
        std::latch checked{1}, may_issue{1};
        std::optional<EntryTickets::Issued> result;
        std::thread play([&] {
            const auto permit = tickets.issuance_generation();  // before the authority read
            checked.count_down();                             // that read returned positive
            may_issue.wait();
            result = tickets.issue("account-a", "char", "world", kT0, "session", permit);
        });
        checked.wait();
        tickets.revoke_session("session");
        may_issue.count_down();
        play.join();
        assert(!result && tickets.size() == 0);
        const auto permit = tickets.issuance_generation();
        tickets.revoke_account("account-a");  // the nil-session ban notice also works without an existing ticket
        assert(!tickets.issue("account-a", "char", "world", kT0, "session", permit));
        // #1567: revoking another account or session must not abort an unrelated player's in-flight Play.
        const auto permit_b = tickets.issuance_generation();
        tickets.revoke_session("other-session");
        tickets.revoke_account("account-other");
        assert(tickets.issue("account-b", "char-b", "world", kT0, "session-b", permit_b));
    }

    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto xclient = read_source(root / "src/services/xclient/xclient_service.h");
    const auto begin = xclient.find("void on_play(const ics_common::MessageWrapper");
    const auto end = xclient.find("void on_play_end(", begin);
    assert(begin != std::string::npos && end != std::string::npos);
    const std::string on_play = xclient.substr(begin, end - begin);
    assert(on_play.find("entry_tickets_.issue(") != std::string::npos);
    assert(on_play.find("format_token(") != std::string::npos);
    assert(on_play.find("token='{}'") == std::string::npos);
    assert(on_play.find("ICS_STATUS_CODE_ERROR_REQUEST_FAILED") != std::string::npos);
    // The character is looked up as the CALLER's (owned()) before any ticket exists (test_xclient_persistence and test_character_ownership run it).
    assert(on_play.find("ERROR_CHARACTER_REC_NOT_FOUND") != std::string::npos);
    assert(on_play.find("ERROR_CHARACTER_REC_NOT_FOUND") < on_play.find("entry_tickets_.issue("));
    // AUTH-02: issuance must span the authority read, and redemption must share the reap's connection lock.
    // Otherwise a delayed Play/Response can recreate admission after the ban notice has already been consumed.
    const auto generation = xclient.find("entry_tickets_.issuance_generation()");
    assert(generation != std::string::npos && generation < xclient.find("!bind_caller(in, stream, caller)") &&
           generation < xclient.find("!recheck_caller(in, stream, c)"));
    assert(on_play.find("c.session_id, ticket_generation") != std::string::npos);
    const auto handshake = read_source(root / "src/net/connection/handshake_service.h");
    const auto response = handshake.find("void handle_response(");
    const auto redeem = handshake.find("tickets_.redeem(", response);
    const auto connection_lock = handshake.find("std::lock_guard<std::mutex> lk(client_mu_)", response);
    assert(connection_lock < redeem && redeem < handshake.find("clients_.open(", response));
    const auto server = read_source(root / "src/net/game_server/game_server.cpp");
    const auto reap = server.find("void GameServer::reap_idle_connections()");
    const auto invalidate = server.find("entry_tickets_.revoke_account(account)", reap);
    assert(invalidate != std::string::npos && invalidate < server.find("client.account == account", reap));
    std::cout << "test_entry_tickets: ok\n";
}
