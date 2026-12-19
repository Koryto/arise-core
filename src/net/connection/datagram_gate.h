#pragma once
// ============================================================================
//  datagram_gate.h -- what a datagram must be before it is parsed as game data.
//
//  A handshake datagram goes to HandshakeService, which keeps nothing until
//  its cookie returns. Every other datagram is the game's, and the game's
//  parsing is expensive and trusting: a bunch walk, reliable-resend state,
//  logs. Before this gate any datagram from anywhere went through all of it
//  (game_server_receive.inl, handle_packet), so a stranger could make the
//  server parse and log at will. Now it must come from an address with a
//  connection record and carry that connection's custom field.
//
//  Cost: a handshake datagram never reaches this (handle_packet hands it to
//  HandshakeService first), and that path allocates nothing. The gate itself
//  needs the connection table's key, a std::string, so a datagram turned away
//  here costs one allocation when the address text is longer than the small-
//  string buffer (15 bytes: most public addresses); ClientTable is keyed by
//  std::string and the lookup is not worth changing for this.
//  ponytail: every non-handshake datagram from an unknown source costs that addr_key string and a client_mu_
//  acquisition (game_server_receive.inl, where the gate is called); a flood of them contends with the game's
//  own lock. Upgrade: ask the handshake's allow_source first, or a lock-free known-address pre-filter.
//
//  What the gate does not do: refuse the tunnel's 240/4 source range. That
//  is a rule about the plaintext socket (GameServer::run_loop), because the
//  datagrams of a tunnelled client reach handle_packet, and this gate, with
//  just such a virtual address.
//
//  The custom field: six bytes after the packet notify header of EVERY data
//  packet in both directions, equal to the first six bytes of the Challenge's
//  Intrepid extension (probe P3: 26 880 C>S and 30 053 S>C retail packets,
//  19/19 live sessions; protocol notes). HandshakeService sets it on the
//  record when the connection opens. It is not a secret -- it crosses the
//  wire in clear -- but a datagram without it was not made by a client that
//  completed this server's handshake, or by anyone who saw one.
// ============================================================================

#include "net/connection/client_state.h"
#include "protocol/wire/ue5_primitives.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

namespace aoc::net {

/// Datagrams from 240.0.0.0/4 are the tunnel's virtual addresses (net/connection/udp_tunnel.h,
/// UdpTunnels::is_virtual): class E, never a real source. Arriving on the plaintext socket they are forged
/// (the check is in run_loop's plaintext branch).
inline bool from_tunnel_range(const sockaddr_in& from) {
    return (ntohl(from.sin_addr.s_addr) >> 28) == 0xF;
}

/// The custom field of a C>S data packet: after the outer header (magic 32, session 2, client 3, handshake bit 1 =
/// 38 bits), the packed notify header (32 bits; its low 4 bits are the history word count minus one) and the history
/// words. Same walk as handle_game_data (game_server_receive.inl). False if the datagram is too short to hold it.
inline bool read_custom_field(const uint8_t* data, size_t len, uint8_t out[ClientState::CUSTOM_FIELD_BYTES]) {
    constexpr size_t kOuterBits = 38;
    const size_t eff_bits = ue5::strip_termination(data, len);
    if (eff_bits < kOuterBits + 64) return false;   // the packed header and one history word
    size_t off = kOuterBits;
    const uint32_t packed = static_cast<uint32_t>(ue5::read_bits(data, len, off, 32));
    off += 32 * static_cast<size_t>((packed & 0x0F) + 1);
    if (off + ClientState::CUSTOM_FIELD_BITS > eff_bits) return false;
    for (int i = 0; i < ClientState::CUSTOM_FIELD_BYTES; ++i)
        out[i] = static_cast<uint8_t>(ue5::read_bits(data, len, off, 8));
    return true;
}

struct DatagramGateStats {
    std::atomic<uint64_t> tunnel_range{0};        ///< plaintext claiming a 240/4 source
    std::atomic<uint64_t> short_datagram{0};
    std::atomic<uint64_t> unknown_source{0};      ///< no connection record under that address
    std::atomic<uint64_t> wrong_custom_field{0};  ///< a record, but not its custom field
    uint64_t turned_away() const { return tunnel_range + short_datagram + unknown_source + wrong_custom_field; }
};

enum class Admit { Ok, Short, UnknownSource, WrongCustomField };

/// Whether a non-handshake datagram from the connection keyed `key` in `clients` may be parsed as game data. Takes
/// `client_mu_` for the one lookup and the 6-byte compare, and counts what it turns away. `tunnel_range` is
/// counted by the plaintext path, which refuses that range (it lives here so the one report line has it).
inline Admit admit_game_datagram(ClientTable& clients, std::mutex& client_mu, const std::string& key,
                                 const uint8_t* data, size_t len, DatagramGateStats& stats) {
    if (len < 10) {
        stats.short_datagram.fetch_add(1, std::memory_order_relaxed);
        return Admit::Short;
    }
    std::lock_guard<std::mutex> lock(client_mu);
    const ClientState* cs = clients.find(key);
    if (!cs) {
        stats.unknown_source.fetch_add(1, std::memory_order_relaxed);
        return Admit::UnknownSource;
    }
    // Every record is opened with its field set (HandshakeService), so the compare is unconditional.
    uint8_t field[ClientState::CUSTOM_FIELD_BYTES];
    if (!read_custom_field(data, len, field) ||
        std::memcmp(field, cs->custom_field, ClientState::CUSTOM_FIELD_BYTES) != 0) {
        stats.wrong_custom_field.fetch_add(1, std::memory_order_relaxed);
        return Admit::WrongCustomField;
    }
    return Admit::Ok;
}

}  // namespace aoc::net
