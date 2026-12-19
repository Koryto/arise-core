#pragma once
// ============================================================================
//  ue5_handshake.h — UE5's stateless-connect handshake, as this build speaks it.
//
//  The four-packet exchange a client and server run before a single bunch is
//  sent: Initial, Challenge, Response, Ack, with the cookie the server signs
//  so it can stay stateless until the client proves it came back. The
//  constants are the engine's; what is not the engine's is the Intrepid
//  extension -- 94 bytes after the cookie carrying the character id and the
//  session token -- which is why the packet sizes here match a real server's
//  and the stock ones do not. Retail lengths (pcaps/wire fixture-main/
//  reference trace, frames 1386-1391): Initial
//  153 B, Challenge 147 B, Response 149 B, Ack 147 B (protocol notes).
//
//  Lifted out of game_server.h unchanged. It was the first two hundred lines
//  of a sixteen-thousand-line header, and nothing about a handshake needs to
//  know that a game server exists: this file depends on the bit primitives
//  and on nothing else in the project.
// ============================================================================

#include "protocol/wire/ue5_primitives.h"

#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstring>
#include <random>


// ─── UE5 Handshake Constants ────────────────────────────────────────────────

namespace ue5_hs {

// Handshake version enum (matches UE5 EHandshakeVersion)
enum HandshakeVersion : uint8_t {
    Original            = 0,
    Randomized          = 1,
    NetCLVersion        = 2,
    SessionClientId     = 3,
    NetCLUpgradeMessage = 4,
    Latest              = NetCLUpgradeMessage
};

// Handshake packet types
enum PacketType : uint8_t {
    Initial         = 0,
    Challenge       = 1,
    Response        = 2,
    Ack             = 3,
    Restart         = 4,
    RestartResponse = 5,
    VersionUpgrade  = 6,
};

// Sizes
constexpr int COOKIE_SIZE       = 20;   // SHA-1 output
constexpr int SECRET_SIZE       = 64;   // HMAC key
constexpr int MAGIC_HEADER_BITS = 32;   // AOC's MagicHeader

// Intrepid custom extension marker
constexpr uint8_t INTREPID_MARKER[6] = { 0x7f, 0x7f, 0x7f, 0x7f, 0xff, 0x7f };

/// Parsed handshake fields from a client packet.
struct HandshakePacket {
    uint32_t magic_header    = 0;
    uint8_t  session_id      = 0;
    uint8_t  client_id       = 0;
    bool     is_handshake    = false;
    bool     restart         = false;
    uint8_t  min_version     = 0;
    uint8_t  cur_version     = 0;
    uint8_t  packet_type     = 0;
    uint8_t  sent_count      = 0;
    uint32_t network_version = 0;
    uint16_t network_features= 0;
    uint8_t  secret_id       = 0;
    double   timestamp       = 0.0;
    uint8_t  cookie[COOKIE_SIZE] = {};

    // Custom Intrepid extension
    bool     has_custom_ext  = false;
    std::string char_id;     // hex GUID (32 chars)
    std::string token;       // hex GUID (32 chars)
    uint8_t  char_id_raw[16] = {};
    uint8_t  token_raw[16]   = {};
};

/// Parse a handshake packet. Allocation-free when `with_strings` is false (the hex `char_id` and `token`
/// strings are then left empty; the raw GUIDs are filled either way): the handshake front door parses
/// every stranger's datagram this way.
bool parse(const uint8_t* data, size_t len, HandshakePacket& pkt, bool with_strings = true);

/// A Challenge, Response or Ack carries the 94-byte Intrepid extension at byte 43, right after the cookie
/// (bit 344, byte-aligned; probe P1, protocol notes).
constexpr size_t INTREPID_EXT_OFFSET = 43;
/// Offsets inside the extension (see IntrepidExtData below).
constexpr size_t EXT_CUSTOM_FIELD = 0;   // 6 bytes: the AoC custom field of every later packet (probe P3)
constexpr size_t EXT_CHAR_ID = 22;       // 16 bytes
constexpr size_t EXT_TOKEN = 54;         // 16 bytes

/// Copies the extension a Response echoes into `ext` (94 bytes). False if the datagram is too short to hold it.
bool parse_echoed_ext(const uint8_t* data, size_t len, uint8_t ext[94]);

/// The 32 lowercase hex digits ue5::guid_to_hex makes of 16 raw bytes, into a caller's buffer (no allocation).
void guid_hex(const uint8_t* raw, char out[33]);

/// Whether the datagram's handshake bit is set: bit 37 (magic 0-31, session 32-33, client id 34-36), which is bit 5
/// of byte 4 in the LSB-first order write_bits uses (bit layout: protocol notes; parse() reads the same bit).
/// For the log paths: a handshake datagram carries the entry token (ext+54), so it is never dumped.
inline bool is_handshake_datagram(const uint8_t* data, size_t len) {
    return len >= 5 && ((data[4] >> 5) & 1) != 0;
}

/// ── Intrepid custom extension data for Challenge/Ack packets ─────────
///
/// MITM relay capture (2026-02-18, against the live realm server) reveals
/// the real AoC server's handshake packets are far longer than 72 bytes (the
/// Challenge is 147, protocol notes; this comment once said 153).  After the
/// standard UE5 header (43 bytes = magic + session + client + hs + versions
/// + secretId + timestamp + cookie), the server echoes the Intrepid
/// extension with:
///
///   +0..+21  (22B) : server data (replaces marker 6B + zeros 16B); +0..+5 is the custom field
///   +22..+37 (16B) : CharID echoed from client's Initial
///   +38..+53 (16B) : random server data (replaces zeros)
///   +54..+69 (16B) : Token echoed from client's Initial
///   +70..+93 (24B) : spawn coordinates (3 × double LE: X, Y, Z)
///                    = 94 bytes of structured extension
///   then ~15B random trailing padding + termination bit
///
/// The Ack (147B) uses the SAME 94-byte extension block, but with
/// ~9 bytes of trailing padding. (Retail's Challenge is 147 B as well; ours
/// is 153 B and the client takes it, 298/298 live Responses; protocol notes.)
///
/// The Response from the client echoes bytes 43-136 of the Challenge
/// (the full 94-byte extension) and adds its own ~11B trailing padding.
///
constexpr int INTREPID_EXT_SIZE = 94; // 22 + 16 + 16 + 16 + 24

struct IntrepidExtData {
    uint8_t data[INTREPID_EXT_SIZE] = {};
    bool    present = false;

    /// Generate the extension block from the Initial's CharID and token, with the 38 server-data bytes given:
    /// [0..21] go to +0..+21 and [22..37] to +38..+53. The
    /// handshake derives them from its secret so the Ack can reproduce the Challenge's block without
    /// keeping it.
    void generate(const uint8_t* char_id_raw, const uint8_t* token_raw,
                  double spawn_x, double spawn_y, double spawn_z, const uint8_t server_data[38]);
};

/// Build a handshake packet (Challenge or Ack).
/// Returns byte length of the constructed packet.
///
/// When `ext` is provided and present, the Intrepid extension (94 bytes)
/// is written after the cookie, followed by `trail_pad` random bytes.
/// This produces packets matching real AoC server sizes:
///   Challenge: 43 + 94 + 15 + term = 153 bytes (retail: 147)
///   Ack:       43 + 94 +  9 + term = 147 bytes
///
/// When `ext` is null/not-present, falls back to 28 random bytes (72B).
size_t build(uint8_t* buf, size_t buf_cap,
             const HandshakePacket& client_pkt,
             PacketType type,
             uint8_t sent_count,
             uint8_t secret_id,
             double timestamp,
             const uint8_t* cookie,
             const IntrepidExtData* ext = nullptr,
             int trail_pad = 28);

} // namespace ue5_hs
