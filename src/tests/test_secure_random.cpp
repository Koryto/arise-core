// aoc::util::secure_random is the OS CSPRNG, and the three secrets that used to come from a 32-bit-seeded
// mt19937 or random_hex (the handshake cookie secret, the Intrepid extension's random bytes, the PlayReply
// token) now come from it. Source pins keep them there; the log pins keep tokens and handshake datagrams out
// of the log.
#undef NDEBUG
#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "util/secure_random.h"

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

// The text from `name` up to the next `end_marker`, which both must exist.
std::string_view body(std::string_view source, std::string_view name, std::string_view end_marker) {
    const auto begin = source.find(name);
    assert(begin != std::string_view::npos);
    const auto end = source.find(end_marker, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

bool contains(std::string_view text, std::string_view needle) { return text.find(needle) != std::string_view::npos; }

}  // namespace

int main() {
    using aoc::util::secure_random;

    // Zero bytes asked: nothing written.
    uint8_t untouched[4] = {1, 2, 3, 4};
    secure_random(untouched, 0);
    assert(untouched[0] == 1 && untouched[3] == 4);

    // 100000 secrets of 32 bytes: none repeats, none is all zeros.
    {
        std::set<std::string> seen;
        for (int i = 0; i < 100000; ++i) {
            std::array<uint8_t, 32> secret{};
            secure_random(secret.data(), secret.size());
            assert(std::any_of(secret.begin(), secret.end(), [](uint8_t b) { return b != 0; }));
            assert(seen.insert(std::string(secret.begin(), secret.end())).second);
        }
    }

    // 1 MiB: every byte value turns up about 4096 times (sigma 64; the window is +-9 sigma, so a failure is
    // a broken source, not luck).
    {
        std::vector<uint8_t> big(1 << 20);
        secure_random(big.data(), big.size());
        std::array<size_t, 256> histogram{};
        for (const uint8_t b : big) ++histogram[b];
        for (const size_t count : histogram) assert(count > 3500 && count < 4700);
    }

    // Threads share nothing and must not repeat each other.
    {
        std::array<std::vector<std::array<uint8_t, 16>>, 8> groups;
        std::vector<std::thread> threads;
        for (auto& group : groups)
            threads.emplace_back([&group] {
                group.resize(2000);
                for (auto& token : group) secure_random(token.data(), token.size());
            });
        for (auto& thread : threads) thread.join();
        std::set<std::array<uint8_t, 16>> unique;
        for (const auto& group : groups) unique.insert(group.begin(), group.end());
        assert(unique.size() == 16000);
    }

    // Source pins.
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto handshake = read_source(root / "src/net/connection/handshake_service.h");
    assert(!contains(handshake, "mt19937"));
    assert(!contains(handshake, "BCrypt"));
    assert(contains(handshake, "aoc::util::secure_random(hmac_secret_"));
    // No handshake datagram in the log, no token in the log: Challenge and Ack carry the token at ext+54.
    assert(!contains(handshake, "cs.token"));
    assert(!contains(body(handshake, "void handle_initial(", "    /// Send an NMT message"), "hex_dump("));
    assert(!contains(body(handshake, "void handle_initial(", "    /// Send an NMT message"), "log_udp("));

    // The extension's 38 server bytes are an HMAC of the secret (so the Ack can reproduce them); nothing in it
    // draws from a generator of its own.
    const auto ext = read_source(root / "src/net/connection/ue5_handshake.cpp");
    const auto generate = body(ext, "void IntrepidExtData::generate(", "\nsize_t build(");
    assert(!contains(generate, "mt19937") && !contains(generate, "random_hex"));
    const auto server_data = body(handshake, "void make_server_data(", "    /// An Initial.");
    assert(contains(server_data, "EVP_sha512()") && contains(server_data, "hmac_secret_") && !contains(server_data, "mt19937"));

    // The PlayReply token is an EntryTickets token (net/connection/entry_tickets.cpp), from the same source.
    const auto tickets = read_source(root / "src/net/connection/entry_tickets.cpp");
    assert(contains(tickets, "secure_random") && !contains(tickets, "random_hex") && !contains(tickets, "mt19937"));

    // Log sites that used to print the token: the lobby's proxy decoder, the receive path, the relay and the run
    // loop. A CharID is fine; the token (a session credential) and a handshake datagram's bytes are not.
    const auto xclient = read_source(root / "src/services/xclient/xclient_service.h");
    assert(!contains(xclient, "game_connection_token().substr(0, 40)"));
    assert(!contains(xclient, "token='{}'"));
    const auto receive = read_source(root / "src/net/game_server/game_server_receive.cpp");
    assert(!contains(receive, "Token: {}") && !contains(receive, "pkt.token"));
    const auto server = read_source(root / "src/net/game_server/game_server.cpp");
    assert(!contains(server, "Token={}") && !contains(server, "hpkt.token"));
    assert(!contains(server, "hmac_secret_"));  // the secret that nothing read
    const auto run_loop_trace = body(server, "uint64_t seq = ++pkt_c2s_;", "if (relay) {");
    assert(contains(run_loop_trace, "is_handshake_datagram(") && contains(run_loop_trace, "!handshake_datagram"));
    const auto relay = read_source(root / "src/net/game_server/game_server_relay.inl");
    assert(contains(relay, "is_handshake_datagram(") && !contains(relay, "hpkt.token"));
    assert(!contains(read_source(root / "src/net/game_server/game_server.h"), "hmac_secret_"));
}
