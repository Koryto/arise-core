// UE5 StatelessConnect handshake parsing, Intrepid extension GUID extraction, and Challenge/Ack construction.
#include "net/connection/ue5_handshake.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

int main() {
    // ── Group 1: Protocol constants and version enums ────────────────────────
    // Wire protocol sizes and UE5 engine handshake version / packet type enums.
    assert(ue5_hs::COOKIE_SIZE == 20);
    assert(ue5_hs::SECRET_SIZE == 64);
    assert(ue5_hs::MAGIC_HEADER_BITS == 32);
    assert(ue5_hs::INTREPID_EXT_SIZE == 94);

    assert(sizeof(ue5_hs::INTREPID_MARKER) == 6);
    assert(ue5_hs::INTREPID_MARKER[0] == 0x7f);
    assert(ue5_hs::INTREPID_MARKER[1] == 0x7f);
    assert(ue5_hs::INTREPID_MARKER[2] == 0x7f);
    assert(ue5_hs::INTREPID_MARKER[3] == 0x7f);
    assert(ue5_hs::INTREPID_MARKER[4] == 0xff);
    assert(ue5_hs::INTREPID_MARKER[5] == 0x7f);

    assert(ue5_hs::HandshakeVersion::Original == 0);
    assert(ue5_hs::HandshakeVersion::Randomized == 1);
    assert(ue5_hs::HandshakeVersion::NetCLVersion == 2);
    assert(ue5_hs::HandshakeVersion::SessionClientId == 3);
    assert(ue5_hs::HandshakeVersion::NetCLUpgradeMessage == 4);
    assert(ue5_hs::HandshakeVersion::Latest == 4);

    assert(ue5_hs::PacketType::Initial == 0);
    assert(ue5_hs::PacketType::Challenge == 1);
    assert(ue5_hs::PacketType::Response == 2);
    assert(ue5_hs::PacketType::Ack == 3);
    assert(ue5_hs::PacketType::Restart == 4);
    assert(ue5_hs::PacketType::RestartResponse == 5);
    assert(ue5_hs::PacketType::VersionUpgrade == 6);

    // ── Group 2: Default states of HandshakePacket and IntrepidExtData ───────
    // HandshakePacket and IntrepidExtData zero-initialize their fields by default.
    ue5_hs::HandshakePacket def_pkt;
    assert(def_pkt.magic_header == 0);
    assert(def_pkt.session_id == 0);
    assert(def_pkt.client_id == 0);
    assert(!def_pkt.is_handshake);
    assert(!def_pkt.restart);
    assert(def_pkt.min_version == 0);
    assert(def_pkt.cur_version == 0);
    assert(def_pkt.packet_type == 0);
    assert(def_pkt.sent_count == 0);
    assert(def_pkt.network_version == 0);
    assert(def_pkt.network_features == 0);
    assert(def_pkt.secret_id == 0);
    assert(def_pkt.timestamp == 0.0);
    for (int i = 0; i < ue5_hs::COOKIE_SIZE; ++i) {
        assert(def_pkt.cookie[i] == 0);
    }
    assert(!def_pkt.has_custom_ext);
    assert(def_pkt.char_id.empty());
    assert(def_pkt.token.empty());

    ue5_hs::IntrepidExtData def_ext;
    assert(!def_ext.present);
    assert(sizeof(def_ext.data) == 94);
    for (int i = 0; i < ue5_hs::INTREPID_EXT_SIZE; ++i) {
        assert(def_ext.data[i] == 0);
    }

    // ── Group 3: Length boundary and early return in parse ───────────────────
    // Packets shorter than 10 bytes are rejected; 10-byte non-handshake packet returns true early.
    ue5_hs::HandshakePacket short_pkt;
    uint8_t short_buf[16] = {};
    assert(!ue5_hs::parse(short_buf, 0, short_pkt));
    assert(!ue5_hs::parse(short_buf, 1, short_pkt));
    assert(!ue5_hs::parse(short_buf, 9, short_pkt));

    size_t non_hs_off = 0;
    ue5::write_bits(short_buf, sizeof(short_buf), non_hs_off, 0x12345678, 32);
    ue5::write_bits(short_buf, sizeof(short_buf), non_hs_off, 2, 2); // session_id = 2
    ue5::write_bits(short_buf, sizeof(short_buf), non_hs_off, 5, 3); // client_id = 5
    ue5::write_bits(short_buf, sizeof(short_buf), non_hs_off, 0, 1); // is_handshake = 0 (game data)
    ue5_hs::HandshakePacket game_pkt;
    assert(ue5_hs::parse(short_buf, 10, game_pkt));
    assert(game_pkt.magic_header == 0x12345678);
    assert(game_pkt.session_id == 2);
    assert(game_pkt.client_id == 5);
    assert(!game_pkt.is_handshake);
    assert(game_pkt.min_version == 0); // subsequent handshake fields unparsed

    // ── Group 4: Well-formed Initial packet parsing ──────────────────────────
    // A well-formed client Initial packet populates every HandshakePacket field and extracts GUIDs.
    uint8_t init_buf[256] = {};
    size_t init_off = 0;

    const uint32_t expected_magic = 0x500c7696; // AOC MagicHeader (32 bits)
    const uint8_t expected_session_id = 3;      // 2 bits (range 0..3)
    const uint8_t expected_client_id = 7;       // 3 bits (range 0..7)
    const uint8_t expected_min_ver = ue5_hs::HandshakeVersion::SessionClientId; // 3
    const uint8_t expected_cur_ver = ue5_hs::HandshakeVersion::Latest;          // 4
    const uint8_t expected_pkt_type = ue5_hs::PacketType::Initial;              // 0
    const uint8_t expected_sent_cnt = 1;        // 8 bits
    const uint32_t expected_net_ver = 0xa42f624e; // NetworkVersion from 2026-02-18 capture
    const uint16_t expected_features = 0x0001;  // 16 bits
    const uint8_t expected_secret_id = 1;       // 1 bit
    const double expected_timestamp = 307936.5; // double (64 bits)

    const uint8_t expected_cookie[ue5_hs::COOKIE_SIZE] = {
        0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
        0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
        0x20, 0x21, 0x22, 0x23
    };

    const uint8_t expected_char_id[16] = {
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
        0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe
    };
    const uint8_t expected_token[16] = {
        0xca, 0xfe, 0xba, 0xbe, 0xde, 0xad, 0xbe, 0xef,
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08
    };

    // Standard UE5 header fields (bits 0..343 = 43 bytes)
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_magic, 32);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_session_id, 2);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_client_id, 3);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, 1, 1); // is_handshake = 1
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, 0, 1); // restart = 0
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_min_ver, 8);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_cur_ver, 8);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_pkt_type, 8);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_sent_cnt, 8);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_net_ver, 32);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_features, 16);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_secret_id, 1);

    uint64_t ts_raw = 0;
    std::memcpy(&ts_raw, &expected_timestamp, 8);
    ue5::write_bits(init_buf, sizeof(init_buf), init_off, ts_raw, 64);

    for (int i = 0; i < ue5_hs::COOKIE_SIZE; ++i) {
        ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_cookie[i], 8);
    }
    assert(init_off == 344); // exactly 43 bytes

    // Client Initial Intrepid extension:
    // marker (6B) + 16B zeros + 16B char_id + 16B zeros + 16B token = 70 bytes
    for (int i = 0; i < 6; ++i) {
        ue5::write_bits(init_buf, sizeof(init_buf), init_off, ue5_hs::INTREPID_MARKER[i], 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(init_buf, sizeof(init_buf), init_off, 0x00, 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_char_id[i], 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(init_buf, sizeof(init_buf), init_off, 0x00, 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(init_buf, sizeof(init_buf), init_off, expected_token[i], 8);
    }
    assert(init_off == 344 + 70 * 8); // 904 bits = 113 bytes

    size_t init_len = ue5::add_termination(init_buf, sizeof(init_buf), init_off);
    assert(init_len == 114); // 113 data bytes + 1 termination byte

    ue5_hs::HandshakePacket init_pkt;
    assert(ue5_hs::parse(init_buf, init_len, init_pkt));

    // Parsed fields match hand-traced values.
    assert(init_pkt.magic_header == expected_magic);
    assert(init_pkt.session_id == expected_session_id);
    assert(init_pkt.client_id == expected_client_id);
    assert(init_pkt.is_handshake);
    assert(!init_pkt.restart);
    assert(init_pkt.min_version == expected_min_ver);
    assert(init_pkt.cur_version == expected_cur_ver);
    assert(init_pkt.packet_type == expected_pkt_type);
    assert(init_pkt.sent_count == expected_sent_cnt);
    assert(init_pkt.network_version == expected_net_ver);
    assert(init_pkt.network_features == expected_features);
    assert(init_pkt.secret_id == expected_secret_id);
    assert(init_pkt.timestamp == expected_timestamp);
    assert(std::memcmp(init_pkt.cookie, expected_cookie, ue5_hs::COOKIE_SIZE) == 0);

    // Intrepid extension returns CharID and Token both as raw bytes and 32-character hex GUIDs.
    assert(init_pkt.has_custom_ext);
    assert(std::memcmp(init_pkt.char_id_raw, expected_char_id, 16) == 0);
    assert(std::memcmp(init_pkt.token_raw, expected_token, 16) == 0);
    assert(init_pkt.char_id.size() == 32);
    assert(init_pkt.token.size() == 32);
    assert(init_pkt.char_id == "67452301efcdab8976543210fedcba98");
    assert(init_pkt.token == "bebafecaefbeadde0403020108070605");
    assert(init_pkt.char_id == ue5::guid_to_hex(expected_char_id));
    assert(init_pkt.token == ue5::guid_to_hex(expected_token));

    // ── Group 5: Parser branches (restart bit, secret_id 0, marker offset) ───
    // Parsing correctly handles restart=1, secret_id=0, and marker preceded by padding bytes.
    uint8_t var_buf[256] = {};
    size_t var_off = 0;
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, expected_magic, 32);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0, 2);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0, 3);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 1, 1); // is_handshake = 1
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 1, 1); // restart = 1
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 1, 8);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 2, 8);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, ue5_hs::PacketType::Response, 8);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 5, 8);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0x11223344, 32);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0x5566, 16);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0, 1); // secret_id = 0

    double var_ts = 999.0;
    uint64_t var_ts_raw = 0;
    std::memcpy(&var_ts_raw, &var_ts, 8);
    ue5::write_bits(var_buf, sizeof(var_buf), var_off, var_ts_raw, 64);
    for (int i = 0; i < ue5_hs::COOKIE_SIZE; ++i) {
        ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0xaa, 8);
    }
    assert(var_off == 344);

    // 4 prefix bytes before INTREPID_MARKER (exercises search loop with offset i > 0)
    for (int i = 0; i < 4; ++i) {
        ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0x11 * (i + 1), 8);
    }
    for (int i = 0; i < 6; ++i) {
        ue5::write_bits(var_buf, sizeof(var_buf), var_off, ue5_hs::INTREPID_MARKER[i], 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0x00, 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(var_buf, sizeof(var_buf), var_off, expected_char_id[i], 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(var_buf, sizeof(var_buf), var_off, 0x00, 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(var_buf, sizeof(var_buf), var_off, expected_token[i], 8);
    }

    size_t var_len = ue5::add_termination(var_buf, sizeof(var_buf), var_off);
    ue5_hs::HandshakePacket var_pkt;
    assert(ue5_hs::parse(var_buf, var_len, var_pkt));
    assert(var_pkt.restart);
    assert(var_pkt.secret_id == 0);
    assert(var_pkt.packet_type == ue5_hs::PacketType::Response);
    assert(var_pkt.has_custom_ext);
    assert(std::memcmp(var_pkt.char_id_raw, expected_char_id, 16) == 0);
    assert(std::memcmp(var_pkt.token_raw, expected_token, 16) == 0);

    // ── Group 6: Parser edge cases: insufficient remaining bits, corrupt marker, truncated token ──
    // Custom extension requires at least 304 remaining bits (38 bytes: marker 6B + 2 GUIDs 32B).
    uint8_t short_ext_buf[128] = {};   // 344 + 296 bits and the termination: 81 bytes, which a 64-byte buffer does not hold
    size_t short_ext_off = 0;
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, expected_magic, 32);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 2);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 3);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 1, 1);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 1);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 1, 8);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 1, 8);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 8);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 8);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 32);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 16);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 1);
    ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 64);
    for (int i = 0; i < ue5_hs::COOKIE_SIZE; ++i) {
        ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0, 8);
    }
    assert(short_ext_off == 344);
    // Write 37 bytes (296 bits < 304 minimum):
    for (int i = 0; i < 37; ++i) {
        ue5::write_bits(short_ext_buf, sizeof(short_ext_buf), short_ext_off, 0x7f, 8);
    }
    size_t short_ext_len = ue5::add_termination(short_ext_buf, sizeof(short_ext_buf), short_ext_off);
    ue5_hs::HandshakePacket short_ext_pkt;
    assert(ue5_hs::parse(short_ext_buf, short_ext_len, short_ext_pkt));
    assert(!short_ext_pkt.has_custom_ext);

    // Corrupted marker byte leaves has_custom_ext false.
    uint8_t corrupt_buf[256] = {};
    std::memcpy(corrupt_buf, init_buf, init_len);
    // Byte 43 + 4 is 5th marker byte (should be 0xff, change to 0x00)
    corrupt_buf[43 + 4] = 0x00;
    ue5_hs::HandshakePacket corrupt_pkt;
    assert(ue5_hs::parse(corrupt_buf, init_len, corrupt_pkt));
    assert(!corrupt_pkt.has_custom_ext);
    assert(corrupt_pkt.char_id.empty());
    assert(corrupt_pkt.token.empty());

    // Truncated custom extension (marker + 16B zeros + 16B char_id = 38B, exactly 304 bits):
    // reads CharID successfully while leaving Token empty.
    uint8_t trunc_buf[128] = {};
    size_t trunc_off = 0;
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, expected_magic, 32);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 2);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 3);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 1, 1);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 1);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 1, 8);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 1, 8);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 8);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 8);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 32);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 16);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 1);
    ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 64);
    for (int i = 0; i < ue5_hs::COOKIE_SIZE; ++i) {
        ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0, 8);
    }
    // Exactly 38 bytes of custom data (6 marker + 16 zeros + 16 char_id)
    for (int i = 0; i < 6; ++i) {
        ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, ue5_hs::INTREPID_MARKER[i], 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, 0x00, 8);
    }
    for (int i = 0; i < 16; ++i) {
        ue5::write_bits(trunc_buf, sizeof(trunc_buf), trunc_off, expected_char_id[i], 8);
    }
    assert(trunc_off == 344 + 38 * 8);
    size_t trunc_len = ue5::add_termination(trunc_buf, sizeof(trunc_buf), trunc_off);
    ue5_hs::HandshakePacket trunc_pkt;
    assert(ue5_hs::parse(trunc_buf, trunc_len, trunc_pkt));
    assert(trunc_pkt.has_custom_ext);
    assert(std::memcmp(trunc_pkt.char_id_raw, expected_char_id, 16) == 0);
    assert(trunc_pkt.char_id == ue5::guid_to_hex(expected_char_id));
    assert(trunc_pkt.token.empty());

    // ── Group 7: IntrepidExtData::generate structure and offsets ────────────
    // generate() marks extension present and populates 94 bytes at structured offsets.
    ue5_hs::IntrepidExtData ext;
    const double spawn_x = -777664.5; // lyneth spawn X coordinate (ue5_handshake.h:157)
    const double spawn_y =  616578.7; // lyneth spawn Y coordinate
    const double spawn_z =   15952.0; // lyneth spawn Z coordinate
    uint8_t server_data[38];
    for (int i = 0; i < 38; ++i) server_data[i] = static_cast<uint8_t>(0xA0 + i);
    ext.generate(expected_char_id, expected_token, spawn_x, spawn_y, spawn_z, server_data);

    assert(ext.present);
    assert(sizeof(ext.data) == ue5_hs::INTREPID_EXT_SIZE);
    assert(ue5_hs::INTREPID_EXT_SIZE == 94); // 22 + 16 + 16 + 16 + 24

    // The server data fills +0..+21 and +38..+53 (the first six bytes are the custom field).
    assert(std::memcmp(ext.data, server_data, 22) == 0);
    assert(std::memcmp(ext.data + 38, server_data + 22, 16) == 0);

    // Echoed CharID sits at offset 22 (+22..+37, 16 bytes).
    assert(std::memcmp(ext.data + 22, expected_char_id, 16) == 0);

    // Echoed Token sits at offset 54 (+54..+69, 16 bytes).
    assert(std::memcmp(ext.data + 54, expected_token, 16) == 0);

    // Spawn coordinates sit at offset 70 (+70..+93, 3 little-endian doubles).
    double read_x = 0, read_y = 0, read_z = 0;
    std::memcpy(&read_x, ext.data + 70, sizeof(double));
    std::memcpy(&read_y, ext.data + 78, sizeof(double));
    std::memcpy(&read_z, ext.data + 86, sizeof(double));
    assert(read_x == spawn_x);
    assert(read_y == spawn_y);
    assert(read_z == spawn_z);

    // ── Group 8: build Challenge packet (153 bytes with extension) ──────────
    // Challenge size: 43 header + 94 ext + 15 trail_pad + 1 term = 153 bytes.
    ue5_hs::HandshakePacket client_pkt;
    client_pkt.magic_header = expected_magic;
    client_pkt.session_id = 1;
    client_pkt.client_id = 2;
    client_pkt.min_version = ue5_hs::HandshakeVersion::SessionClientId;
    client_pkt.cur_version = ue5_hs::HandshakeVersion::Latest;
    client_pkt.network_version = expected_net_ver;
    client_pkt.network_features = 0;

    uint8_t ch_buf[512] = {};
    const uint8_t ch_sent_count = 1;
    const uint8_t ch_secret_id = 1;
    const double ch_timestamp = 12345.678;
    size_t ch_len = ue5_hs::build(ch_buf, sizeof(ch_buf), client_pkt,
                                  ue5_hs::Challenge, ch_sent_count, ch_secret_id,
                                  ch_timestamp, expected_cookie, &ext, 15);
    assert(ch_len == 153); // citation: ue5_handshake.h line 128

    // Read back Challenge bit by bit with ue5 primitives.
    size_t ch_at = 0;
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 32) == expected_magic);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 2) == 1);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 3) == 2);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 1) == 1); // HandshakeBit = 1
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 1) == 0); // RestartBit = 0
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 8) == client_pkt.min_version);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 8) == client_pkt.cur_version);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 8) == ue5_hs::Challenge);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 8) == ch_sent_count);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 32) == expected_net_ver);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 16) == 0);
    assert(ue5::read_bits(ch_buf, ch_len, ch_at, 1) == ch_secret_id);
    uint64_t ch_ts_raw = ue5::read_bits(ch_buf, ch_len, ch_at, 64);
    double ch_ts_read = 0;
    std::memcpy(&ch_ts_read, &ch_ts_raw, 8);
    assert(ch_ts_read == ch_timestamp);
    for (int i = 0; i < ue5_hs::COOKIE_SIZE; ++i) {
        assert(ue5::read_bits(ch_buf, ch_len, ch_at, 8) == expected_cookie[i]);
    }
    assert(ch_at == 344); // 43 bytes of standard UE5 header

    // Echoed CharID, Token and coordinates sit at specified positions in Challenge.
    assert(std::memcmp(ch_buf + 43 + 22, expected_char_id, 16) == 0); // CharID at byte 65
    assert(std::memcmp(ch_buf + 43 + 54, expected_token, 16) == 0);   // Token at byte 97
    double ch_sx = 0, ch_sy = 0, ch_sz = 0;
    std::memcpy(&ch_sx, ch_buf + 43 + 70, 8);
    std::memcpy(&ch_sy, ch_buf + 43 + 78, 8);
    std::memcpy(&ch_sz, ch_buf + 43 + 86, 8);
    assert(ch_sx == spawn_x);
    assert(ch_sy == spawn_y);
    assert(ch_sz == spawn_z);

    ch_at += (94 + 15) * 8;
    size_t ch_eff_bits = ue5::strip_termination(ch_buf, ch_len);
    assert(ch_at == ch_eff_bits);
    assert(ch_eff_bits == (43 + 94 + 15) * 8); // 1216 bits

    // ── Group 9: build Ack packet (147 bytes with extension) ────────────────
    // Ack size: 43 header + 94 ext + 9 trail_pad + 1 term = 147 bytes.
    uint8_t ack_buf[512] = {};
    const uint8_t ack_sent_count = 2;
    const double ack_timestamp = -1.0; // -1.0 signals handshake complete
    size_t ack_len = ue5_hs::build(ack_buf, sizeof(ack_buf), client_pkt,
                                   ue5_hs::Ack, ack_sent_count, ch_secret_id,
                                   ack_timestamp, expected_cookie, &ext, 9);
    assert(ack_len == 147); // citation: ue5_handshake.h line 129

    // Read back Ack bit by bit with ue5 primitives.
    size_t ack_at = 0;
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 32) == expected_magic);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 2) == 1);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 3) == 2);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 1) == 1); // HandshakeBit = 1
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 1) == 0); // RestartBit = 0
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 8) == client_pkt.min_version);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 8) == client_pkt.cur_version);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 8) == ue5_hs::Ack);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 8) == ack_sent_count);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 32) == expected_net_ver);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 16) == 0);
    assert(ue5::read_bits(ack_buf, ack_len, ack_at, 1) == ch_secret_id);
    uint64_t ack_ts_raw = ue5::read_bits(ack_buf, ack_len, ack_at, 64);
    double ack_ts_read = 0;
    std::memcpy(&ack_ts_read, &ack_ts_raw, 8);
    assert(ack_ts_read == ack_timestamp);
    for (int i = 0; i < ue5_hs::COOKIE_SIZE; ++i) {
        assert(ue5::read_bits(ack_buf, ack_len, ack_at, 8) == expected_cookie[i]);
    }
    assert(ack_at == 344);

    assert(std::memcmp(ack_buf + 43 + 22, expected_char_id, 16) == 0);
    assert(std::memcmp(ack_buf + 43 + 54, expected_token, 16) == 0);
    double ack_sx = 0, ack_sy = 0, ack_sz = 0;
    std::memcpy(&ack_sx, ack_buf + 43 + 70, 8);
    std::memcpy(&ack_sy, ack_buf + 43 + 78, 8);
    std::memcpy(&ack_sz, ack_buf + 43 + 86, 8);
    assert(ack_sx == spawn_x);
    assert(ack_sy == spawn_y);
    assert(ack_sz == spawn_z);

    ack_at += (94 + 9) * 8;
    size_t ack_eff_bits = ue5::strip_termination(ack_buf, ack_len);
    assert(ack_at == ack_eff_bits);
    assert(ack_eff_bits == (43 + 94 + 9) * 8); // 1168 bits

    // ── Group 10: build fallback without extension (72 bytes) ───────────────
    // When ext is null or not present, falls back to 28 random bytes (72 bytes total).
    uint8_t fb_null_buf[512] = {};
    size_t fb_null_len = ue5_hs::build(fb_null_buf, sizeof(fb_null_buf), client_pkt,
                                       ue5_hs::Challenge, ch_sent_count, ch_secret_id,
                                       ch_timestamp, expected_cookie, nullptr, 28);
    assert(fb_null_len == 72); // citation: ue5_handshake.h line 131
    assert(ue5::strip_termination(fb_null_buf, fb_null_len) == (43 + 28) * 8);

    ue5_hs::IntrepidExtData unpres_ext;
    unpres_ext.present = false;
    uint8_t fb_unpres_buf[512] = {};
    size_t fb_unpres_len = ue5_hs::build(fb_unpres_buf, sizeof(fb_unpres_buf), client_pkt,
                                         ue5_hs::Challenge, ch_sent_count, ch_secret_id,
                                         ch_timestamp, expected_cookie, &unpres_ext, 28);
    assert(fb_unpres_len == 72);
    assert(ue5::strip_termination(fb_unpres_buf, fb_unpres_len) == (43 + 28) * 8);

    // ── Group 11: Round-trip: parse decodes packets produced by build ────────
    // parse successfully round-trips Challenge and Ack packets produced by build,
    // and cookies agree across the exchange.
    ue5_hs::HandshakePacket parsed_ch;
    assert(ue5_hs::parse(ch_buf, ch_len, parsed_ch));
    assert(parsed_ch.magic_header == client_pkt.magic_header);
    assert(parsed_ch.session_id == client_pkt.session_id);
    assert(parsed_ch.client_id == client_pkt.client_id);
    assert(parsed_ch.is_handshake);
    assert(!parsed_ch.restart);
    assert(parsed_ch.min_version == client_pkt.min_version);
    assert(parsed_ch.cur_version == client_pkt.cur_version);
    assert(parsed_ch.packet_type == ue5_hs::Challenge);
    assert(parsed_ch.sent_count == ch_sent_count);
    assert(parsed_ch.network_version == client_pkt.network_version);
    assert(parsed_ch.network_features == client_pkt.network_features);
    assert(parsed_ch.secret_id == ch_secret_id);
    assert(parsed_ch.timestamp == ch_timestamp);
    assert(std::memcmp(parsed_ch.cookie, expected_cookie, ue5_hs::COOKIE_SIZE) == 0);

    ue5_hs::HandshakePacket parsed_ack;
    assert(ue5_hs::parse(ack_buf, ack_len, parsed_ack));
    assert(std::memcmp(parsed_ack.cookie, parsed_ch.cookie, ue5_hs::COOKIE_SIZE) == 0);
    assert(parsed_ack.timestamp == ack_timestamp);
    assert(parsed_ack.packet_type == ue5_hs::Ack);

    std::cout << "ue5 handshake: 153B Challenge, 147B Ack, 72B fallback, Initial parse and Intrepid extension ok\n";
    return 0;
}
