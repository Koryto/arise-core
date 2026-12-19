// The bit copy (ue5::copy_bits, protocol/wire/bit_copy.h: 56 bits or a byte a step) against the bit-at-a-time loop it
// replaced, byte for byte, on random bit offsets, lengths and contents -- and the two places that now use it,
// BunchWriter::write_bit_range and OutgoingPacketBuilder::append. Monsters, NPCs and every actor emitter write
// through those two, so what they put on the wire must not change by a bit.
//
//   * copy_bits: the reference is the old loop, one ue5::write_bits(.., 1) per source bit, into a buffer that
//     starts as random noise (so "bits outside the range are untouched" is tested, not assumed); offsets 0..70 on
//     both sides, lengths 0..400, and a destination capacity that cuts the run short (the dropped bits still
//     advance the offset).
//   * BunchWriter::write_bit_range: the reference is a second writer fed the old loop (write_bit per bit); same
//     bit_pos, same size, same bytes -- trailing slack included, since data() is read past bit_pos by nobody but
//     the equality here is the stronger claim.
//   * OutgoingPacketBuilder::append: the reference is frame_bunch over the concatenation of the same bunches
//     written bit by bit into one buffer.
//   * frame_bunch (and so every single-bunch packet send_bunch_packet_locked frames): the reference is the old
//     framing, written out here with the bit loop -- prefix, PacketInfo, one write_bits per bunch bit, sentinel,
//     termination -- over random lengths up to kMaxAppendBits and short buffers.
//
// The suite builds with -DNDEBUG, so CHECK aborts in every build.
#include "net/connection/client_state.h"
#include "net/connection/outgoing_packet.h"
#include "net/connection/sc_packet_prefix.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/bit_copy.h"
#include "protocol/wire/ue5_primitives.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using aoc::net::OutgoingPacketBuilder;
using aoc::protocol::emit::BunchWriter;

static int g_checks = 0;
#define CHECK(condition, message)                                             \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

std::mt19937_64 rng(0x5eed0b17c0b1ULL);

std::vector<uint8_t> noise(size_t bytes) {
    std::vector<uint8_t> out(bytes);
    for (auto& b : out) b = static_cast<uint8_t>(rng());
    return out;
}

// The loop copy_bits replaced.
void copy_bits_bitwise(uint8_t* dst, size_t dst_cap, size_t& dst_off, const uint8_t* src, size_t src_off, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const int bit = (src[(src_off + i) >> 3] >> ((src_off + i) & 7)) & 1;
        ue5::write_bits(dst, dst_cap, dst_off, static_cast<uint64_t>(bit), 1);
    }
}

void copy_bits_matches_the_bitwise_loop() {
    for (int round = 0; round < 40000; ++round) {
        const size_t src_off = rng() % 71, dst_off = rng() % 71, n = rng() % 401;
        const auto src = noise((src_off + n + 7) / 8 + 1);
        // Most rounds have room; one in four cuts the run short, anywhere from before it starts to after it ends.
        const size_t room = (dst_off + n + 7) / 8 + 2;
        const size_t cap = rng() % 4 ? room : rng() % (room + 1);
        const auto start = noise(room + 2);
        auto want = start, got = start;
        size_t want_off = dst_off, got_off = dst_off;
        copy_bits_bitwise(want.data(), cap, want_off, src.data(), src_off, n);
        ue5::copy_bits(got.data(), cap, got_off, src.data(), src_off, n);
        CHECK(got_off == want_off && got_off == dst_off + n, "the offset advances by n, dropped bits included");
        CHECK(got == want, "copy_bits writes the bits write_bits wrote and nothing else");
    }
    std::printf("  [ok] copy_bits == the bitwise loop (40000 random runs, noise around them, capacity cuts)\n");
}

void write_bit_range_matches_the_bitwise_writer() {
    for (int round = 0; round < 20000; ++round) {
        BunchWriter got, want;
        // A prefix of random bits and widths, so the range lands at every alignment and the buffer has grown by then.
        const int pieces = static_cast<int>(rng() % 4);
        for (int i = 0; i < pieces; ++i) {
            const int width = 1 + static_cast<int>(rng() % 64);
            const uint64_t value = rng();
            got.write_bits(value, width);
            want.write_bits(value, width);
        }
        const size_t src_off = rng() % 71, n = rng() % (rng() % 8 ? 300 : 5000);
        const auto src = noise((src_off + n + 7) / 8 + 1);
        got.write_bit_range(src.data(), src_off, n);
        for (size_t i = 0; i < n; ++i) want.write_bit((src[(src_off + i) >> 3] >> ((src_off + i) & 7)) & 1);
        // And a field after it, to see it continues at the right bit.
        got.write_bits(0x2a5, 10);
        want.write_bits(0x2a5, 10);
        CHECK(got.bit_pos() == want.bit_pos(), "same bit position");
        CHECK(got.bytes() == want.bytes(), "same bytes, slack included");
    }
    std::printf("  [ok] BunchWriter::write_bit_range == write_bit per bit (20000 random runs)\n");
}

void append_matches_frame_bunch_over_the_bitwise_concatenation() {
    for (int round = 0; round < 3000; ++round) {
        // One to four bunches that fit one packet together (the budget's own limit).
        const int count = 1 + static_cast<int>(rng() % 4);
        std::vector<std::vector<uint8_t>> bunches;
        std::vector<size_t> bits;
        size_t total = 0;
        for (int i = 0; i < count; ++i) {
            const size_t n = 1 + rng() % 2000;
            if (total + n > aoc::net::kMaxAppendBits) break;
            bunches.push_back(noise((n + 7) / 8));
            bits.push_back(n);
            total += n;
        }
        // The reference: the same bits one by one into one blob, framed by frame_bunch's own bitwise loop.
        std::vector<uint8_t> blob((total + 7) / 8 + 1, 0);
        size_t at = 0;
        for (size_t b = 0; b < bunches.size(); ++b)
            for (size_t i = 0; i < bits[b]; ++i)
                ue5::write_bits(blob.data(), blob.size(), at, (bunches[b][i >> 3] >> (i & 7)) & 1, 1);

        ClientState want_cs, got_cs;
        const auto ack = static_cast<uint16_t>(rng() & 0x3fff);
        for (auto* cs : {&want_cs, &got_cs}) {
            cs->magic_header = 0x12345678u;
            cs->session_id = 1;
            cs->client_id_bits = 5;
            cs->in_ack_seq = ack;
            cs->custom_field_captured = true;
        }
        uint8_t want[4096] = {};
        const auto framed = aoc::net::frame_bunch(want, sizeof(want), want_cs, blob.data(), total);
        std::vector<uint8_t> got;
        OutgoingPacketBuilder builder(got_cs, [&](const uint8_t* data, size_t len) {
            got.assign(data, data + len);
            return static_cast<int>(len);
        });
        for (size_t b = 0; b < bunches.size(); ++b) builder.append(bunches[b].data(), bits[b], /*track_chseq=*/false);
        builder.flush();
        CHECK(got.size() == framed.length, "same packet length");
        CHECK(std::equal(got.begin(), got.end(), want), "same packet bytes");
    }
    std::printf("  [ok] OutgoingPacketBuilder::append == frame_bunch over the bitwise concatenation (3000 packets)\n");
}

// frame_bunch as send_bunch_packet_locked built it before copy_bits: the prefix, PacketInfo, one write_bits(.., 1)
// per bunch bit, the AoC sentinel, the termination, then the sequence advance.
aoc::net::FramedPacket frame_bunch_bitwise(uint8_t* buf, size_t cap, ClientState& cs, const uint8_t* bunch,
                                           size_t bunch_bits) {
    size_t off = 0;
    write_sc_packet_prefix(buf, cap, off, cs, /*handshake_bit=*/false);
    ue5::write_bits(buf, cap, off, 1, 1);
    ue5::write_bits(buf, cap, off, 1023, 10);
    ue5::write_bits(buf, cap, off, 0, 1);
    copy_bits_bitwise(buf, cap, off, bunch, 0, bunch_bits);
    ue5::write_bits(buf, cap, off, 1, 1);
    aoc::net::FramedPacket packet;
    packet.length = ue5::add_termination(buf, cap, off);
    packet.sequence = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;
    return packet;
}

void frame_bunch_matches_the_bitwise_framing() {
    for (int round = 0; round < 3000; ++round) {
        // Up to kMaxAppendBits, so a bunch fills the packet; a prefix with and without the AoC custom field, so
        // the bunch starts at more than one bit offset.
        const size_t n = rng() % (aoc::net::kMaxAppendBits + 1);
        const auto bunch = noise(n / 8 + 1);
        ClientState want_cs, got_cs;
        const auto ack = static_cast<uint16_t>(rng() & 0x3fff);
        const auto seq = static_cast<uint16_t>(rng() & ClientState::SEQ_MASK);
        const bool custom = rng() % 2;
        for (auto* cs : {&want_cs, &got_cs}) {
            cs->magic_header = 0x12345678u;
            cs->session_id = 1;
            cs->client_id_bits = 5;
            cs->in_ack_seq = ack;
            cs->out_seq = seq;
            cs->custom_field_captured = custom;
        }
        // One round in eight hands both a buffer too short for the bunch: the dropped bits must match as well.
        const size_t cap = rng() % 8 ? 4096 : rng() % 1100;
        std::vector<uint8_t> want(4096, 0), got(4096, 0);
        const auto w = frame_bunch_bitwise(want.data(), cap, want_cs, bunch.data(), n);
        const auto g = aoc::net::frame_bunch(got.data(), cap, got_cs, bunch.data(), n);
        CHECK(g.length == w.length && g.sequence == w.sequence, "same packet length and sequence");
        CHECK(got_cs.out_seq == want_cs.out_seq, "the sequence advances the same");
        CHECK(got == want, "same packet bytes");
    }
    std::printf("  [ok] frame_bunch == the bitwise framing (3000 packets, short buffers included)\n");
}

}  // namespace

int main() {
    copy_bits_matches_the_bitwise_loop();
    write_bit_range_matches_the_bitwise_writer();
    append_matches_frame_bunch_over_the_bitwise_concatenation();
    frame_bunch_matches_the_bitwise_framing();
    std::printf("test_bit_copy: %d checks passed\n", g_checks);
    return 0;
}
