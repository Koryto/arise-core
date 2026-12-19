// The UDP tunnel's crypto and slot table (net/connection/udp_tunnel.h): the RFC vectors that pin the primitives,
// a fixed interop vector for the Rust launcher, tamper cases, the table's lifecycle, and 10k packets with zero
// allocations after warm-up (ns/op printed).
#undef NDEBUG
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <new>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <openssl/crypto.h>

#include "net/connection/udp_tunnel.h"
#include "platform/win_sock_compat.h"

// ── Allocation counters: operator new and OpenSSL's allocator, counted only while armed ────────────────
static std::atomic<bool> g_armed{false};
static std::atomic<size_t> g_new_calls{0};
static std::atomic<size_t> g_crypto_calls{0};

void* operator new(size_t size) {
    if (g_armed.load(std::memory_order_relaxed)) g_new_calls.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

static void* counting_malloc(size_t size, const char*, int) {
    if (g_armed.load(std::memory_order_relaxed)) g_crypto_calls.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size ? size : 1);
}
static void* counting_realloc(void* p, size_t size, const char*, int) {
    if (g_armed.load(std::memory_order_relaxed)) g_crypto_calls.fetch_add(1, std::memory_order_relaxed);
    return std::realloc(p, size);
}
static void counting_free(void* p, const char*, int) { std::free(p); }

using aoc::net::ReplayWindow;
using aoc::net::UdpTunnels;
namespace tunnel = aoc::net::udp_tunnel;
using Clock = UdpTunnels::Clock;

namespace {

#ifdef _WIN32
using sock_len = int;
#else
using sock_len = socklen_t;
#endif

std::vector<uint8_t> bytes(const char* hex) {
    std::vector<uint8_t> out;
    for (const char* p = hex; *p;) {
        if (*p == ' ' || *p == ':') { ++p; continue; }
        out.push_back(static_cast<uint8_t>(std::strtoul(std::string(p, 2).c_str(), nullptr, 16)));
        p += 2;
    }
    return out;
}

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
        int buffer = 4 << 20;
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof(buffer));
    }
    ~Socket() { ::closesocket(fd); }
    // One datagram, or -1 after `ms` without one.
    int receive(uint8_t* buf, size_t cap, int ms = 1000) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        timeval timeout{ms / 1000, (ms % 1000) * 1000};
        if (::select(static_cast<int>(fd) + 1, &set, nullptr, nullptr, &timeout) <= 0) return -1;
        return static_cast<int>(::recvfrom(fd, reinterpret_cast<char*>(buf), static_cast<int>(cap), 0, nullptr, nullptr));
    }
};

// The launcher's side of one tunnel: seals client-to-server, opens server-to-client.
struct Client {
    uint64_t conn_id;
    tunnel::Keys keys;
    uint64_t counter = 0;
    explicit Client(const UdpTunnels::Opened& opened)
        : conn_id(opened.conn_id), keys(tunnel::derive_keys(opened.secret.data(), opened.conn_id)) {}

    // A c2s datagram carrying `payload`, with the next counter (or `force_counter`).
    std::vector<uint8_t> seal(const std::vector<uint8_t>& payload, uint64_t force_counter = 0) {
        std::vector<uint8_t> buf(tunnel::kOverhead + payload.size());
        std::copy(payload.begin(), payload.end(), buf.begin() + tunnel::kHeaderSize);
        const uint64_t c = force_counter ? force_counter : ++counter;
        assert(tunnel::seal_packet(buf.data(), payload.size(), keys.c2s, conn_id, c) == buf.size());
        return buf;
    }
    // Opens an s2c datagram; false if it does not authenticate.
    bool open_s2c(std::vector<uint8_t> datagram, std::vector<uint8_t>& plain, uint64_t* counter_out = nullptr) {
        uint64_t id = 0, c = 0;
        if (!tunnel::parse_header(datagram.data(), datagram.size(), id, c) || id != conn_id) return false;
        const long n = tunnel::open_packet(datagram.data(), datagram.size(), keys.s2c, c);
        if (n < 0) return false;
        plain.assign(datagram.begin() + tunnel::kHeaderSize, datagram.begin() + tunnel::kHeaderSize + n);
        if (counter_out) *counter_out = c;
        return true;
    }
};

std::vector<uint8_t> text(const char* s) { return std::vector<uint8_t>(s, s + std::strlen(s)); }

uint64_t get(const std::atomic<uint64_t>& counter) { return counter.load(); }

}  // namespace

int main() {
    // Before anything in this process touches OpenSSL.
    const int hooked = CRYPTO_set_mem_functions(counting_malloc, counting_realloc, counting_free);
    assert(hooked == 1);
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    // ── RFC 8439 2.8.2: the AEAD itself ─────────────────────────────────────
    {
        const auto key = bytes("80 81 82 83 84 85 86 87 88 89 8a 8b 8c 8d 8e 8f 90 91 92 93 94 95 96 97 98 99 9a 9b 9c 9d 9e 9f");
        const auto nonce = bytes("07 00 00 00 40 41 42 43 44 45 46 47");
        const auto aad = bytes("50 51 52 53 c0 c1 c2 c3 c4 c5 c6 c7");
        const std::string message =
            "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, "
            "sunscreen would be it.";
        const auto expected_cipher = bytes(
            "d3 1a 8d 34 64 8e 60 db 7b 86 af bc 53 ef 7e c2 a4 ad ed 51 29 6e 08 fe a9 e2 b5 a7 36 ee 62 d6"
            "3d be a4 5e 8c a9 67 12 82 fa fb 69 da 92 72 8b 1a 71 de 0a 9e 06 0b 29 05 d6 a5 b6 7e cd 3b 36"
            "92 dd bd 7f 2d 77 8b 8c 98 03 ae e3 28 09 1b 58 fa b3 24 e4 fa d6 75 94 55 85 80 8b 48 31 d7 bc"
            "3f f4 de f0 8e 4b 7a 9d e5 76 d2 65 86 ce c6 4b 61 16");
        const auto expected_tag = bytes("1a e1 0b 59 4f 09 e2 6a 7e 90 2e cb d0 60 06 91");
        assert(message.size() == 114 && expected_cipher.size() == 114);

        std::vector<uint8_t> data(message.begin(), message.end());
        uint8_t tag[16];
        assert(tunnel::aead_seal(key.data(), nonce.data(), aad.data(), aad.size(), data.data(), data.size(), tag));
        assert(data == expected_cipher);
        assert(std::memcmp(tag, expected_tag.data(), 16) == 0);
        assert(tunnel::aead_open(key.data(), nonce.data(), aad.data(), aad.size(), data.data(), data.size(), tag));
        assert(std::string(data.begin(), data.end()) == message);
        tag[0] ^= 1;
        assert(!tunnel::aead_open(key.data(), nonce.data(), aad.data(), aad.size(), data.data(), data.size(), tag));
    }

    // ── RFC 5869 A.1, test case 1: HKDF-SHA256 ──────────────────────────────
    {
        const std::vector<uint8_t> ikm(22, 0x0b);
        const auto salt = bytes("00 01 02 03 04 05 06 07 08 09 0a 0b 0c");
        const auto info = bytes("f0 f1 f2 f3 f4 f5 f6 f7 f8 f9");
        const auto expected_prk = bytes("077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5");
        const auto expected_okm = bytes(
            "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
        uint8_t prk[32];
        tunnel::hkdf_sha256_extract(salt.data(), salt.size(), ikm.data(), ikm.size(), prk);
        assert(std::memcmp(prk, expected_prk.data(), 32) == 0);
        uint8_t okm[42];
        tunnel::hkdf_sha256_expand(prk, info.data(), info.size(), okm, sizeof(okm));
        assert(std::memcmp(okm, expected_okm.data(), 42) == 0);
    }

    // ── The interop vector: the Rust launcher's test must reproduce these bytes ──────────────────────────
    // Computed independently with Python's `cryptography` package (HKDF by hand over hmac/hashlib, then
    // ChaCha20Poly1305), not with this code.
    //   secret = 00 01 .. 1f   conn_id = 0x0123456789abcdef   counter = 0x0102   direction c2s
    //   plaintext = "arise interop vector"
    //   PRK     = efd66d528d57d6e6c9a384073a73a8779a0aac5643d5f31715c25998301a207d
    //   c2s key = 7db0f226132c758454cc05a4e19e4c6b5448f3d4e5d66bdf12eaa222f22f55ed  iv = 74792ea6c87e2b6e6dd52edb
    //   s2c key = 3ac0f29254e8ab3cd209a7df24e46c9866fed5deff86d6765891fc6e452e4cfa  iv = bc3845ac19fdd664baeb119e
    {
        uint8_t secret[32];
        for (int i = 0; i < 32; ++i) secret[i] = static_cast<uint8_t>(i);
        const uint64_t conn_id = 0x0123456789abcdefull;
        const auto keys = tunnel::derive_keys(secret, conn_id);
        const auto c2s_key = bytes("7db0f226132c758454cc05a4e19e4c6b5448f3d4e5d66bdf12eaa222f22f55ed");
        const auto c2s_iv = bytes("74792ea6c87e2b6e6dd52edb");
        const auto s2c_key = bytes("3ac0f29254e8ab3cd209a7df24e46c9866fed5deff86d6765891fc6e452e4cfa");
        const auto s2c_iv = bytes("bc3845ac19fdd664baeb119e");
        assert(std::memcmp(keys.c2s.key, c2s_key.data(), 32) == 0 && std::memcmp(keys.c2s.iv, c2s_iv.data(), 12) == 0);
        assert(std::memcmp(keys.s2c.key, s2c_key.data(), 32) == 0 && std::memcmp(keys.s2c.iv, s2c_iv.data(), 12) == 0);

        static const uint8_t kInteropOuter[53] = {
            0xa1, 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0xab, 0x60, 0x36, 0x6c, 0xb9, 0xe7, 0xde, 0xbf, 0x09, 0x32, 0x26, 0x37, 0xfd, 0x25, 0x38, 0xc0, 0xa4,
            0x39, 0x4b, 0xe8, 0x50, 0xb8, 0xc8, 0xe7, 0x32, 0x32, 0x5b, 0x29, 0x2c, 0x4f, 0x28, 0x2d, 0x0b, 0x2c,
            0x1a, 0x31};
        uint8_t buf[53];
        std::memcpy(buf + tunnel::kHeaderSize, "arise interop vector", 20);
        assert(tunnel::seal_packet(buf, 20, keys.c2s, conn_id, 0x0102) == 53);
        assert(std::memcmp(buf, kInteropOuter, 53) == 0);
        // And the other way: the vector opens to the plaintext.
        uint8_t copy[53];
        std::memcpy(copy, kInteropOuter, 53);
        uint64_t id = 0, counter = 0;
        assert(tunnel::parse_header(copy, 53, id, counter) && id == conn_id && counter == 0x0102);
        assert(tunnel::open_packet(copy, 53, keys.c2s, counter) == 20);
        assert(std::memcmp(copy + tunnel::kHeaderSize, "arise interop vector", 20) == 0);

        // The server-to-client twin: same secret and conn_id, counter 0x0304, plaintext "arise s2c vector". Computed
        // with the same independent Python script, which first reproduced kInteropOuter exactly.
        static const uint8_t kInteropOuterS2c[49] = {
            0xa1, 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01, 0x04, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0xc1, 0xd4, 0x86, 0x32, 0x5d, 0x0c, 0xe5, 0xd7, 0xee, 0xfd, 0x07, 0x6a, 0x7a, 0x0e, 0x38, 0xca, 0xf3,
            0xd9, 0x29, 0xba, 0x63, 0x32, 0xde, 0x92, 0xcc, 0xa4, 0x38, 0x41, 0x50, 0x0f, 0xe2, 0xb3};
        uint8_t buf2[49];
        std::memcpy(buf2 + tunnel::kHeaderSize, "arise s2c vector", 16);
        assert(tunnel::seal_packet(buf2, 16, keys.s2c, conn_id, 0x0304) == 49);
        assert(std::memcmp(buf2, kInteropOuterS2c, 49) == 0);
        uint8_t copy2[49];
        std::memcpy(copy2, kInteropOuterS2c, 49);
        assert(tunnel::parse_header(copy2, 49, id, counter) && id == conn_id && counter == 0x0304);
        assert(tunnel::open_packet(copy2, 49, keys.s2c, counter) == 16);
        assert(std::memcmp(copy2 + tunnel::kHeaderSize, "arise s2c vector", 16) == 0);
        // Neither direction's keys open the other's datagram.
        std::memcpy(copy2, kInteropOuterS2c, 49);
        assert(tunnel::open_packet(copy2, 49, keys.c2s, counter) == -1);
    }

    // ── Primitive tamper cases ──────────────────────────────────────────────
    {
        uint8_t secret[32] = {1, 2, 3};
        const auto keys = tunnel::derive_keys(secret, 42);
        std::vector<uint8_t> good(tunnel::kOverhead + 100);
        for (size_t i = 0; i < 100; ++i) good[tunnel::kHeaderSize + i] = static_cast<uint8_t>(i * 7);
        const std::vector<uint8_t> plain(good.begin() + tunnel::kHeaderSize, good.begin() + tunnel::kHeaderSize + 100);
        assert(tunnel::seal_packet(good.data(), 100, keys.c2s, 42, 9) == good.size());
        assert(good[0] == 0xA1);
        // Every single-bit flip anywhere in the datagram after the version byte (and in it) fails.
        for (size_t byte = 0; byte < good.size(); ++byte)
            for (int bit = 0; bit < 8; ++bit) {
                auto bad = good;
                bad[byte] ^= static_cast<uint8_t>(1 << bit);
                uint64_t id = 0, counter = 0;
                if (!tunnel::parse_header(bad.data(), bad.size(), id, counter)) { assert(byte == 0); continue; }
                assert(tunnel::open_packet(bad.data(), bad.size(), keys.c2s, counter) == -1);
            }
        // The wrong direction, the wrong key, the wrong counter.
        auto copy = good;
        assert(tunnel::open_packet(copy.data(), copy.size(), keys.s2c, 9) == -1);
        copy = good;
        assert(tunnel::open_packet(copy.data(), copy.size(), keys.c2s, 10) == -1);
        copy = good;
        assert(tunnel::open_packet(copy.data(), copy.size(), keys.c2s, 9) == 100);
        assert(std::equal(plain.begin(), plain.end(), copy.begin() + tunnel::kHeaderSize));
        // Different conn_id, same secret: different keys.
        const auto other = tunnel::derive_keys(secret, 43);
        assert(std::memcmp(other.c2s.key, keys.c2s.key, 32) != 0);
        // Sizes: 0 (keepalive), the largest, one over.
        std::vector<uint8_t> big(tunnel::kMaxOuter + 1);
        assert(tunnel::seal_packet(big.data(), 0, keys.c2s, 42, 1) == 33);
        assert(tunnel::seal_packet(big.data(), tunnel::kMaxInner, keys.c2s, 42, 1) == tunnel::kMaxOuter);
        assert(tunnel::seal_packet(big.data(), tunnel::kMaxInner + 1, keys.c2s, 42, 1) == 0);
        uint64_t id = 0, counter = 0;
        assert(!tunnel::parse_header(big.data(), 32, id, counter));                      // shorter than the overhead
        assert(tunnel::parse_header(big.data(), 33, id, counter));
        assert(!tunnel::parse_header(big.data(), tunnel::kMaxOuter + 1, id, counter));   // longer than the cap
        // The nonce: counter XORed into bytes 4..11 only.
        uint8_t iv[12] = {0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0}, nonce[12];
        tunnel::make_nonce(iv, 0x0807060504030201ull, nonce);
        const uint8_t expected_nonce[12] = {0xff, 0xff, 0xff, 0xff, 1, 2, 3, 4, 5, 6, 7, 8};
        assert(std::memcmp(nonce, expected_nonce, 12) == 0);
    }

    // ── The table: lifecycle, tamper cases and the counters ─────────────────
    {
        const auto t0 = Clock::time_point{} + std::chrono::hours(1);
        UdpTunnels tunnels;
        Socket launcher, server_socket;
        Socket launcher_after_roam;

        const auto opened = tunnels.open("acct-1", t0);
        assert(opened && opened->conn_id != 0 && UdpTunnels::is_virtual(opened->virtual_addr));
        assert(opened->virtual_addr.sin_port != 0);
        Client client(*opened);
        const sockaddr_in from = launcher.addr;

        // A datagram opens to its payload and names the virtual address.
        auto datagram = client.seal(text("hello game"));
        auto inbound = tunnels.open_in_place(datagram.data(), datagram.size(), from, t0);
        assert(inbound && inbound->len == 10 && std::memcmp(inbound->data, "hello game", 10) == 0);
        assert(inbound->virtual_addr.sin_addr.s_addr == opened->virtual_addr.sin_addr.s_addr);
        assert(inbound->virtual_addr.sin_port == opened->virtual_addr.sin_port);

        // Replay: the same bytes again.
        auto again = client.seal(text("x"), 1);
        assert(!tunnels.open_in_place(again.data(), again.size(), from, t0));
        assert(get(tunnels.stats().replayed) == 1);

        // The server answers to the peer it heard from, and the launcher can open it.
        const auto reply = text("server says hi");
        assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), opened->virtual_addr) > 0);
        uint8_t wire[2048];
        int received = launcher.receive(wire, sizeof(wire));
        assert(received == static_cast<int>(tunnel::kOverhead + reply.size()));
        std::vector<uint8_t> plain;
        uint64_t reply_counter = 0;
        assert(client.open_s2c(std::vector<uint8_t>(wire, wire + received), plain, &reply_counter));
        assert(plain == reply && reply_counter == 1);
        // The second one has counter 2: counters never repeat.
        assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), opened->virtual_addr) > 0);
        received = launcher.receive(wire, sizeof(wire));
        assert(client.open_s2c(std::vector<uint8_t>(wire, wire + received), plain, &reply_counter) && reply_counter == 2);
        // ...and a server datagram is not a client datagram: the directions have their own keys.
        {
            auto as_c2s = std::vector<uint8_t>(wire, wire + received);
            assert(!tunnels.open_in_place(as_c2s.data(), as_c2s.size(), from, t0));
            assert(get(tunnels.stats().bad_tag) == 1);
        }

        // Tamper: every kind of damage is a silent drop with its own counter, and none moves the window.
        const uint64_t next = client.counter + 1;
        {
            auto good = client.seal(text("payload"), next);
            auto flipped = good; flipped[tunnel::kHeaderSize + 2] ^= 0x10;
            auto tag_flipped = good; tag_flipped.back() ^= 1;
            auto counter_flipped = good; counter_flipped[9] ^= 1;
            auto aad_version = good; aad_version[0] = 0xA2;
            auto conn_flipped = good; conn_flipped[3] ^= 1;
            auto truncated = std::vector<uint8_t>(good.begin(), good.begin() + 32);
            auto too_long = std::vector<uint8_t>(tunnel::kMaxOuter + 1, 0xA1);
            const uint64_t bad_before = get(tunnels.stats().bad_tag);
            assert(!tunnels.open_in_place(flipped.data(), flipped.size(), from, t0));
            assert(!tunnels.open_in_place(tag_flipped.data(), tag_flipped.size(), from, t0));
            assert(!tunnels.open_in_place(counter_flipped.data(), counter_flipped.size(), from, t0));
            assert(get(tunnels.stats().bad_tag) == bad_before + 3);
            assert(!tunnels.open_in_place(aad_version.data(), aad_version.size(), from, t0));
            assert(!tunnels.open_in_place(truncated.data(), truncated.size(), from, t0));
            assert(get(tunnels.stats().malformed) == 2);
            assert(!tunnels.open_in_place(conn_flipped.data(), conn_flipped.size(), from, t0));
            assert(get(tunnels.stats().unknown_conn) == 1);
            assert(!tunnels.open_in_place(too_long.data(), too_long.size(), from, t0));
            assert(get(tunnels.stats().oversize) == 1);
            // A forgery with a huge counter did not move the window: the next real one is still accepted.
            auto forged = client.seal(text("forged"), 1000000);
            forged.back() ^= 1;
            assert(!tunnels.open_in_place(forged.data(), forged.size(), from, t0));
            assert(tunnels.open_in_place(good.data(), good.size(), from, t0));
        }

        // A counter older than the window.
        {
            auto newest = client.seal(text("far"), 100000);
            assert(tunnels.open_in_place(newest.data(), newest.size(), from, t0));
            auto old = client.seal(text("old"), 100000 - 2048);
            assert(!tunnels.open_in_place(old.data(), old.size(), from, t0));
            assert(get(tunnels.stats().too_old) == 1);
            client.counter = 100000;
        }

        // A keepalive authenticates, refreshes the peer and is not handed to the game.
        {
            auto keepalive = client.seal({});
            assert(keepalive.size() == tunnel::kOverhead);
            assert(!tunnels.open_in_place(keepalive.data(), keepalive.size(), from, t0));
            assert(get(tunnels.stats().keepalives) == 1);
        }

        // Roaming: a newer authenticated datagram from another address moves the reply path; an older one does not.
        {
            auto roamed = client.seal(text("from the new address"));
            assert(tunnels.open_in_place(roamed.data(), roamed.size(), launcher_after_roam.addr, t0));
            assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), opened->virtual_addr) > 0);
            assert(launcher_after_roam.receive(wire, sizeof(wire)) > 0);
            assert(launcher.receive(wire, sizeof(wire), 50) == -1);
            auto stale = client.seal(text("late"), client.counter - 5);   // an in-window straggler from the old address
            assert(tunnels.open_in_place(stale.data(), stale.size(), launcher.addr, t0));
            assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), opened->virtual_addr) > 0);
            assert(launcher_after_roam.receive(wire, sizeof(wire)) > 0);
            assert(launcher.receive(wire, sizeof(wire), 50) == -1);
        }

        // Sends: the largest inner datagram goes, one more does not; a stale or foreign virtual address does not.
        {
            std::vector<uint8_t> largest(tunnel::kMaxInner, 0x5a);
            assert(tunnels.seal_and_send(server_socket.fd, largest.data(), largest.size(), opened->virtual_addr) > 0);
            assert(launcher_after_roam.receive(wire, sizeof(wire)) == static_cast<int>(tunnel::kMaxOuter));
            largest.push_back(0);
            assert(tunnels.seal_and_send(server_socket.fd, largest.data(), largest.size(), opened->virtual_addr) == -1);
            assert(get(tunnels.stats().oversize) == 2);
            sockaddr_in wrong_generation = opened->virtual_addr;
            wrong_generation.sin_port = htons(ntohs(wrong_generation.sin_port) + 1);
            assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), wrong_generation) == -1);
            sockaddr_in nowhere = from;   // 127.0.0.1 is not 240/4
            assert(!UdpTunnels::is_virtual(nowhere));
            assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), nowhere) == -1);
            assert(get(tunnels.stats().stale_send) == 2);
        }

        // One tunnel per account: a second Open evicts the first; its slot is reused with a new generation.
        {
            const auto second = tunnels.open("acct-1", t0 + std::chrono::seconds(1));
            assert(second && second->conn_id != opened->conn_id);
            assert(tunnels.open_count() == 1);
            assert(second->virtual_addr.sin_addr.s_addr == opened->virtual_addr.sin_addr.s_addr);  // same slot
            assert(second->virtual_addr.sin_port != opened->virtual_addr.sin_port);                // other generation
            auto old_packet = client.seal(text("to the old tunnel"));
            const uint64_t unknown = get(tunnels.stats().unknown_conn);
            assert(!tunnels.open_in_place(old_packet.data(), old_packet.size(), from, t0));
            assert(get(tunnels.stats().unknown_conn) == unknown + 1);
            assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), opened->virtual_addr) == -1);
            // Nothing heard on the new tunnel yet: nowhere to send.
            assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), second->virtual_addr) == -1);

            // A different account gets a different slot and conn_id; both work side by side.
            const auto third = tunnels.open("acct-2", t0 + std::chrono::seconds(1));
            assert(third && tunnels.open_count() == 2);
            assert(third->conn_id != second->conn_id && third->virtual_addr.sin_addr.s_addr != second->virtual_addr.sin_addr.s_addr);
            Client client2(*second), client3(*third);
            auto p2 = client2.seal(text("two")), p3 = client3.seal(text("three"));
            assert(tunnels.open_in_place(p2.data(), p2.size(), from, t0 + std::chrono::seconds(1)));
            assert(tunnels.open_in_place(p3.data(), p3.size(), from, t0 + std::chrono::seconds(1)));
            // A packet sealed under one tunnel's keys but another's conn_id does not open.
            auto crossed = client2.seal(text("crossed"));
            std::memcpy(crossed.data() + 1, &third->conn_id, 8);
            assert(!tunnels.open_in_place(crossed.data(), crossed.size(), from, t0 + std::chrono::seconds(1)));

            // account_of: a live tunnel gives its account; anything else gives nothing.
            assert(tunnels.account_of(second->virtual_addr) == "acct-1");
            assert(tunnels.account_of(third->virtual_addr) == "acct-2");
            assert(!tunnels.account_of(opened->virtual_addr));   // the evicted tunnel's generation, same slot as `second`
            assert(!tunnels.account_of(from));                   // 127.0.0.1 is not virtual
            sockaddr_in dead_slot = second->virtual_addr;        // 240.0.0.200: in range, never opened
            dead_slot.sin_addr.s_addr = htonl(0xF00000C8u);
            assert(!tunnels.account_of(dead_slot));
            sockaddr_in other_net = second->virtual_addr;        // 240.1.x.y: virtual, but not handed out by this table
            other_net.sin_addr.s_addr = htonl(0xF0010000u | (ntohl(second->virtual_addr.sin_addr.s_addr) & 0xFFFF));
            assert(!tunnels.account_of(other_net));
            sockaddr_in past_end = second->virtual_addr;         // slot index beyond the table
            past_end.sin_addr.s_addr = htonl(0xF000FFFFu);
            assert(!tunnels.account_of(past_end));

            // Idle expiry (UdpTunnels::kDefaultIdleTimeout, AOC_UDP_TUNNEL_IDLE_S; #1675): a tunnel silent through
            // the game host's nightly ~79 s uplink drop still carries traffic afterwards -- the old 60 s limit forgot it,
            // and the launcher never opens a new one -- and a tunnel silent past the limit is gone.
            using std::chrono::seconds;
            const auto last_heard = t0 + seconds(1);
            const auto limit = UdpTunnels::kDefaultIdleTimeout;
            static_assert(UdpTunnels::kDefaultIdleTimeout > seconds(80));
            assert(tunnels.expire(last_heard + seconds(80)) == 0);
            auto after_drop = client2.seal(text("after the drop"));
            assert(tunnels.open_in_place(after_drop.data(), after_drop.size(), from, last_heard + seconds(80)));
            // idle_of, what on_play logs: seconds since the last authenticated datagram, and whether one ever came.
            assert(tunnels.idle_of("acct-1", last_heard + seconds(80))->since == seconds(0));
            assert(tunnels.idle_of("acct-2", last_heard + seconds(80))->since == seconds(80));
            assert(tunnels.idle_of("acct-2", last_heard + seconds(80))->heard);
            assert(!tunnels.idle_of("nobody", last_heard + seconds(80)));
            assert(tunnels.expire(last_heard + limit) == 0);   // not past it yet
            std::vector<sockaddr_in> expired;
            assert(tunnels.expire(last_heard + limit + seconds(1), &expired) == 1);  // acct-2 only; acct-1 spoke at +80
            assert(tunnels.open_count() == 1);
            assert(!tunnels.idle_of("acct-2", last_heard + limit + seconds(1)));
            // Reported with its exact virtual address (generation included); the live one is not.
            assert(expired.size() == 1);
            assert(expired[0].sin_addr.s_addr == third->virtual_addr.sin_addr.s_addr && expired[0].sin_port == third->virtual_addr.sin_port);
            assert(!tunnels.account_of(third->virtual_addr) && tunnels.account_of(second->virtual_addr) == "acct-1");
            assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), third->virtual_addr) == -1);
            // The expired tunnel's launcher is a stranger now: its next datagram is an unknown conn_id.
            auto too_late = client3.seal(text("too late"));
            const uint64_t unknown_before = get(tunnels.stats().unknown_conn);
            assert(!tunnels.open_in_place(too_late.data(), too_late.size(), from, last_heard + limit + seconds(2)));
            assert(get(tunnels.stats().unknown_conn) == unknown_before + 1);
            expired.clear();
            assert(tunnels.expire(last_heard + seconds(80) + limit + seconds(1), &expired) == 1);
            assert(expired.size() == 1 && expired[0].sin_addr.s_addr == second->virtual_addr.sin_addr.s_addr &&
                   expired[0].sin_port == second->virtual_addr.sin_port);
            assert(tunnels.open_count() == 0);
        }
    }

    // ── The idle timeout is the table's own (main.cpp passes AOC_UDP_TUNNEL_IDLE_S) ──────────────────────────
    {
        const auto t0 = Clock::time_point{} + std::chrono::hours(1);
        UdpTunnels sixty(4, 0, std::chrono::seconds(60));
        assert(sixty.open("a", t0));
        const auto fresh = sixty.idle_of("a", t0 + std::chrono::seconds(5));
        assert(fresh && fresh->since == std::chrono::seconds(5) && !fresh->heard);   // opened, nothing heard yet
        assert(sixty.expire(t0 + std::chrono::seconds(60)) == 0);
        assert(sixty.expire(t0 + std::chrono::seconds(61)) == 1 && sixty.open_count() == 0);
    }

    // ── Capacity and the tunnel's own rate limit ────────────────────────────
    {
        const auto t0 = Clock::time_point{} + std::chrono::hours(1);
        UdpTunnels small(2);
        assert(small.open("a", t0) && small.open("b", t0) && !small.open("c", t0));
        assert(small.open("a", t0));  // an account re-opening takes its own slot back

        UdpTunnels tunnels;
        Socket launcher;
        const auto opened = tunnels.open("limited", t0);
        Client client(*opened);
        // Authenticated datagrams: burst 1000, then dry; 100 ms later 50 more tokens. A datagram dropped for rate
        // has spent its counter, so replaying it later is a replay, not a second chance.
        int accepted = 0;
        std::vector<std::vector<uint8_t>> sent;
        for (int i = 0; i < 1100; ++i) {
            sent.push_back(client.seal(text("x")));
            auto copy = sent.back();
            accepted += tunnels.open_in_place(copy.data(), copy.size(), launcher.addr, t0).has_value();
        }
        assert(accepted == 1000 && get(tunnels.stats().rate_limited) == 100);
        auto dropped = sent.back();   // the 1100th: dropped for rate
        assert(!tunnels.open_in_place(dropped.data(), dropped.size(), launcher.addr, t0 + std::chrono::seconds(10)));
        assert(get(tunnels.stats().replayed) == 1);
        auto later = client.seal(text("x"));
        assert(tunnels.open_in_place(later.data(), later.size(), launcher.addr, t0 + std::chrono::milliseconds(100)));
    }

    // ── Forgeries cost the tunnel nothing: no kill switch, no rate charge, one cheap per-source guard ──────
    {
        const auto t0 = Clock::time_point{} + std::chrono::hours(1);
        constexpr uint64_t kSalt = 0x1234567;
        UdpTunnels tunnels(UdpTunnels::kDefaultSlots, kSalt);
        Socket launcher;
        const auto opened = tunnels.open("victim", t0);
        Client client(*opened);
        sockaddr_in attacker = launcher.addr;
        attacker.sin_addr.s_addr = htonl(0x0a000002);   // 10.0.0.2: some other source
        // 200000 forged tags, 3000 pps from the attacker: every one fails and is counted...
        auto forged = client.seal(text("garbage"), 5000000);
        forged.back() ^= 1;
        auto now = t0;
        for (int i = 0; i < 200000; ++i) {
            auto copy = forged;
            assert(!tunnels.open_in_place(copy.data(), copy.size(), attacker, now));
            now += std::chrono::microseconds(333);
        }
        assert(get(tunnels.stats().bad_tag) == 200000 && get(tunnels.stats().source_limited) == 0);
        // ...and the tunnel is alive, its window unmoved and its bucket untouched: 1000 real datagrams at one
        // instant (the whole burst) all arrive.
        assert(tunnels.open_count() == 1);
        int accepted = 0;
        for (int i = 0; i < 1000; ++i) {
            auto datagram = client.seal(text("real"));
            accepted += tunnels.open_in_place(datagram.data(), datagram.size(), launcher.addr, now).has_value();
        }
        assert(accepted == 1000 && get(tunnels.stats().rate_limited) == 0);
        assert(tunnels.expire(now) == 0);

        // A flood past the per-source guard (5000 pps, 10000 burst) is dropped before authentication, and counted
        // apart from bad tags; another source is unaffected.
        const uint64_t bad_before = get(tunnels.stats().bad_tag);
        for (int i = 0; i < 12000; ++i) {
            auto copy = forged;
            tunnels.open_in_place(copy.data(), copy.size(), attacker, now);
        }
        assert(get(tunnels.stats().source_limited) > 0);
        assert(get(tunnels.stats().bad_tag) - bad_before + get(tunnels.stats().source_limited) == 12000);
        auto real = client.seal(text("still fine"));
        assert(tunnels.open_in_place(real.data(), real.size(), launcher.addr, now + std::chrono::seconds(1)));
    }

    // ── A slot's generation is never 0, also when it wraps ──────────────────
    {
        const auto t0 = Clock::time_point{} + std::chrono::hours(1);
        UdpTunnels tunnels(1);   // one slot: every open reuses it and bumps its generation
        for (uint32_t i = 1; i <= 70000; ++i) {
            const auto opened = tunnels.open("wrap", t0);
            assert(opened);
            const uint16_t generation = ntohs(opened->virtual_addr.sin_port);
            assert(generation != 0);
            const uint32_t expected = (i - 1) % 65535 + 1;   // 1 .. 65535, then 1 again
            assert(generation == expected);
        }
    }

    // ── Sending to an address this table did not hand out ───────────────────
    {
        const auto t0 = Clock::time_point{} + std::chrono::hours(1);
        UdpTunnels tunnels;
        Socket launcher, server_socket;
        const auto opened = tunnels.open("real", t0);
        Client client(*opened);
        auto hello = client.seal(text("hello"));
        assert(tunnels.open_in_place(hello.data(), hello.size(), launcher.addr, t0));
        const uint64_t stale_before = get(tunnels.stats().stale_send);
        const auto reply = text("x");
        // The right slot index (low 16 bits) and the right generation (port), but 10.1.x.x and 241.0.x.x.
        for (const uint32_t high : {0x0a010000u, 0xf1000000u, 0xf0010000u}) {
            sockaddr_in lookalike = opened->virtual_addr;
            lookalike.sin_addr.s_addr = htonl(high | (ntohl(opened->virtual_addr.sin_addr.s_addr) & 0xFFFF));
            assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), lookalike) == -1);
        }
        assert(get(tunnels.stats().stale_send) == stale_before + 3);
        uint8_t wire[2048];
        assert(launcher.receive(wire, sizeof(wire), 50) == -1);   // nothing went out
        assert(tunnels.seal_and_send(server_socket.fd, reply.data(), reply.size(), opened->virtual_addr) > 0);
    }

    // ── Concurrent senders: counters never repeat, every datagram that arrives authenticates ──────────────
    // The receiver drains while the senders run: a 1000-datagram burst can overflow SO_RCVBUF (capped by
    // net.core.rmem_max, 212992 on stock Linux), so how many arrive is up to the kernel and is not asserted.
    {
        const auto t0 = Clock::time_point{} + std::chrono::hours(1);
        UdpTunnels tunnels;
        Socket launcher, server_socket;
        const auto opened = tunnels.open("threads", t0);
        Client client(*opened);
        auto hello = client.seal(text("hello"));
        assert(tunnels.open_in_place(hello.data(), hello.size(), launcher.addr, t0));
        constexpr int kThreads = 4, kEach = 250;
        std::atomic<int> sent{0};
        std::atomic<bool> senders_done{false};
        std::set<uint64_t> counters;
        size_t received_total = 0, undecryptable = 0, repeated = 0;
        std::thread receiver([&] {
            uint8_t wire[2048];
            for (;;) {
                const int received = launcher.receive(wire, sizeof(wire), 20);
                if (received < 0) {
                    if (senders_done.load()) break;   // quiet and nothing more is coming
                    continue;
                }
                ++received_total;
                std::vector<uint8_t> plain;
                uint64_t counter = 0;
                if (!client.open_s2c(std::vector<uint8_t>(wire, wire + received), plain, &counter) || plain != text("concurrent"))
                    ++undecryptable;
                else if (!counters.insert(counter).second)
                    ++repeated;
            }
        });
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t)
            threads.emplace_back([&] {
                const auto payload = text("concurrent");
                for (int i = 0; i < kEach; ++i)
                    if (tunnels.seal_and_send(server_socket.fd, payload.data(), payload.size(), opened->virtual_addr) > 0) ++sent;
            });
        for (auto& thread : threads) thread.join();
        senders_done = true;
        receiver.join();
        assert(sent == kThreads * kEach);                       // every send call succeeded
        assert(undecryptable == 0 && repeated == 0);           // whatever arrived authenticates, once
        assert(received_total > 0 && received_total == counters.size() && received_total <= static_cast<size_t>(kThreads * kEach));
        assert(*counters.begin() >= 1 && *counters.rbegin() <= static_cast<uint64_t>(kThreads * kEach));
    }

    // ── Performance and allocations: warm up, then 10k of each with the counters armed ─────────────────
    {
        const auto t0 = Clock::time_point{} + std::chrono::hours(1);
        UdpTunnels tunnels;
        Socket launcher, server_socket;
        const auto opened = tunnels.open("perf", t0);
        Client client(*opened);
        const sockaddr_in from = launcher.addr;
        constexpr int kIterations = 10000;
        constexpr size_t kSizes[] = {128, 1024};
        auto now = t0;  // keeps running across the sizes, so the bucket is refilled between them
        for (const size_t size : kSizes) {
            std::vector<uint8_t> payload(size, 0x42);
            std::vector<uint8_t> buf(tunnel::kOverhead + size);
            std::vector<uint8_t> work(buf.size());
            // Warm-up: one of everything this thread will do.
            std::copy(payload.begin(), payload.end(), buf.begin() + tunnel::kHeaderSize);
            assert(tunnel::seal_packet(buf.data(), size, client.keys.c2s, client.conn_id, 1) == buf.size());
            work = buf;
            assert(tunnel::open_packet(work.data(), work.size(), client.keys.c2s, 1) == static_cast<long>(size));
            auto first = client.seal(payload);
            assert(tunnels.open_in_place(first.data(), first.size(), from, t0));
            assert(tunnels.seal_and_send(server_socket.fd, payload.data(), size, opened->virtual_addr) > 0);

            // 1. seal + open, the crypto alone.
            g_new_calls = 0; g_crypto_calls = 0; g_armed = true;
            auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < kIterations; ++i) {
                const uint64_t counter = 2 + static_cast<uint64_t>(i);
                tunnel::seal_packet(buf.data(), size, client.keys.c2s, client.conn_id, counter);
                std::memcpy(work.data(), buf.data(), buf.size());
                if (tunnel::open_packet(work.data(), work.size(), client.keys.c2s, counter) != static_cast<long>(size)) std::abort();
                std::memcpy(buf.data() + tunnel::kHeaderSize, payload.data(), size);  // seal worked in place
            }
            auto elapsed = std::chrono::steady_clock::now() - start;
            g_armed = false;
            assert(g_new_calls == 0 && g_crypto_calls == 0);
            std::printf("  %4zu B: seal+open %7.1f ns/pair\n", size,
                        std::chrono::duration<double, std::nano>(elapsed).count() / kIterations);

            // 2. the receive path: lookup, bucket, window, open, commit (client sealing is outside the timing).
            std::vector<std::vector<uint8_t>> datagrams;
            datagrams.reserve(kIterations);
            for (int i = 0; i < kIterations; ++i) datagrams.push_back(client.seal(payload));
            g_new_calls = 0; g_crypto_calls = 0; g_armed = true;
            start = std::chrono::steady_clock::now();
            for (auto& datagram : datagrams) {
                now += std::chrono::milliseconds(10);   // 100 pps: inside the bucket
                if (!tunnels.open_in_place(datagram.data(), datagram.size(), from, now)) std::abort();
            }
            elapsed = std::chrono::steady_clock::now() - start;
            g_armed = false;
            assert(g_new_calls == 0 && g_crypto_calls == 0);
            std::printf("  %4zu B: open_in_place %7.1f ns/datagram\n", size,
                        std::chrono::duration<double, std::nano>(elapsed).count() / kIterations);

            // 3. the send path: counter, seal into the thread-local buffer, sendto (the syscall is most of it).
            g_new_calls = 0; g_crypto_calls = 0; g_armed = true;
            start = std::chrono::steady_clock::now();
            for (int i = 0; i < kIterations; ++i)
                if (tunnels.seal_and_send(server_socket.fd, payload.data(), size, opened->virtual_addr) <= 0) std::abort();
            elapsed = std::chrono::steady_clock::now() - start;
            g_armed = false;
            assert(g_new_calls == 0 && g_crypto_calls == 0);
            std::printf("  %4zu B: seal_and_send %7.1f ns/datagram (incl. sendto)\n", size,
                        std::chrono::duration<double, std::nano>(elapsed).count() / kIterations);
        }
    }
    std::cout << "test_udp_tunnel_crypto: ok\n";
}
