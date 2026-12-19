#pragma once
// The game socket's two edges with the UDP tunnel (PLAN 2.5, secure-connections/PLAN.md; table in net/connection/udp_tunnel.h): what an incoming
// datagram is, and how an outgoing one leaves. Header-only and free of GameServer so the receive loop, the send
// path and test_udp_tunnel_loopback share one implementation.

#include "net/connection/entry_tickets.h"
#include "features/metrics/data/server_metrics.h"
#include "net/connection/udp_tunnel.h"
#include "platform/win_sock_compat.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::net {

/// What the game socket does with one datagram.
struct Ingress {
    enum class Kind { Plaintext, Tunnel, Dropped };
    Kind kind;
    uint8_t* data;      ///< the game datagram: `buf` itself for Plaintext, the decrypted inner one for Tunnel
    size_t len;
    sockaddr_in addr;   ///< the real source for Plaintext, the tunnel's virtual address for Tunnel
};

/// Sorts an incoming datagram. The order is the point: a datagram whose first byte is the tunnel version (0xA1) is
/// ciphertext and is handed to the table FIRST, and nothing may read it as a UE datagram before it authenticated.
/// ue5_hs::is_handshake_datagram checks only bit 37 with no magic check, so on ciphertext it is a coin flip; every
/// UE datagram starts 0x96 (udp_tunnel.h), so 0xA1 cannot be one. A tunnel datagram that fails or is a keepalive
/// is Dropped (the table counted it). Anything else is Plaintext, or in require mode Dropped and counted in
/// Stats::plaintext_refused. `buf` is decrypted in place.
inline Ingress classify_ingress(UdpTunnels* tunnels, bool require_tunnel, uint8_t* buf, size_t len,
                                const sockaddr_in& from, std::optional<UdpTunnels::Clock::time_point> now = std::nullopt) {
    if (tunnels && len > 0 && buf[0] == udp_tunnel::kVersion) {
        // The clock is read only for a tunnel datagram; `now` is the test's override.
        if (auto inbound = tunnels->open_in_place(buf, len, from, now ? *now : UdpTunnels::Clock::now()))
            return {Ingress::Kind::Tunnel, inbound->data, inbound->len, inbound->virtual_addr};
        return {Ingress::Kind::Dropped, buf, len, from};
    }
    if (require_tunnel) {
        if (tunnels) tunnels->count_plaintext_refused();
        return {Ingress::Kind::Dropped, buf, len, from};
    }
    return {Ingress::Kind::Plaintext, buf, len, from};
}

/// The account claim the handshake compares a ticket's against (HandshakeService::Host::account_of). A plaintext
/// address (or no table at all) makes no claim (nullopt): the ticket is not compared with an account, the ticket is
/// the credential (see Host::account_of). A virtual address is its tunnel's account; one with no live tunnel
/// (stale generation, dead slot) gets the empty string, which no ticket carries, so the ticket check answers
/// WrongAccount instead of silently accepting.
/// Allocation: a tunnel of a REAL account carries 32 hex digits, which is a heap string per call (a handshake packet's check,
/// the refusal path included); the loopback tunnel's kLocalAccount fits the small-string buffer. The tunnel resolver admits
/// loopback peers only today, so no remote source reaches this; when it admits real accounts, a view into the table slot is the fix.
inline std::optional<std::string> account_for_address(UdpTunnels* tunnels, const sockaddr_in& a) {
    if (!tunnels || !UdpTunnels::is_virtual(a)) return std::nullopt;
    return tunnels->account_of(a).value_or(std::string());
}

inline void count_udp_out(uint64_t wire_bytes) {
    aoc::metrics::g_metrics.udp_out_packets.fetch_add(1, std::memory_order_relaxed);
    aoc::metrics::g_metrics.udp_out_bytes.fetch_add(wire_bytes, std::memory_order_relaxed);
}

/// The last step of an outgoing datagram: sealed for a virtual address, plain sendto otherwise (the flags and
/// signature send_to_client_impl uses). A virtual address with no live tunnel (it expired, or the launcher has not
/// been heard yet) is counted by the table in Stats::stale_send and reported as sent (`len`), the way a bot's
/// connection is (game_server_receive.inl, has_socket): the connection is about to be reaped, so a warning per
/// packet would only be noise. Any other failure is the -1 of sendto or of an oversize datagram.
inline int send_datagram(UdpTunnels* tunnels, SOCKET sock, const uint8_t* data, size_t len, const sockaddr_in& dest) {
    if (tunnels && UdpTunnels::is_virtual(dest)) {
        const uint64_t stale_before = tunnels->stats().stale_send.load(std::memory_order_relaxed);
        const int sent = tunnels->seal_and_send(sock, data, len, dest);
        // Before/after comparison: a concurrent stale send on another thread can make a real failure look stale and be
        // reported as `len`; the cost is a missing warning, nothing else.
        if (sent < 0 && tunnels->stats().stale_send.load(std::memory_order_relaxed) != stale_before) return static_cast<int>(len);
        // arise_udp_*_total{direction="out"}: the wire bytes (`sent`, the outer length), only for a datagram that left.
        if (sent > 0) count_udp_out(static_cast<uint64_t>(sent));
        return sent > 0 ? static_cast<int>(len) : sent;   // the inner length, as plain sendto reports; seal_and_send returns the outer one
    }
    const int sent = static_cast<int>(sendto(sock, reinterpret_cast<const char*>(data), static_cast<int>(len), 0,
                                             reinterpret_cast<const sockaddr*>(&dest), sizeof(dest)));
    if (sent > 0) count_udp_out(static_cast<uint64_t>(sent));
    return sent;
}

}  // namespace aoc::net
