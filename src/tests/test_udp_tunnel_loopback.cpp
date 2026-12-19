// The game socket and the UDP tunnel (net/connection/tunnel_io.h, net/connection/udp_tunnel.h) over real UDP
// sockets on 127.0.0.1: a UE Initial -> Challenge -> Response -> Ack through the tunnel with the launcher's keys,
// the connection record keyed by the virtual address; an outer rebind in mid-session; replay, a flipped bit and an
// unknown conn_id answered with nothing; require mode refusing plaintext; idle expiry; a tunnel of another account
// against a ticket (PLAN 2.5, secure-connections/PLAN.md, MR-7). GameServer is not linked: `Server` below is the
// receive loop's classify/handshake/send steps in a dozen lines, using the same classify_ingress and
// send_datagram the real loop does.
#undef NDEBUG
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "features/metrics/data/server_metrics.h"
#include "net/connection/handshake_service.h"
#include "net/connection/tunnel_io.h"
#include "net/connection/udp_tunnel.h"
#include "net/replay_data.h"
#include "platform/win_sock_compat.h"

namespace {

using aoc::net::EntryTickets;
using aoc::net::HandshakeService;
using aoc::net::Ingress;
using aoc::net::UdpTunnels;
namespace tunnel = aoc::net::udp_tunnel;
using Bytes = std::vector<uint8_t>;

#ifdef _WIN32
using sock_len = int;
#else
using sock_len = socklen_t;
#endif

uint64_t get(const std::atomic<uint64_t>& counter) { return counter.load(); }

// A loopback UDP socket, bound to an ephemeral port.
struct Socket {
    SOCKET fd;
    sockaddr_in addr{};
    Socket() {
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        assert(fd != INVALID_SOCKET);
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        assert(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        sock_len length = sizeof(addr);
        assert(::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &length) == 0);
    }
    Socket(const Socket&) = delete;
    ~Socket() { ::closesocket(fd); }
    // One datagram, or an empty optional after `ms` without one.
    std::optional<Bytes> receive(int ms = 500) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        timeval timeout{ms / 1000, (ms % 1000) * 1000};
        if (::select(static_cast<int>(fd) + 1, &set, nullptr, nullptr, &timeout) <= 0) return std::nullopt;
        uint8_t buf[2048];
        sockaddr_in from{};
        sock_len length = sizeof(from);
        const int n = static_cast<int>(::recvfrom(fd, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                                                  reinterpret_cast<sockaddr*>(&from), &length));
        if (n < 0) return std::nullopt;
        last_from = from;
        return Bytes(buf, buf + n);
    }
    void send_to(const sockaddr_in& to, const Bytes& datagram) {
        assert(::sendto(fd, reinterpret_cast<const char*>(datagram.data()), static_cast<int>(datagram.size()), 0,
                        reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == static_cast<int>(datagram.size()));
    }
    sockaddr_in last_from{};
};

// The launcher's side of one tunnel (the same keys from the same secret): seals c2s, opens s2c.
struct Launcher {
    uint64_t conn_id;
    tunnel::Keys keys;
    uint64_t counter = 0;
    explicit Launcher(const UdpTunnels::Opened& opened)
        : conn_id(opened.conn_id), keys(tunnel::derive_keys(opened.secret.data(), opened.conn_id)) {}
    Bytes seal(const Bytes& payload) {
        Bytes buf(tunnel::kOverhead + payload.size());
        std::copy(payload.begin(), payload.end(), buf.begin() + tunnel::kHeaderSize);
        assert(tunnel::seal_packet(buf.data(), payload.size(), keys.c2s, conn_id, ++counter) == buf.size());
        return buf;
    }
    std::optional<Bytes> open_s2c(Bytes datagram) {
        uint64_t id = 0, c = 0;
        if (!tunnel::parse_header(datagram.data(), datagram.size(), id, c) || id != conn_id) return std::nullopt;
        const long n = tunnel::open_packet(datagram.data(), datagram.size(), keys.s2c, c);
        if (n < 0) return std::nullopt;
        return Bytes(datagram.begin() + tunnel::kHeaderSize, datagram.begin() + tunnel::kHeaderSize + n);
    }
};

// The game server's receive and send steps around the real HandshakeService.
struct Server : HandshakeService::Host {
    Socket sock;
    UdpTunnels tunnels;
    bool require = false;
    ClientTable clients;
    std::mutex mutex;
    std::unique_ptr<ReplayData> replay;
    EntryTickets tickets;
    HandshakeService service{clients, mutex, replay, *this, tickets};
    std::vector<Bytes> inner;   // non-handshake datagrams that got through
    std::vector<std::string> restarting, established;
    Ingress::Kind last_kind = Ingress::Kind::Dropped;
    sockaddr_in last_addr{};

    void on_connection_restarting(const std::string& key) override { restarting.push_back(key); }
    void on_connection_established(const std::string& key) override { established.push_back(key); }
    double elapsed_seconds() const override { return 100.0; }
    int send(const uint8_t* data, size_t len, const sockaddr_in& to) override {
        return aoc::net::send_datagram(&tunnels, sock.fd, data, len, to);
    }
    // A plaintext sender makes no account claim; a tunnel's is its own.
    std::optional<std::string> account_of(const sockaddr_in& a) override {
        return aoc::net::account_for_address(&tunnels, a);
    }

    // Receives and handles one datagram; false if none came.
    bool pump(int ms = 500) {
        const auto datagram = sock.receive(ms);
        if (!datagram) return false;
        Bytes buf = *datagram;
        const Ingress in = aoc::net::classify_ingress(&tunnels, require, buf.data(), buf.size(), sock.last_from);
        last_kind = in.kind;
        last_addr = in.addr;
        if (in.kind == Ingress::Kind::Dropped) return true;
        if (ue5_hs::is_handshake_datagram(in.data, in.len)) service.handle_datagram(in.data, in.len, in.addr);
        else inner.emplace_back(in.data, in.data + in.len);
        return true;
    }
    size_t records() { std::lock_guard<std::mutex> lock(mutex); return clients.size(); }
    ClientState* record(const sockaddr_in& a) {
        char buf[24];
        return clients.find(std::string(buf, aoc::net::format_endpoint(a, buf)));
    }
};

UdpTunnels::Opened open_tunnel(Server& server, std::string_view account) {
    const auto opened = server.tunnels.open(account);
    assert(opened);
    return *opened;
}

// One tunnel's client: the launcher's keys, the virtual address the game sees it as, and its outer socket.
struct Client {
    Launcher launcher;
    sockaddr_in virt;
    std::unique_ptr<Socket> outer = std::make_unique<Socket>();
    Client(Server& server, std::string_view account) : Client(open_tunnel(server, account)) {}
    // What the server answers to one sealed datagram, decrypted; empty if it answers nothing.
    std::optional<Bytes> ask(Server& server, const Bytes& inner_datagram) {
        outer->send_to(server.sock.addr, launcher.seal(inner_datagram));
        assert(server.pump());
        return answer();
    }
    std::optional<Bytes> answer(int ms = 150) {
        const auto datagram = outer->receive(ms);
        return datagram ? launcher.open_s2c(*datagram) : std::nullopt;
    }
private:
    explicit Client(const UdpTunnels::Opened& opened) : launcher(opened), virt(opened.virtual_addr) {}
};

// A handshake datagram of the given type with a 70-byte Initial-style extension carrying these GUIDs (the same
// layout test_handshake_flood builds; the header values are the retail Initial's, reference trace packet 1387).
Bytes make_initial(const uint8_t char_id[16], const uint8_t token[16]) {
    uint8_t buf[256] = {};
    size_t off = 0;
    ue5::write_bits(buf, sizeof(buf), off, 0x500c7696, 32);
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

// What a client makes of a Challenge: the Response, with its timestamp, cookie and extension echoed
// (the same as test_handshake_tickets).
Bytes make_response(const Bytes& challenge) {
    ue5_hs::HandshakePacket c;
    assert(ue5_hs::parse(challenge.data(), challenge.size(), c, false) && c.packet_type == ue5_hs::Challenge);
    ue5_hs::IntrepidExtData ext;
    assert(ue5_hs::parse_echoed_ext(challenge.data(), challenge.size(), ext.data));
    ext.present = true;
    uint8_t buf[512];
    const size_t len = ue5_hs::build(buf, sizeof(buf), c, ue5_hs::Response, 2, c.secret_id, c.timestamp, c.cookie, &ext, 11);
    return Bytes(buf, buf + len);
}

ue5_hs::HandshakePacket parsed(const Bytes& datagram) {
    ue5_hs::HandshakePacket pkt;
    assert(ue5_hs::parse(datagram.data(), datagram.size(), pkt, false));
    return pkt;
}

const char kChar[] = "00112233445566778899aabbccddeeff";

struct Ticket {
    uint8_t char_id[16], token[16];
};
Ticket issue(Server& server, std::string_view account = aoc::net::kLocalAccount) {
    Ticket t{};
    std::memcpy(t.char_id, aoc::net::parse_token(kChar)->data(), 16);
    const auto issued = server.tickets.issue(account, kChar, "world");
    assert(issued);
    std::memcpy(t.token, issued->token.data(), 16);
    return t;
}

bool same_through_ext(const Bytes& a, const Bytes& b) {   // an Ack resent: identical but for the random padding
    return a.size() == b.size() && std::equal(a.begin(), a.begin() + 43 + 94, b.begin());
}

}  // namespace

int main() {
    // Winsock must be started before the first socket (on Linux the compat header makes this a no-op); without it
    // socket() fails on the Windows runner and the Socket helper's assert aborts the test.
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    spdlog::set_level(spdlog::level::off);
    using Kind = Ingress::Kind;

    // ── (a) Initial -> Challenge -> Response -> Ack through the tunnel; the record is keyed by the virtual address
    {
        Server s;
        Client c(s, aoc::net::kLocalAccount);
        const Ticket t = issue(s);
        const auto challenge = c.ask(s, make_initial(t.char_id, t.token));
        assert(challenge && parsed(*challenge).packet_type == ue5_hs::Challenge);
        assert(s.last_kind == Kind::Tunnel && std::memcmp(&s.last_addr.sin_addr, &c.virt.sin_addr, 4) == 0 &&
               s.last_addr.sin_port == c.virt.sin_port);   // the game saw the virtual address, never 127.0.0.1
        assert(s.records() == 0);
        const auto ack = c.ask(s, make_response(*challenge));
        assert(ack && parsed(*ack).packet_type == ue5_hs::Ack);
        assert(s.records() == 1 && s.established.size() == 1 && s.restarting.size() == 1);
        const ClientState* record = s.record(c.virt);
        assert(record && record->char_id == kChar && record->phase == ClientState::HANDSHAKE_COMPLETE);
        assert(s.record(c.outer->addr) == nullptr);   // nothing is keyed by the real source
        assert(get(s.tunnels.stats().bad_tag) == 0 && get(s.tunnels.stats().replayed) == 0);
    }

    // ── (b) The outer socket is closed and another opened: the key, the counters and the session carry on ───────
    {
        Server s;
        Client c(s, aoc::net::kLocalAccount);
        const Ticket t = issue(s);
        const auto challenge = c.ask(s, make_initial(t.char_id, t.token));
        const Bytes response = make_response(*challenge);
        const auto ack = c.ask(s, response);
        assert(challenge && ack && s.records() == 1);
        const uint16_t old_port = c.outer->addr.sin_port;
        c.outer = std::make_unique<Socket>();   // the old one is closed here; a NAT rebind looks the same
        assert(c.outer->addr.sin_port != old_port || old_port == 0);
        // The next counter keeps working and the Response repeated from the new port is answered there, the same
        // Ack, with nothing restarted (a new connection would restart; this is the same one).
        const auto again = c.ask(s, response);
        assert(again && same_through_ext(*ack, *again));
        assert(s.restarting.size() == 1 && s.established.size() == 1 && s.records() == 1);
        assert(s.service.stats().acks_resent == 1);
        // An ordinary datagram in, an ordinary one out, by the same virtual address.
        const Bytes ping = {0x96, 1, 2, 3, 4, 5, 6, 7};
        assert(!c.ask(s, ping));
        assert(s.inner.size() == 1 && s.inner[0] == ping && std::memcmp(&s.last_addr.sin_addr, &c.virt.sin_addr, 4) == 0);
        const uint8_t pong[] = {0x96, 9, 8, 7, 6, 5, 4, 3};
        assert(s.send(pong, sizeof(pong), c.virt) == static_cast<int>(sizeof(pong)));
        const auto reply = c.answer();
        assert(reply && *reply == Bytes(pong, pong + sizeof(pong)));
        assert(get(s.tunnels.stats().bad_tag) == 0 && get(s.tunnels.stats().replayed) == 0 &&
               get(s.tunnels.stats().unknown_conn) == 0);
    }

    // ── (c) A replay, a flipped bit and an unknown conn_id: no reply, and the matching counter ────────────────
    {
        Server s;
        Client c(s, aoc::net::kLocalAccount);
        const Ticket t = issue(s);
        const Bytes initial = make_initial(t.char_id, t.token);
        const Bytes sealed = c.launcher.seal(initial);
        c.outer->send_to(s.sock.addr, sealed);
        assert(s.pump() && c.answer());   // the first copy is answered: a Challenge
        assert(s.service.stats().challenges_sent == 1);

        c.outer->send_to(s.sock.addr, sealed);   // the same datagram again
        assert(s.pump() && s.last_kind == Kind::Dropped && !c.answer());
        assert(get(s.tunnels.stats().replayed) == 1);

        Bytes flipped = c.launcher.seal(initial);   // a fresh counter, one ciphertext bit changed
        flipped[tunnel::kHeaderSize + 5] ^= 0x01;
        c.outer->send_to(s.sock.addr, flipped);
        assert(s.pump() && s.last_kind == Kind::Dropped && !c.answer());
        assert(get(s.tunnels.stats().bad_tag) == 1);

        Bytes stranger = c.launcher.seal(initial);   // authentic bytes, but a conn_id nobody has
        stranger[1] ^= 0xFF;
        c.outer->send_to(s.sock.addr, stranger);
        assert(s.pump() && s.last_kind == Kind::Dropped && !c.answer());
        assert(get(s.tunnels.stats().unknown_conn) == 1);

        assert(s.service.stats().challenges_sent == 1 && s.records() == 0);   // nothing reached the handshake
    }

    // ── (d) require refuses a plaintext Initial; allow answers it ─────────────────────────────────────────
    {
        Server s;
        const Ticket t = issue(s);
        Socket plain;
        s.require = true;
        plain.send_to(s.sock.addr, make_initial(t.char_id, t.token));
        assert(s.pump() && s.last_kind == Kind::Dropped && !plain.receive(150));
        assert(get(s.tunnels.stats().plaintext_refused) == 1 && s.service.stats().challenges_sent == 0);
        s.require = false;
        plain.send_to(s.sock.addr, make_initial(t.char_id, t.token));
        assert(s.pump() && s.last_kind == Kind::Plaintext);
        const auto challenge = plain.receive();
        assert(challenge && parsed(*challenge).packet_type == ue5_hs::Challenge);
        assert(get(s.tunnels.stats().plaintext_refused) == 1);
        // require does not touch the tunnel's own datagrams.
        s.require = true;
        Client c(s, aoc::net::kLocalAccount);
        const Ticket t2 = issue(s);
        assert(c.ask(s, make_initial(t2.char_id, t2.token)));
        assert(s.last_kind == Kind::Tunnel && get(s.tunnels.stats().plaintext_refused) == 1);
    }

    // ── (e) Idle expiry: the address is reported, a later send counts a stale send and goes nowhere ──────────────
    {
        Server s;
        Client c(s, aoc::net::kLocalAccount);
        const Ticket t = issue(s);
        assert(c.ask(s, make_initial(t.char_id, t.token)));
        std::vector<sockaddr_in> expired;
        assert(s.tunnels.expire(UdpTunnels::Clock::now() + UdpTunnels::kDefaultIdleTimeout + std::chrono::seconds(1), &expired) == 1);
        assert(expired.size() == 1 && std::memcmp(&expired[0].sin_addr, &c.virt.sin_addr, 4) == 0 &&
               expired[0].sin_port == c.virt.sin_port);
        assert(s.tunnels.open_count() == 0 && !s.tunnels.account_of(c.virt));
        const uint64_t stale = get(s.tunnels.stats().stale_send);
        const uint8_t data[] = {0x96, 1, 2, 3};
        assert(s.send(data, sizeof(data), c.virt) == static_cast<int>(sizeof(data)));   // reported as sent
        assert(get(s.tunnels.stats().stale_send) == stale + 1 && !c.outer->receive(150));
        assert(!c.ask(s, make_initial(t.char_id, t.token)) && get(s.tunnels.stats().unknown_conn) == 1);
        assert(s.service.stats().challenges_sent == 1);   // the second Initial was not consumed by anything
    }

    // ── (f) A tunnel of account B against a ticket of account A: WrongAccount; the ticket is not spent ───────────
    {
        Server s;
        const Ticket t = issue(s, "account-a");
        Client b(s, "account-b");
        assert(!b.ask(s, make_initial(t.char_id, t.token)));
        assert(s.service.stats().initial_refused == 1 && s.records() == 0 &&
               s.service.stats().initial_by_verdict[static_cast<size_t>(EntryTickets::Check::WrongAccount)] == 1);
        Client a(s, "account-a");
        const auto challenge = a.ask(s, make_initial(t.char_id, t.token));
        assert(challenge && parsed(*challenge).packet_type == ue5_hs::Challenge);
        assert(a.ask(s, make_response(*challenge)) && s.records() == 1 && s.record(a.virt) != nullptr);
        assert(s.record(b.virt) == nullptr);
    }

    // ── (g) account_for_address: a plaintext address is local; a stale virtual address matches no ticket ───────────
    {
        Server s;
        Client c(s, "account-a");
        assert(s.account_of(c.virt) == "account-a");
        assert(!s.account_of(c.outer->addr).has_value());
        assert(!aoc::net::account_for_address(nullptr, c.virt).has_value());   // no table: nothing is virtual
        // The tunnel expires; its virtual address is now stale. A local ticket presented from it is WrongAccount
        // (the empty account), not accepted as "local"; the same ticket from a plaintext address is answered.
        assert(s.tunnels.expire(UdpTunnels::Clock::now() + UdpTunnels::kDefaultIdleTimeout + std::chrono::seconds(1)) == 1);
        assert(s.account_of(c.virt) == std::string());
        const Ticket t = issue(s);   // account "local"
        const Bytes stale_initial = make_initial(t.char_id, t.token);
        s.service.handle_datagram(stale_initial.data(), stale_initial.size(), c.virt);
        assert(s.service.stats().initial_refused == 1 && s.service.stats().challenges_sent == 0 &&
               s.service.stats().initial_by_verdict[static_cast<size_t>(EntryTickets::Check::WrongAccount)] == 1);
        const Bytes initial = make_initial(t.char_id, t.token);
        s.service.handle_datagram(initial.data(), initial.size(), c.outer->addr);
        assert(s.service.stats().challenges_sent == 1);
    }

    // ── (h) A real account's ticket (32 hex digits, what XClient issues): from a plaintext address it passes, from
    //        another account's tunnel or a stale virtual address it is WrongAccount; the dev ticket passes both ways ───
    {
        const std::string real = "0123456789abcdef0123456789abcdef";
        const auto wrong_account = [](Server& s) -> uint64_t {
            return s.service.stats().initial_by_verdict[static_cast<size_t>(EntryTickets::Check::WrongAccount)];
        };
        Server s;
        Client own(s, real);
        Client other(s, "fedcba9876543210fedcba9876543210");
        const Ticket t = issue(s, real);
        const Bytes initial = make_initial(t.char_id, t.token);
        assert(!other.ask(s, initial) && wrong_account(s) == 1 && s.service.stats().challenges_sent == 0);
        s.service.handle_datagram(initial.data(), initial.size(), own.outer->addr);   // plaintext: no claim
        assert(s.service.stats().challenges_sent == 1 && wrong_account(s) == 1);
        assert(own.outer->receive(150));   // the plaintext Challenge, so the next answer is the tunnel's
        const auto via_tunnel = own.ask(s, initial);                                   // its own tunnel
        assert(via_tunnel && parsed(*via_tunnel).packet_type == ue5_hs::Challenge);
        // A different character's Initial with this ticket is WrongCharacter from either kind of source.
        const char kOtherChar[] = "ffeeddccbbaa99887766554433221100";
        Ticket swapped = t;
        std::memcpy(swapped.char_id, aoc::net::parse_token(kOtherChar)->data(), 16);
        const Bytes wrong_char = make_initial(swapped.char_id, swapped.token);
        s.service.handle_datagram(wrong_char.data(), wrong_char.size(), own.outer->addr);
        assert(!own.ask(s, wrong_char));
        assert(s.service.stats().initial_by_verdict[static_cast<size_t>(EntryTickets::Check::WrongCharacter)] == 2);
        // No live tunnel behind the virtual address: WrongAccount, as before.
        assert(s.tunnels.expire(UdpTunnels::Clock::now() + UdpTunnels::kDefaultIdleTimeout + std::chrono::seconds(1)) == 2);
        s.service.handle_datagram(initial.data(), initial.size(), own.virt);
        assert(wrong_account(s) == 2);
        // The development account's ticket: plaintext and its own (loopback) tunnel.
        Server d;
        Client dev(d, aoc::net::kLocalAccount);
        const Ticket td = issue(d);
        const Bytes dev_initial = make_initial(td.char_id, td.token);
        d.service.handle_datagram(dev_initial.data(), dev_initial.size(), dev.outer->addr);
        assert(d.service.stats().challenges_sent == 1);
        assert(dev.outer->receive(150));
        assert(dev.ask(d, dev_initial) && d.service.stats().challenges_sent == 2);
    }

    // ── (i) arise_udp_*_total{direction="out"} (features/metrics): send_datagram counts what left, in wire bytes ──────
    {
        auto& metrics = aoc::metrics::g_metrics;
        const auto packets = [&] { return metrics.udp_out_packets.load(); };
        const auto bytes = [&] { return metrics.udp_out_bytes.load(); };
        Server s;
        const uint8_t data[37] = {0x96};
        Socket plain;
        uint64_t p0 = packets(), b0 = bytes();
        assert(s.send(data, sizeof(data), plain.addr) == static_cast<int>(sizeof(data)));
        assert(packets() == p0 + 1 && bytes() == b0 + sizeof(data));   // plaintext: the datagram's own length
        Client c(s, aoc::net::kLocalAccount);
        assert(!c.ask(s, Bytes{0x96, 1, 2, 3, 4, 5, 6, 7}));   // the table must have heard the launcher once, or a send is "stale"
        p0 = packets();
        b0 = bytes();
        assert(s.send(data, sizeof(data), c.virt) == static_cast<int>(sizeof(data)));   // the caller still sees the inner length
        assert(packets() == p0 + 1 && bytes() == b0 + sizeof(data) + tunnel::kOverhead);   // the tunnel: the outer length
        assert(c.answer());
        // A stale virtual address sends nothing and so counts nothing.
        assert(s.tunnels.expire(UdpTunnels::Clock::now() + UdpTunnels::kDefaultIdleTimeout + std::chrono::seconds(1)) == 1);
        p0 = packets();
        b0 = bytes();
        assert(s.send(data, sizeof(data), c.virt) == static_cast<int>(sizeof(data)));
        assert(packets() == p0 && bytes() == b0);
    }

    std::cout << "test_udp_tunnel_loopback: ok\n";
    return 0;
}
