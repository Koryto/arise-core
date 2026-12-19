// What stands between a stranger's datagram and the server's work (net/connection/handshake_service.h,
// net/connection/datagram_gate.h): a flood of Initials from forged sources gets no reply, opens no record and
// allocates nothing (the handshake front door; a NON-handshake datagram turned away by the gate still costs the
// connection table's std::string key, see datagram_gate.h); one address is answered at its own small rate; the server as a whole signs a bounded number
// of Challenges; a data packet from an address without a record, with the wrong custom field, or from the tunnel's
// address range is turned away before anything parses it.
#undef NDEBUG
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <string>
#include <vector>

#include "net/connection/datagram_gate.h"
#include "net/connection/handshake_service.h"
#include "net/connection/udp_tunnel.h"
#include "net/replay_data.h"
#include "platform/win_sock_compat.h"

// Counts every global allocation while armed.
static std::atomic<bool> g_armed{false};
static std::atomic<size_t> g_allocations{0};
void* operator new(size_t size) {
    if (g_armed.load(std::memory_order_relaxed)) g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {

using aoc::net::EntryTickets;
using aoc::net::HandshakeService;
using Bytes = std::vector<uint8_t>;

struct FakeHost : HandshakeService::Host {
    double now = 100.0;
    size_t sends = 0, restarts = 0, established = 0;
    std::vector<Bytes> last_sent;   // only kept when `keep` is set: a flood must not grow a vector
    bool keep = false;
    void on_connection_restarting(const std::string&) override { ++restarts; }
    void on_connection_established(const std::string&) override { ++established; }
    double elapsed_seconds() const override { return now; }
    int send(const uint8_t* data, size_t len, const sockaddr_in&) override {
        ++sends;
        if (keep) last_sent.emplace_back(data, data + len);
        return static_cast<int>(len);
    }
};

struct Rig {
    ClientTable clients;
    std::mutex mutex;
    std::unique_ptr<ReplayData> replay;
    FakeHost host;
    EntryTickets tickets;
    HandshakeService service{clients, mutex, replay, host, tickets};
};

sockaddr_in endpoint(uint32_t ip_host_order, uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip_host_order);
    a.sin_port = htons(port);
    return a;
}

// A handshake datagram of the given type with a 70-byte Initial-style extension carrying these GUIDs.
Bytes make_initial(const uint8_t char_id[16], const uint8_t token[16]) {
    uint8_t buf[256] = {};
    size_t off = 0;
    ue5::write_bits(buf, sizeof(buf), off, 0x500c7696, 32);   // the retail Initial's magic (reference trace)
    ue5::write_bits(buf, sizeof(buf), off, 0, 2);
    ue5::write_bits(buf, sizeof(buf), off, 0, 3);
    ue5::write_bits(buf, sizeof(buf), off, 1, 1);  // handshake bit
    ue5::write_bits(buf, sizeof(buf), off, 0, 1);  // restart bit
    ue5::write_bits(buf, sizeof(buf), off, 1, 8);
    ue5::write_bits(buf, sizeof(buf), off, 3, 8);
    ue5::write_bits(buf, sizeof(buf), off, ue5_hs::Initial, 8);
    ue5::write_bits(buf, sizeof(buf), off, 0, 8);
    ue5::write_bits(buf, sizeof(buf), off, 0xa42f624e, 32);
    ue5::write_bits(buf, sizeof(buf), off, 0, 16);
    ue5::write_bits(buf, sizeof(buf), off, 0, 1);
    ue5::write_bits(buf, sizeof(buf), off, 0, 64);
    for (int i = 0; i < ue5_hs::COOKIE_SIZE; ++i) ue5::write_bits(buf, sizeof(buf), off, 0, 8);
    for (uint8_t b : ue5_hs::INTREPID_MARKER) ue5::write_bits(buf, sizeof(buf), off, b, 8);
    for (int i = 0; i < 16; ++i) ue5::write_bits(buf, sizeof(buf), off, 0, 8);
    for (int i = 0; i < 16; ++i) ue5::write_bits(buf, sizeof(buf), off, char_id[i], 8);
    for (int i = 0; i < 16; ++i) ue5::write_bits(buf, sizeof(buf), off, 0, 8);
    for (int i = 0; i < 16; ++i) ue5::write_bits(buf, sizeof(buf), off, token[i], 8);
    for (int i = 0; i < 20; ++i) ue5::write_bits(buf, sizeof(buf), off, 0x5a, 8);
    const size_t len = ue5::add_termination(buf, sizeof(buf), off);
    return Bytes(buf, buf + len);
}

// A C>S data packet: outer header (handshake bit 0), packed notify header with `history` words, the custom
// field, and some payload bits.
Bytes make_data(const uint8_t field[6], int history = 1) {
    uint8_t buf[128] = {};
    size_t off = 0;
    ue5::write_bits(buf, sizeof(buf), off, 0x500c7696, 32);
    ue5::write_bits(buf, sizeof(buf), off, 0, 2);
    ue5::write_bits(buf, sizeof(buf), off, 0, 3);
    ue5::write_bits(buf, sizeof(buf), off, 0, 1);   // not a handshake
    ue5::write_bits(buf, sizeof(buf), off, (7u << 18) | (3u << 4) | static_cast<uint32_t>(history - 1), 32);
    for (int i = 0; i < history; ++i) ue5::write_bits(buf, sizeof(buf), off, 0xffffffffu, 32);
    for (int i = 0; i < 6; ++i) ue5::write_bits(buf, sizeof(buf), off, field[i], 8);
    for (int i = 0; i < 4; ++i) ue5::write_bits(buf, sizeof(buf), off, 0x33, 8);
    const size_t len = ue5::add_termination(buf, sizeof(buf), off);
    return Bytes(buf, buf + len);
}

}  // namespace

int main() {
    spdlog::set_level(spdlog::level::off);   // the log paths are rate-limited; the test is about the work

    // ── 1M Initials from 65,536 forged sources, none with a ticket: nothing out, nothing kept, nothing allocated ──
    {
        Rig rig;
        uint8_t char_id[16], token[16];
        std::memset(char_id, 0x11, 16);
        std::memset(token, 0x22, 16);
        const Bytes initial = make_initial(char_id, token);
        // One round first: whatever the process allocates once (the logger, locale) is not the handshake's.
        rig.service.handle_datagram(initial.data(), initial.size(), endpoint(0x0b000000, 40000));
        const uint64_t before = rig.service.stats().rate_limited + rig.service.stats().initial_refused;
        g_allocations = 0;
        g_armed = true;
        for (uint32_t i = 0; i < 1000000; ++i)
            rig.service.handle_datagram(initial.data(), initial.size(), endpoint(0x0b000000 + (i & 0xFFFF), 40000));
        g_armed = false;
        assert(g_allocations == 0);
        assert(rig.host.sends == 0 && rig.clients.size() == 0 && rig.host.restarts == 0 && rig.host.established == 0);
        const auto& stats = rig.service.stats();
        assert(stats.rate_limited + stats.initial_refused - before == 1000000);
        assert(stats.challenges_sent == 0 && stats.initial_refused > 0 && stats.rate_limited > 0);
    }

    // Identities: `count` characters, each with a ticket, and the Initial datagram each one's client would send.
    struct Client { Bytes initial; };
    const auto make_clients = [](Rig& rig, uint32_t count) {
        std::vector<Client> clients;
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t char_id[16] = {};
            std::memcpy(char_id, &i, 4);
            char_id[15] = 0x77;
            char hex[33];
            ue5_hs::guid_hex(char_id, hex);
            const auto issued = rig.tickets.issue(aoc::net::kLocalAccount, hex, "w");
            assert(issued);
            clients.push_back({make_initial(char_id, issued->token.data())});
        }
        return clients;
    };

    // ── One address, 1000 Initials a second (each with a valid ticket): answered at 20 + 10 a second at most ──
    {
        Rig rig;
        const auto clients = make_clients(rig, 1000);
        const auto from = endpoint(0x0a000001, 52725);
        for (int i = 0; i < 1000; ++i) {
            rig.host.now = 100.0 + i / 1000.0;
            rig.service.handle_datagram(clients[i].initial.data(), clients[i].initial.size(), from);
        }
        assert(rig.host.sends >= 20 && rig.host.sends <= 30);
        assert(rig.service.stats().challenges_sent == rig.host.sends && rig.clients.size() == 0);
        assert(rig.service.stats().rate_limited == 1000 - rig.host.sends);
        // A quiet five seconds later its bucket is full again, and another address was never affected.
        const size_t before = rig.host.sends;
        rig.host.now = 105.0;
        rig.service.handle_datagram(clients[0].initial.data(), clients[0].initial.size(), from);
        assert(rig.host.sends == before + 1);
        rig.service.handle_datagram(clients[1].initial.data(), clients[1].initial.size(), endpoint(0x0a000002, 52725));
        assert(rig.host.sends == before + 2);
    }

    // ── One ticket from 100,000 forged sources: only its own allowance (6) is answered, not the server's budget ──
    {
        Rig rig;
        const auto clients = make_clients(rig, 1);
        for (uint32_t i = 0; i < 100000; ++i)
            rig.service.handle_datagram(clients[0].initial.data(), clients[0].initial.size(), endpoint(0x0c000000 + i, 40000));
        assert(rig.host.sends >= EntryTickets::kChallengeBurst && rig.host.sends <= EntryTickets::kChallengeBurst + 1);
        // Every other datagram was turned away by the per-source limiter (4096 buckets for 100,000 sources) or by
        // the ticket's allowance.
        assert(rig.service.stats().ticket_throttled + rig.service.stats().rate_limited == 100000 - rig.host.sends);
        assert(rig.service.stats().ticket_throttled > 0);
        assert(rig.service.stats().challenge_budget == 0 && rig.clients.size() == 0);
    }

    // ── The server as a whole signs at most 2000 Challenges a second, from however many tickets ─────────
    {
        Rig rig;
        const auto clients = make_clients(rig, 6000);
        for (uint32_t i = 0; i < 3000; ++i)
            rig.service.handle_datagram(clients[i].initial.data(), clients[i].initial.size(), endpoint(0x0d000000 + i, 40000));
        assert(rig.host.sends == 2000 && rig.service.stats().challenge_budget == 1000);
        rig.host.now = 101.0;   // a second later the budget is back
        for (uint32_t i = 3000; i < 6000; ++i)
            rig.service.handle_datagram(clients[i].initial.data(), clients[i].initial.size(), endpoint(0x0d000000 + i, 40000));
        assert(rig.host.sends == 4000 && rig.clients.size() == 0);
    }

    // ── Other handshake datagrams ───────────────────────────────────────────
    {
        Rig rig;
        const auto from = endpoint(0x0a000001, 52725);
        uint8_t short_one[12] = {0x96, 0x76, 0x0c, 0x50, 0x20, 0, 0, 0, 0, 0, 0, 1};   // handshake bit set, nothing after
        rig.service.handle_datagram(short_one, sizeof(short_one), from);
        assert(rig.service.stats().malformed == 1);
        // A Challenge from a client is not something this server answers.
        Bytes challenge = make_initial(short_one, short_one);
        // patch the packet type (bits 55-62) to Challenge
        for (int bit = 0; bit < 8; ++bit) {
            const size_t at = 55 + bit;
            const uint8_t value = (ue5_hs::Challenge >> bit) & 1;
            challenge[at / 8] = static_cast<uint8_t>((challenge[at / 8] & ~(1 << (at % 8))) | (value << (at % 8)));
        }
        rig.service.handle_datagram(challenge.data(), challenge.size(), from);
        assert(rig.service.stats().unexpected_type == 1 && rig.host.sends == 0);
    }

    // ── The gate before the game's parsing ──────────────────────────────────
    {
        ClientTable clients;
        std::mutex mutex;
        aoc::net::DatagramGateStats stats;
        const auto from = endpoint(0x0a000001, 52725);
        const std::string key = "10.0.0.1:52725";
        const uint8_t field[6] = {0x9a, 0x23, 0x04, 0xf1, 0xe0, 0x07};
        uint8_t wrong[6];
        std::memcpy(wrong, field, 6);
        wrong[5] ^= 0x80;
        const auto admit = [&](const Bytes& d, const std::string& k) {
            return aoc::net::admit_game_datagram(clients, mutex, k, d.data(), d.size(), stats);
        };

        // No record: nothing is parsed.
        assert(admit(make_data(field), key) == aoc::net::Admit::UnknownSource);
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& cs = clients.open(key);
            std::memcpy(cs.custom_field, field, 6);
            cs.custom_field_captured = true;
        }
        assert(admit(make_data(field), key) == aoc::net::Admit::Ok);
        assert(admit(make_data(field, 3), key) == aoc::net::Admit::Ok);     // more history words before the field
        assert(admit(make_data(wrong), key) == aoc::net::Admit::WrongCustomField);
        assert(admit(make_data(wrong, 3), key) == aoc::net::Admit::WrongCustomField);
        assert(admit(make_data(field), "10.0.0.1:52726") == aoc::net::Admit::UnknownSource);
        // Too short to hold a field at all, and too short to be a packet.
        Bytes cut = make_data(field);
        cut.resize(12);
        assert(admit(cut, key) == aoc::net::Admit::WrongCustomField);
        assert(admit(Bytes(5, 0x96), key) == aoc::net::Admit::Short);
        assert(stats.unknown_source == 2 && stats.wrong_custom_field == 3 && stats.short_datagram == 1);

        // The gate has no opinion on the source range: a tunnelled client's datagrams arrive here under a virtual
        // 240.0.x.y key (MR-7), and are admitted like any other. Only the plaintext socket refuses that range.
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& cs = clients.open("240.0.0.1:1");
            std::memcpy(cs.custom_field, field, 6);
            cs.custom_field_captured = true;
        }
        assert(admit(make_data(field), "240.0.0.1:1") == aoc::net::Admit::Ok);

        // One rule with the tunnel's own table.
        for (uint32_t ip : {0xf0000000u, 0xf0000001u, 0xf0ff0102u, 0xffffffffu, 0xefffffffu, 0x7f000001u, 0x0a000001u, 0u}) {
            const auto a = endpoint(ip, 80);
            assert(aoc::net::from_tunnel_range(a) == aoc::net::UdpTunnels::is_virtual(a));
        }
        // A record whose custom field is all zero admits a datagram carrying six zero bytes: the compare is
        // unconditional. Only bot records (test_player.h) are opened without a field; HandshakeService always
        // sets one.
        {
            std::lock_guard<std::mutex> lock(mutex);
            clients.open("10.0.0.9:1");
        }
        assert(admit(make_data(wrong), "10.0.0.9:1") == aoc::net::Admit::WrongCustomField);
        const uint8_t zeros[6] = {};
        assert(admit(make_data(zeros), "10.0.0.9:1") == aoc::net::Admit::Ok);
    }

    // The server's receive path goes through all of it, in this order: the tunnel range, the handshake front door,
    // the gate, and only then the game's parsing.
    {
        std::ifstream input(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/game_server_receive.cpp", std::ios::binary);
        assert(input);
        std::ostringstream contents;
        contents << input.rdbuf();
        const std::string source = contents.str();
        const auto begin = source.find("void GameServer::handle_packet(");
        const auto end = source.find("void GameServer::handle_game_data(", begin);
        assert(begin != std::string::npos && end != std::string::npos);
        const std::string body = source.substr(begin, end - begin);
        const auto at = [&](const char* needle) { const auto p = body.find(needle); assert(p != std::string::npos); return p; };
        assert(body.find("from_tunnel_range(") == std::string::npos);   // a tunnelled client comes through here too
        assert(at("is_handshake_datagram(") < at("handshake_.handle_datagram("));
        assert(at("handshake_.handle_datagram(") < at("admit_game_datagram("));
        assert(at("admit_game_datagram(") < at("handle_game_data("));
        assert(body.find("ue5_hs::parse(") == std::string::npos);   // nothing parses before the gate has spoken

        // The 240/4 refusal is the plaintext socket's: run_loop's emulation branch, before handle_packet. And the
        // loop formats nothing per datagram unless a line is going to be written.
        std::ifstream server_in(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/game_server.cpp", std::ios::binary);
        assert(server_in);
        std::ostringstream server_contents;
        server_contents << server_in.rdbuf();
        const std::string server = server_contents.str();
        const auto loop_begin = server.find("void GameServer::run_loop()");
        const auto loop_end = server.find("Client loop ended", loop_begin);
        assert(loop_begin != std::string::npos && loop_end != std::string::npos);
        const std::string loop = server.substr(loop_begin, loop_end - loop_begin);
        const auto emulation = loop.find("EMULATION MODE");
        assert(emulation != std::string::npos);
        const auto refusal = loop.find("from_tunnel_range(", emulation);
        assert(refusal != std::string::npos && refusal < loop.find("handle_packet(", emulation));
        const auto guard = loop.find("if (tracing || proxying)");
        assert(guard != std::string::npos);
        // Invariant: no per-datagram string is formatted unless a log line will be written. Before the tracing guard the
        // only allowed addr_key( is one inside a rate-limited log_this_one( statement (the tunnel's plaintext refusal logs
        // the first 20, then every 1000th): the nearest preceding `if (` must be that one, with no statement end between.
        for (auto at_key = loop.find("addr_key("); at_key != std::string::npos && at_key < guard; at_key = loop.find("addr_key(", at_key + 1)) {
            const auto stmt = loop.rfind("if (", at_key);
            assert(stmt != std::string::npos);
            assert(loop.compare(stmt, 26, "if (aoc::net::log_this_one") == 0);
            const std::string between = loop.substr(stmt, at_key - stmt);
            assert(between.find(';') == std::string::npos);
        }
        const auto first_key_in_guard = loop.find("addr_key(", guard);
        assert(first_key_in_guard != std::string::npos && first_key_in_guard - guard < 200);   // the guard's first statement
        assert(loop.find("spdlog::should_log(spdlog::level::trace)") != std::string::npos);
        // The three terms that keep a dropped datagram (ciphertext, a refused plaintext one) out of every dump.
        assert(loop.find("const bool handshake_datagram = delivered && ue5_hs::is_handshake_datagram(") != std::string::npos);
        assert(loop.find("const bool tracing = delivered && spdlog::should_log(spdlog::level::trace)") != std::string::npos);
        assert(loop.find("const bool proxying = delivered && !handshake_datagram && ProxyLogger::instance().enabled()") != std::string::npos);
        // reap_idle_connections: a tunnel the table expired takes its connection record with it, before the idle reap.
        const auto reap_begin = server.find("void GameServer::reap_idle_connections()");
        assert(reap_begin != std::string::npos);
        const auto expire_call = server.find("tunnels_->expire(now, &expired_tunnels)", reap_begin);
        const auto expire_loop = server.find("for (const auto& virt : expired_tunnels)", reap_begin);
        assert(expire_call != std::string::npos && expire_loop != std::string::npos && expire_call < expire_loop);
        assert(server.find("forget_connection_locked(key, true)", expire_loop) - expire_loop < 600);
    }

    // Wave 1 of docs/anticheat.md, "Transport": the checks sit where the data they bound is still unread.
    {
        const auto read = [](const char* relative) {
            std::ifstream input(std::filesystem::path(AOC_REPO_ROOT) / relative, std::ios::binary);
            assert(input);
            std::ostringstream contents;
            contents << input.rdbuf();
            return contents.str();
        };
        // An oversize datagram is reported after the gate has admitted it and before the game parses it; it is dropped only
        // when the tuning says so, and only in native mode.
        const std::string receive = read("src/net/game_server/game_server_receive.cpp");
        const auto packet = receive.find("void GameServer::handle_packet(");
        const auto admitted = receive.find("admit_game_datagram(", packet);
        const auto oversize = receive.find("config_.native_mode && len > anticheat_tuning_.transport.max_datagram_bytes", packet);
        const auto parse = receive.find("handle_game_data(data, len, client_addr, key);", packet);
        assert(admitted != std::string::npos && oversize != std::string::npos && parse != std::string::npos);
        assert(admitted < oversize && oversize < parse);
        assert(receive.find("if (anticheat_tuning_.transport.drop_oversize) return;", oversize) < parse);
        // dispatch_client_rpcs takes a token for every block before reading it. Without `--restore-equipment` it returns
        // before the loop on every channel but the pawn's, whose respawn calls always get through (t_c1460b24).
        const std::string server = read("src/net/game_server/game_server.cpp");
        const auto dispatch = server.find("void GameServer::dispatch_client_rpcs(");
        const auto replay_return = server.find("if (respawn_only && channel != kPawnChannel) return;", dispatch);
        const auto take = server.find("cs.anticheat.rpc.take(", dispatch);
        const auto first_read = server.find("const bool has_rep_layout", dispatch);
        assert(dispatch != std::string::npos && replay_return < take && take < first_read);
        // Ordinary chat spends its budget after decode/sender checks and before routing; GLOBAL has its own.
        // Only the server's seated GM snapshot exempts chat and commands, never the client's subject_name.
        const std::string console = read("src/net/game_server/game_server_console.cpp");
        const auto sender = console.find("const auto sender = character_states_.snapshot(client_key);");
        const auto decoded = console.find("ChatMessageCodec::decode(");
        const auto no_sender = console.find("if (message.subject_name.empty()) return;");
        const auto player_budget = console.find("if (!sender || !sender->identity.game_master) {", no_sender);
        const auto chat_take = console.find("cs.anticheat.chat.take(", no_sender);
        const auto global_take = console.find("cs.anticheat.global_chat.take(", no_sender);
        const auto delivered = console.find("deliver_player_chat(cs, client_key, message, false)", no_sender);
        assert(sender != std::string::npos && decoded != std::string::npos && no_sender != std::string::npos &&
               player_budget != std::string::npos && chat_take != std::string::npos &&
               global_take != std::string::npos && delivered != std::string::npos);
        assert(sender < decoded && decoded < no_sender && no_sender < player_budget &&
               player_budget < chat_take && player_budget < global_take &&
               chat_take < delivered && global_take < delivered);
        // The shared web helper checks the seated speaker too: GM chat skips cooldowns, others still spend
        // both budgets before routing. Native sends pass false because their gate ran above. Missing anchors fail.
        const std::string chat_runtime = read("src/features/gm_tools/net/gm_chat_runtime.inl");
        const auto speaker = chat_runtime.find("const auto speaker = character_states_.snapshot(client_key);");
        const auto check_budget = chat_runtime.find("if (check_budget && (!speaker || !speaker->identity.game_master)) {");
        const auto staff_chat_take = chat_runtime.find("cs.anticheat.chat.take(", check_budget);
        const auto staff_global_take = chat_runtime.find("cs.anticheat.global_chat.take(", check_budget);
        const auto routed = chat_runtime.find("aoc::net::route_chat(", check_budget);
        assert(speaker != std::string::npos && check_budget != std::string::npos && staff_chat_take != std::string::npos &&
               staff_global_take != std::string::npos && routed != std::string::npos);
        assert(speaker < check_budget && check_budget < staff_chat_take && check_budget < staff_global_take &&
               staff_chat_take < routed && staff_global_take < routed);
        assert(console.find("escape_log_text(message.quote") != std::string::npos);
    }

    std::cout << "test_handshake_flood: ok\n";
    return 0;
}
