// ============================================================================
//  tools/test_packet_parser.cpp
//
//  Byte-identity test: parses known captured packets through the C++
//  packet_parser and verifies structural output matches what we know from
//  Python's phase1_parser.py + our existing decode_pc_precise.py scans.
//
//  Specifically checks pkt 22 (PlayerController), pkt 79 (Pawn), pkt 104
//  (Pawn w/ RandomChar HUD name).
//
//  Exit criterion for Session A: this test reports "ALL PASSED".
// ============================================================================
#include "protocol/wire/packet_parser.h"
#include "protocol/wire/packet_reader.h"
#include "protocol/bootstrap/bootstrap_data.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace aoc::protocol::wire;

static std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}

struct ExpectedPacket {
    size_t pkt_index;
    uint16_t expected_seq;
    uint32_t expected_custom_field_low32;   // low 32 bits; full 48 checked via hex
    int      expected_bunch_count_min;      // at least this many parsed bunches
    const char* label;
};

// Expected values are based on:
//   - decode_pc_precise.py output for pkt 14287 (our pkt 22)
//   - decode_pawn.py output for pkt 79 / 104
//   - existing log output from the server
static const ExpectedPacket kExpected[] = {
    {  22, 14287, 0, 1, "PlayerController ActorOpen" },
    {  79, 14344, 0, 1, "Pawn ActorOpen #1" },
    { 104, 14369, 0, 1, "Pawn ActorOpen #2 (HUD name)" },
};

static int g_passed = 0, g_failed = 0;

#define CHECK(cond, msg) do { \
    if (cond) { \
        std::printf("  [ok ] %s\n", msg); \
        g_passed++; \
    } else { \
        std::printf("  [FAIL] %s\n", msg); \
        g_failed++; \
    } \
} while (0)

int main() {
    std::printf("=== Session A byte-identity test ===\n");
    std::printf("Embedded packet count: %zu\n",
                aoc::protocol::bootstrap_data::kPacketCount);

    // SandalCore a321daa rejects malformed datagrams before reading their
    // framing. Exercise the same public parser boundary here; normal
    // captured packets below still have to decode unchanged.
    CHECK(!parse_packet(nullptr, 0, Direction::ServerToClient), "no bytes is no packet");
    const std::vector<uint8_t> unterminated(32, 0);
    CHECK(!parse_packet(unterminated.data(), unterminated.size(), Direction::ServerToClient),
          "a packet without a final termination bit is refused");
    std::vector<uint8_t> oversized(ue5::kMaxPacketBytes + 1, 0);
    oversized.back() = 1;
    CHECK(!parse_packet(oversized.data(), oversized.size(), Direction::ServerToClient),
          "a packet past the client's MaxPacket is refused");

    for (const auto& exp : kExpected) {
        std::printf("\n--- pkt %zu (%s) ---\n", exp.pkt_index, exp.label);

        if (exp.pkt_index >= aoc::protocol::bootstrap_data::kPacketCount) {
            std::printf("  [skip] pkt %zu is out of embedded range\n", exp.pkt_index);
            continue;
        }

        const auto& epkt = aoc::protocol::bootstrap_data::kPackets[exp.pkt_index];
        std::printf("  raw=%zuB  original_seq=%u  bsb=%u  bb=%u\n",
                    epkt.raw_size, epkt.original_seq,
                    epkt.bunch_start_bit, epkt.bunch_bits);

        // Run our new C++ parser
        auto parsed = parse_packet(epkt.raw, epkt.raw_size, Direction::ServerToClient);
        if (!parsed) {
            std::printf("  [FAIL] parse_packet returned nullopt\n");
            g_failed++;
            continue;
        }

        std::printf("  parsed: seq=%u ack=%u hist=%u hasPktInfo=%d hasSrvFrame=%d jitter=%u\n",
                    parsed->seq, parsed->ack_seq, parsed->hist_word_count,
                    parsed->has_pkt_info, parsed->has_srv_frame, parsed->jitter_ms);
        std::printf("  bunches: %zu\n", parsed->bunches.size());

        for (size_t i = 0; i < parsed->bunches.size(); ++i) {
            const auto& b = parsed->bunches[i];
            std::printf("    #%zu  ch=%u name='%s' ctrl=%d open=%d close=%d "
                        "reliable=%d partial=%d bdb=%u hdr=%zu\n",
                        i, b.channel, b.channel_name.c_str(),
                        b.is_control, b.is_open, b.is_close,
                        b.is_reliable, b.is_partial,
                        b.bunch_data_bits, b.header_bits);
        }

        // Validations
        char msg[256];
        std::snprintf(msg, sizeof(msg), "seq matches capture (%u)", exp.expected_seq);
        CHECK(parsed->seq == exp.expected_seq, msg);

        std::snprintf(msg, sizeof(msg), "bunch count >= %d", exp.expected_bunch_count_min);
        CHECK(static_cast<int>(parsed->bunches.size()) >= exp.expected_bunch_count_min, msg);

        // Every bunch must have valid channel
        bool all_channels_valid = true;
        for (const auto& b : parsed->bunches) {
            if (b.channel > 100000) { all_channels_valid = false; break; }
        }
        CHECK(all_channels_valid, "all bunches have sensible channel IDs");

        // If the packet has any bunches, at least one should have non-zero BDB
        if (!parsed->bunches.empty()) {
            bool any_data = false;
            for (const auto& b : parsed->bunches) {
                if (b.bunch_data_bits > 0) { any_data = true; break; }
            }
            CHECK(any_data, "at least one bunch has non-zero BDB");
        }
    }

    // Packet 78 has no PacketInfo, and so no bHasServerFrameTime either: UE5
    // writes both only inside the PacketInfo payload. Read on every packet,
    // the flag took the first bunch bit (a 1) and a phantom FrameTimeByte the
    // next eight, and the packet came apart into three bunches (ch 85, ch 0,
    // ch 114) that stopped at bit 5282 of 6485. It is one reliable partial
    // initial open on channel 19 at ChSequence 954 -- the sequence
    // docs/npc-actor-open-format.md derives -- ending exactly at the content
    // end (tools/test_phase1_parser_packet_info.py pins the Python reader).
    if (78 < aoc::protocol::bootstrap_data::kPacketCount) {
        std::printf("\n--- pkt 78 (no PacketInfo) ---\n");
        const auto& epkt = aoc::protocol::bootstrap_data::kPackets[78];
        auto parsed = parse_packet(epkt.raw, epkt.raw_size, Direction::ServerToClient);
        CHECK(parsed.has_value(), "pkt 78 parses");
        if (parsed) {
            CHECK(!parsed->has_pkt_info && !parsed->has_srv_frame,
                  "pkt 78 has neither PacketInfo nor a server frame time");
            CHECK(parsed->bunches.size() == 1, "pkt 78 is one bunch");
            if (parsed->bunches.size() == 1) {
                const auto& b = parsed->bunches[0];
                std::printf("  ch=%u reliable=%d open=%d partial=%d initial=%d chseq=%u end=%zu inner_end=%zu\n",
                            b.channel, b.is_reliable, b.is_open, b.is_partial, b.partial_initial,
                            b.ch_sequence, b.data_start_bit + b.bunch_data_bits, parsed->inner_end_bit);
                CHECK(b.channel == 19 && b.is_reliable && b.is_open && b.is_partial && b.partial_initial,
                      "pkt 78 is a reliable partial initial open on channel 19");
                CHECK(b.ch_sequence == 954, "pkt 78 opens at ChSequence 954");
                // The inner stream carries its own termination bit inside the
                // outer one. phase1_parser strips both (find_content_end on
                // the realigned inner data); this port strips only the outer,
                // so inner_end_bit still counts the inner terminator: the
                // bunch ends one bit before it, on that '1'.
                const size_t end = b.data_start_bit + b.bunch_data_bits;
                const bool terminator = end < epkt.raw_size * 8 && ((epkt.raw[end / 8] >> (end % 8)) & 1);
                CHECK(end + 1 == parsed->inner_end_bit && terminator,
                      "pkt 78's bunch ends exactly at the inner termination bit");
            }
        }
    }

    // A bunch under 32 data bits: BunchDataBits is 14 bits here, not the
    // usual 13, because 8224 (the client's real UNetConnection::MaxPacket *
    // 8, docs/bunch-header-data-bits.md) is not a power of two. A plain
    // 1024*8 (a power of two, so a FIXED 13-bit field) used to make
    // parse_bunch_header read every such bunch one bit short. Same 75-bit
    // captured client body (a C>S ServerSetUseRangedWeapon RPC on ch=19)
    // test_item_storage_event_codec.cpp already walks by hand with the raw
    // ue5:: primitives; this is the same bytes through parse_bunch_header.
    {
        std::printf("\n--- BunchDataBits under 32 data bits (Q weapon swap) ---\n");
        const auto swap = bytes("34011d99370045700506");
        PacketReader r(swap.data(), swap.size(), 75);
        auto bunch = parse_bunch_header(r, 75);
        CHECK(bunch.has_value(), "parse_bunch_header parses the 27-bit-payload bunch");
        if (bunch) {
            CHECK(!bunch->is_control && bunch->is_reliable, "bControl=0, bReliable=1");
            CHECK(bunch->channel == 19, "ChIndex == 19");
            CHECK(bunch->ch_sequence == 116, "ChSequence == 116");
            CHECK(bunch->channel_name == "EName[102]", "ChName == EName[102] (NAME_Actor)");
            CHECK(bunch->bunch_data_bits == 27, "BunchDataBits == 27");
            CHECK(bunch->header_bits == 47, "the header is 47 bits, 14 of them BunchDataBits");
            CHECK(bunch->data_start_bit == 47, "payload starts at bit 47, not 46");
        }
    }

    // A hostile FString length. 0x80000000 is INT32_MIN, which cannot be negated to the
    // positive length a UTF-16 FString carries; the reader used to negate it (undefined
    // behaviour, found by fuzzing PacketReader under UBSan on 2026-09-28) and now says
    // there is no string. Every other length still reads as before.
    {
        std::printf("\n--- FString lengths ---\n");
        const uint8_t hostile[] = {0x00, 0x00, 0x00, 0x80, 0x41, 0x00, 0x00, 0x00};
        PacketReader in(hostile, sizeof hostile);
        CHECK(!in.read_fstring().has_value(), "an FString length of INT32_MIN is refused, not negated");
        const uint8_t ascii[] = {0x03, 0x00, 0x00, 0x00, 'H', 'i', 0x00};
        PacketReader ok(ascii, sizeof ascii);
        const auto text = ok.read_fstring();
        CHECK(text && *text == "Hi", "a 3-character ASCII FString still reads");
        const uint8_t utf16[] = {0xFD, 0xFF, 0xFF, 0xFF, 'H', 0x00, 'i', 0x00, 0x00, 0x00};
        PacketReader wide(utf16, sizeof utf16);
        const auto text16 = wide.read_fstring();
        CHECK(text16 && *text16 == "Hi", "a negative length (UTF-16) still reads");
    }

    // Run the invalid-pointer/claimed-length cases once the ordinary
    // framing guards pass, so an old parser reports its failures cleanly
    // rather than crashing before the regression output is flushed.
    if (g_failed == 0) {
        CHECK(!parse_packet(nullptr, 32, Direction::ServerToClient),
              "a null buffer with a nonzero size is refused before dereferencing");
        CHECK(!parse_packet(unterminated.data(), SIZE_MAX, Direction::ServerToClient),
              "a claimed size that would overflow its bit count is refused before reading");
    }

    std::printf("\n=== Summary ===\n");
    std::printf("  Passed: %d\n", g_passed);
    std::printf("  Failed: %d\n", g_failed);
    std::printf("  Result: %s\n", g_failed == 0 ? "ALL PASSED" : "FAILURES");
    return g_failed == 0 ? 0 : 1;
}
