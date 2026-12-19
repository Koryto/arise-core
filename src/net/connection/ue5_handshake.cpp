// Holds the bodies moved out of ue5_handshake.h.
// The header's own file comment explains the thing.
#include "net/connection/ue5_handshake.h"
#include "util/random_hex.h"
#include "util/secure_random.h"

#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

namespace ue5_hs {

bool parse(const uint8_t* data, size_t len, HandshakePacket& pkt, bool with_strings) {
    if (len < 10) return false;
    size_t eff_bits = ue5::strip_termination(data, len);
    size_t off = 0;

    pkt.magic_header    = static_cast<uint32_t>(ue5::read_bits(data, len, off, 32));
    pkt.session_id      = static_cast<uint8_t>(ue5::read_bits(data, len, off, 2));
    pkt.client_id       = static_cast<uint8_t>(ue5::read_bits(data, len, off, 3));
    pkt.is_handshake    = ue5::read_bits(data, len, off, 1) != 0;
    if (!pkt.is_handshake) return true; // game data, not handshake
    if (eff_bits < 344) return false; // fixed handshake fields through the 20-byte cookie

    pkt.restart         = ue5::read_bits(data, len, off, 1) != 0;
    pkt.min_version     = static_cast<uint8_t>(ue5::read_bits(data, len, off, 8));
    pkt.cur_version     = static_cast<uint8_t>(ue5::read_bits(data, len, off, 8));
    pkt.packet_type     = static_cast<uint8_t>(ue5::read_bits(data, len, off, 8));
    pkt.sent_count      = static_cast<uint8_t>(ue5::read_bits(data, len, off, 8));
    pkt.network_version = static_cast<uint32_t>(ue5::read_bits(data, len, off, 32));
    pkt.network_features= static_cast<uint16_t>(ue5::read_bits(data, len, off, 16));

    // Handshake-specific data
    pkt.secret_id       = static_cast<uint8_t>(ue5::read_bits(data, len, off, 1));

    // Timestamp (64 bits = double)
    uint64_t ts_raw     = ue5::read_bits(data, len, off, 64);
    std::memcpy(&pkt.timestamp, &ts_raw, 8);

    // Cookie (20 bytes)
    for (int i = 0; i < COOKIE_SIZE; ++i)
        pkt.cookie[i] = static_cast<uint8_t>(ue5::read_bits(data, len, off, 8));

    // Standard UE5 handshake data ends here (bit 344, which is byte 43).
    // Check for custom Intrepid extension. The bytes after the cookie are byte-aligned, so they are read in
    // place: no copy, no allocation.
    const size_t remaining_bits = eff_bits > off ? eff_bits - off : 0;
    if (remaining_bits >= (6 + 16 + 16) * 8) { // marker + 2 GUIDs minimum
        const uint8_t* custom = data + off / 8;
        const size_t custom_size = remaining_bits / 8;

        // Find marker pattern
        for (size_t i = 0; i + 5 < custom_size; ++i) {
            if (std::memcmp(custom + i, INTREPID_MARKER, 6) == 0) {
                pkt.has_custom_ext = true;
                // After marker: 16B zeros + 16B char_id + 16B zeros + 16B token
                size_t p = i + 6;
                p += 16; // skip zeros
                if (p + 16 <= custom_size) {
                    std::memcpy(pkt.char_id_raw, custom + p, 16);
                    if (with_strings) pkt.char_id = ue5::guid_to_hex(pkt.char_id_raw);
                    p += 16;
                }
                p += 16; // skip zeros
                if (p + 16 <= custom_size) {
                    std::memcpy(pkt.token_raw, custom + p, 16);
                    if (with_strings) pkt.token = ue5::guid_to_hex(pkt.token_raw);
                }
                break;
            }
        }
    }

    return true;
}

bool parse_echoed_ext(const uint8_t* data, size_t len, uint8_t ext[INTREPID_EXT_SIZE]) {
    const size_t eff_bits = ue5::strip_termination(data, len);
    if (eff_bits < (INTREPID_EXT_OFFSET + INTREPID_EXT_SIZE) * 8) return false;
    std::memcpy(ext, data + INTREPID_EXT_OFFSET, INTREPID_EXT_SIZE);
    return true;
}

void guid_hex(const uint8_t* raw, char out[33]) {
    uint32_t words[4];
    std::memcpy(words, raw, 16);
    std::snprintf(out, 33, "%08x%08x%08x%08x", words[0], words[1], words[2], words[3]);
}

void IntrepidExtData::generate(const uint8_t* char_id_raw, const uint8_t* token_raw,
                               double spawn_x, double spawn_y, double spawn_z, const uint8_t server_data[38]) {
        present = true;

        size_t pos = 0;
        // 22 bytes random server data (replaces marker 6B + zeros 16B)
        std::memcpy(data + pos, server_data, 22); pos += 22;
        // 16 bytes CharID (echoed from Initial)
        std::memcpy(data + pos, char_id_raw, 16); pos += 16;
        // 16 bytes random server data (replaces zeros between CharID/Token)
        std::memcpy(data + pos, server_data + 22, 16); pos += 16;
        // 16 bytes Token (echoed from Initial)
        std::memcpy(data + pos, token_raw, 16); pos += 16;
        // 24 bytes: spawn coordinates (3 doubles, little-endian)
        std::memcpy(data + pos, &spawn_x, 8); pos += 8;
        std::memcpy(data + pos, &spawn_y, 8); pos += 8;
        std::memcpy(data + pos, &spawn_z, 8); pos += 8;
        // total = 22 + 16 + 16 + 16 + 24 = 94
}

size_t build(uint8_t* buf, size_t buf_cap,
             const HandshakePacket& client_pkt,
             PacketType type,
             uint8_t sent_count,
             uint8_t secret_id,
             double timestamp,
             const uint8_t* cookie,
             const IntrepidExtData* ext,
             int trail_pad) {
    std::memset(buf, 0, buf_cap);
    size_t off = 0;

    // ── Header (echo client's values) ───────────────────────────────
    ue5::write_bits(buf, buf_cap, off, client_pkt.magic_header, 32);
    ue5::write_bits(buf, buf_cap, off, client_pkt.session_id, 2);
    ue5::write_bits(buf, buf_cap, off, client_pkt.client_id, 3);
    ue5::write_bits(buf, buf_cap, off, 1, 1);  // HandshakeBit = 1
    ue5::write_bits(buf, buf_cap, off, 0, 1);  // RestartBit = 0

    ue5::write_bits(buf, buf_cap, off, client_pkt.min_version, 8);
    ue5::write_bits(buf, buf_cap, off, client_pkt.cur_version, 8);
    ue5::write_bits(buf, buf_cap, off, type, 8);
    ue5::write_bits(buf, buf_cap, off, sent_count, 8);
    ue5::write_bits(buf, buf_cap, off, client_pkt.network_version, 32);
    ue5::write_bits(buf, buf_cap, off, client_pkt.network_features, 16);

    // ── SecretId ────────────────────────────────────────────────────
    ue5::write_bits(buf, buf_cap, off, secret_id, 1);

    // ── Timestamp (64 bits = double) ────────────────────────────────
    uint64_t ts_raw;
    std::memcpy(&ts_raw, &timestamp, 8);
    ue5::write_bits(buf, buf_cap, off, ts_raw, 64);

    // ── Cookie (20 bytes) ───────────────────────────────────────────
    for (int i = 0; i < COOKIE_SIZE; ++i)
        ue5::write_bits(buf, buf_cap, off, cookie[i], 8);

    // ── Intrepid extension (94 bytes, when present) ─────────────────
    if (ext && ext->present) {
        for (int i = 0; i < INTREPID_EXT_SIZE; ++i)
            ue5::write_bits(buf, buf_cap, off, ext->data[i], 8);
    }

    // ── Trailing random padding ─────────────────────────────────────
    std::mt19937 gen(static_cast<uint32_t>(aoc::util::random_seed64()));
    std::uniform_int_distribution<int> dist(0, 255);
    for (int i = 0; i < trail_pad; ++i)
        ue5::write_bits(buf, buf_cap, off, dist(gen), 8);

    // ── Termination bit ─────────────────────────────────────────────
    return ue5::add_termination(buf, buf_cap, off);
}

}  // namespace ue5_hs
