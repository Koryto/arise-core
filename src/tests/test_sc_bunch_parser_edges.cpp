// Edge cases, boundary values, refusals, and bit-level round trips for S>C bunch parser.
#include "net/connection/sc_bunch_parser.h"

#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/packet_parser.h"
#include "protocol/wire/ue5_primitives.h"

#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct BunchSpec {
    bool is_control = false;
    bool is_open = false;
    bool is_close = false;
    uint32_t close_reason = 0;
    bool is_paused = false;
    bool is_reliable = false;
    uint32_t channel = 0;
    bool has_exports = false;
    bool has_guids = false;
    bool is_partial = false;
    uint32_t ch_sequence = 0;
    bool partial_initial = false;
    bool partial_has_comp_export = false;
    bool partial_final = false;
    bool ch_name_hardcoded = true;
    uint32_t ch_name_ename_index = 0;
    std::string ch_name_fstring;
    int32_t ch_name_number = 0;
    uint32_t bunch_data_bits = 0;
    std::vector<uint8_t> payload;
};

void encode_bunch(aoc::protocol::emit::BunchWriter& w, const BunchSpec& p) {
    w.write_bit(p.is_control ? 1 : 0);
    if (p.is_control) {
        w.write_bit(p.is_open ? 1 : 0);
        w.write_bit(p.is_close ? 1 : 0);
        if (p.is_close) {
            w.write_serialize_int(p.close_reason, 15);
        }
    }
    w.write_bit(p.is_paused ? 1 : 0);
    w.write_bit(p.is_reliable ? 1 : 0);
    w.write_sip(p.channel);
    w.write_bit(p.has_exports ? 1 : 0);
    w.write_bit(p.has_guids ? 1 : 0);
    w.write_bit(p.is_partial ? 1 : 0);
    if (p.is_reliable) {
        w.write_serialize_int(p.ch_sequence, aoc::protocol::wire::MAX_CHSEQ);
    }
    if (p.is_partial) {
        w.write_bit(p.partial_initial ? 1 : 0);
        w.write_bit(p.partial_has_comp_export ? 1 : 0);
        w.write_bit(p.partial_final ? 1 : 0);
    }
    if (p.is_reliable || (p.is_control && p.is_open)) {
        if (p.ch_name_hardcoded) {
            w.write_bit(1);
            w.write_sip(p.ch_name_ename_index);
        } else {
            w.write_fname_string(p.ch_name_fstring, p.ch_name_number);
        }
    }
    w.write_serialize_int(p.bunch_data_bits, ::ue5::kBunchDataBitsMax);
    for (size_t i = 0; i < p.bunch_data_bits; ++i) {
        uint8_t byte = (i / 8 < p.payload.size()) ? p.payload[i / 8] : 0;
        int bit = (byte >> (i % 8)) & 1;
        w.write_bit(bit);
    }
}

void test_bunch_kind_name() {
    // Each BunchKind enum value maps to its exact string representation.
    assert(std::string(aoc::bunch_kind_name(aoc::BunchKind::Control)) == "Control");
    assert(std::string(aoc::bunch_kind_name(aoc::BunchKind::ActorOpen)) == "ActorOpen");
    assert(std::string(aoc::bunch_kind_name(aoc::BunchKind::ActorClose)) == "ActorClose");
    assert(std::string(aoc::bunch_kind_name(aoc::BunchKind::GUIDExport)) == "GUIDExport");
    assert(std::string(aoc::bunch_kind_name(aoc::BunchKind::PartialCont)) == "PartialCont");
    assert(std::string(aoc::bunch_kind_name(aoc::BunchKind::ActorReliable)) == "ActorReliable");
    assert(std::string(aoc::bunch_kind_name(aoc::BunchKind::ActorUpdate)) == "ActorUpdate");

    // Any invalid/unknown enum value falls through the switch to "?".
    assert(std::string(aoc::bunch_kind_name(static_cast<aoc::BunchKind>(255))) == "?");
    assert(std::string(aoc::bunch_kind_name(static_cast<aoc::BunchKind>(7))) == "?");
}

void test_classify_bunch() {
    // 1. Control + Open -> ActorOpen
    {
        aoc::BunchSummary b;
        b.b_control = true;
        b.b_open = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::ActorOpen);

        // Precedence: open takes precedence over close if both were set.
        b.b_close = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::ActorOpen);

        // Precedence: control+open takes precedence over reliable and partial.
        b.b_reliable = true;
        b.b_partial = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::ActorOpen);
    }

    // 2. Control + Close -> ActorClose
    {
        aoc::BunchSummary b;
        b.b_control = true;
        b.b_close = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::ActorClose);

        // Precedence: control+close takes precedence over reliable and exports.
        b.b_reliable = true;
        b.b_exports = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::ActorClose);
    }

    // 3. Control alone -> Control
    {
        aoc::BunchSummary b;
        b.b_control = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::Control);

        // Precedence: control takes precedence over reliable.
        b.b_reliable = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::Control);
    }

    // 4. Partial continuation (!partial_initial) -> PartialCont
    {
        aoc::BunchSummary b;
        b.b_partial = true;
        b.b_partial_initial = false;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::PartialCont);

        // Precedence: PartialCont takes precedence over exports, guids, reliable.
        b.b_reliable = true;
        b.b_exports = true;
        b.b_guids = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::PartialCont);

        // If partial_initial is true, it is NOT a continuation.
        b.b_partial_initial = true;
        // Now exports take precedence over reliable:
        assert(aoc::classify_bunch(b) == aoc::BunchKind::GUIDExport);
    }

    // 5. Exports or GUIDs -> GUIDExport
    {
        aoc::BunchSummary b;
        b.b_exports = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::GUIDExport);

        b.b_exports = false;
        b.b_guids = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::GUIDExport);

        b.b_exports = true;
        b.b_guids = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::GUIDExport);

        // Precedence: exports/guids take precedence over reliable.
        b.b_reliable = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::GUIDExport);
    }

    // 6. Reliable alone -> ActorReliable
    {
        aoc::BunchSummary b;
        b.b_reliable = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::ActorReliable);
    }

    // 7. Fallthrough -> ActorUpdate
    {
        // All flags false
        aoc::BunchSummary b;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::ActorUpdate);

        // Partial initial without reliable or exports falls through to ActorUpdate
        b.b_partial = true;
        b.b_partial_initial = true;
        assert(aoc::classify_bunch(b) == aoc::BunchKind::ActorUpdate);

        // Open flag without control flag does not trigger ActorOpen
        aoc::BunchSummary b2;
        b2.b_open = true;
        assert(aoc::classify_bunch(b2) == aoc::BunchKind::ActorUpdate);

        // Close flag without control flag does not trigger ActorClose
        aoc::BunchSummary b3;
        b3.b_close = true;
        assert(aoc::classify_bunch(b3) == aoc::BunchKind::ActorUpdate);
    }
}

void test_fnv1a64() {
    // Empty buffer: loop runs zero iterations; returns the exact FNV-1a offset basis.
    const uint64_t kOffsetBasis = 0xcbf29ce484222325ULL;
    const uint64_t kPrime = 0x100000001b3ULL;
    assert(aoc::fnv1a64(nullptr, 0) == kOffsetBasis);

    // Single byte: verifies XOR-then-multiply step against traced values.
    const uint8_t byte1 = 0x42;
    const uint64_t expected_step1 = (kOffsetBasis ^ byte1) * kPrime;
    assert(aoc::fnv1a64(&byte1, 1) == expected_step1);

    // Two bytes: verifies chaining step.
    const uint8_t bytes2[2] = {0x42, 0x99};
    const uint64_t expected_step2 = (expected_step1 ^ bytes2[1]) * kPrime;
    assert(aoc::fnv1a64(bytes2, 2) == expected_step2);

    // Sensitivity check: 1-bit difference in input produces a distinct hash.
    const uint8_t bytes2_flip[2] = {0x42, 0x98};
    assert(aoc::fnv1a64(bytes2, 2) != aoc::fnv1a64(bytes2_flip, 2));
    assert(aoc::fnv1a64(bytes2, 2) != aoc::fnv1a64(bytes2, 1));
}

void test_encode_decode_round_trip() {
    // Encodes a complete bunch with BunchWriter, reads each field back with ue5:: primitives,
    // verifies at == writer.bit_pos(), and confirms parse_sc_bunch populates every field identically.
    aoc::protocol::emit::BunchWriter w;
    BunchSpec p;
    p.is_control = true;
    p.is_open = true;
    p.is_close = false;
    p.is_paused = false;
    p.is_reliable = true;
    p.channel = 42;
    p.has_exports = false;
    p.has_guids = false;
    p.is_partial = true;
    p.ch_sequence = 123;
    p.partial_initial = true;
    p.partial_has_comp_export = false;
    p.partial_final = false;
    p.ch_name_hardcoded = true;
    p.ch_name_ename_index = 102;
    p.bunch_data_bits = 16;
    p.payload = std::vector<uint8_t>{0xAA, 0x55};

    encode_bunch(w, p);

    // Read back field by field in exact wire order with ue5:: primitives
    const uint8_t* data = w.data();
    const size_t len = w.byte_size();
    size_t at = 0;
    assert(ue5::read_bits(data, len, at, 1) == 1); // bControl
    assert(ue5::read_bits(data, len, at, 1) == 1); // bOpen
    assert(ue5::read_bits(data, len, at, 1) == 0); // bClose
    assert(ue5::read_bits(data, len, at, 1) == 0); // bIsReplicationPaused
    assert(ue5::read_bits(data, len, at, 1) == 1); // bReliable
    assert(ue5::read_sip(data, len, at) == 42);    // ChIndex
    assert(ue5::read_bits(data, len, at, 1) == 0); // bHasPackageMapExports
    assert(ue5::read_bits(data, len, at, 1) == 0); // bHasMustBeMappedGUIDs
    assert(ue5::read_bits(data, len, at, 1) == 1); // bPartial
    assert(ue5::read_serialize_int(data, len, at, aoc::protocol::wire::MAX_CHSEQ) == 123); // ChSequence
    assert(ue5::read_bits(data, len, at, 1) == 1); // bPartialInitial
    assert(ue5::read_bits(data, len, at, 1) == 0); // bPartialCustomExportsFinal
    assert(ue5::read_bits(data, len, at, 1) == 0); // bPartialFinal
    assert(ue5::read_bits(data, len, at, 1) == 1); // hardcoded ChName
    assert(ue5::read_sip(data, len, at) == 102);   // EName index
    assert(ue5::read_serialize_int(data, len, at, ::ue5::kBunchDataBitsMax) == 16); // BunchDataBits
    assert(ue5::read_bits(data, len, at, 8) == 0xAA);
    assert(ue5::read_bits(data, len, at, 8) == 0x55);
    assert(at == w.bit_pos());

    // parse_sc_bunch over the same bitstream reproduces all fields
    size_t b = 0;
    aoc::BunchSummary out;
    const bool ok = aoc::parse_sc_bunch(data, len, w.bit_pos(), b, out);
    assert(ok);
    assert(b == w.bit_pos());
    assert(out.parse_ok);
    assert(out.b_control == true);
    assert(out.b_open == true);
    assert(out.b_close == false);
    assert(out.b_reliable == true);
    assert(out.ch_idx == 42);
    assert(out.b_exports == false);
    assert(out.b_guids == false);
    assert(out.b_partial == true);
    assert(out.b_partial_initial == true);
    assert(out.b_partial_cef == false);
    assert(out.b_partial_final == false);
    assert(out.ch_seq == 123);
    assert(out.ch_name == "EName[102]");
    assert(out.bunch_data_bits == 16);
    assert((out.payload_bytes == std::vector<uint8_t>{0xAA, 0x55}));
    assert(out.payload_hash == aoc::fnv1a64(out.payload_bytes.data(), out.payload_bytes.size()));
    assert(out.kind == aoc::BunchKind::ActorOpen);
}

void test_channel_drift_guard_boundary() {
    // Channel drift guard: sc_bunch_parser.cpp:47 rejects channels > 32766u.
    // 1. Channel 32766u is the highest permitted channel (just inside the limit).
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = true;
        p.channel = 32766u;
        p.ch_name_hardcoded = true;
        p.ch_name_ename_index = 100;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        bool ok = aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out);
        assert(ok);
        assert(out.ch_idx == 32766u);
    }

    // 2. Channel 32767u is rejected by the drift guard (just outside the limit).
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = true;
        p.channel = 32767u;
        p.ch_name_hardcoded = true;
        p.ch_name_ename_index = 100;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        bool ok = aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out);
        assert(!ok);
    }

    // 3. Channel 32765u (one below limit) is accepted.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = true;
        p.channel = 32765u;
        p.ch_name_hardcoded = true;
        p.ch_name_ename_index = 100;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        bool ok = aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out);
        assert(ok);
        assert(out.ch_idx == 32765u);
    }
}

void test_payload_length_boundary() {
    // parse_sc_bunch enforces data_start + bunch_data_bits <= eff_bits strictly,
    // whereas packet_parser.cpp allows a 16-bit grace window.
    aoc::protocol::emit::BunchWriter w;
    BunchSpec p;
    p.is_reliable = true;
    p.channel = 1;
    p.ch_name_hardcoded = true;
    p.ch_name_ename_index = 10;
    p.bunch_data_bits = 8;
    p.payload = std::vector<uint8_t>{0x77};
    encode_bunch(w, p);

    const size_t total_bits = w.bit_pos();

    // 1. Exact boundary: eff_bits == total_bits (just inside limit) succeeds.
    {
        size_t b = 0;
        aoc::BunchSummary out;
        bool ok = aoc::parse_sc_bunch(w.data(), w.byte_size(), total_bits, b, out);
        assert(ok);
        assert(b == total_bits);
        assert(out.bunch_data_bits == 8);
    }

    // 2. 1 bit short: eff_bits == total_bits - 1 (just outside limit).
    // packet_parser's +16 grace passes, but parse_sc_bunch:67 rejects it.
    {
        size_t b = 0;
        aoc::BunchSummary out;
        bool ok = aoc::parse_sc_bunch(w.data(), w.byte_size(), total_bits - 1, b, out);
        assert(!ok);
    }

    // 3. More content remaining in packet (packet has trailing bits): succeeds and advances b exactly.
    {
        size_t b = 0;
        aoc::BunchSummary out;
        bool ok = aoc::parse_sc_bunch(w.data(), w.byte_size() + 1, total_bits + 10, b, out);
        assert(ok);
        assert(b == total_bits); // b lands at payload end, not eff_bits
    }
}

void test_payload_reproduction_edges() {
    // Tests while (tb + 8 <= payload_end) and if (leftover > 0) branches for bit-exact reproduction.

    // 1. Zero data bits: empty payload bytes, hash equals FNV-1a offset basis.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = false;
        p.channel = 1;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.bunch_data_bits == 0);
        assert(out.payload_bytes.empty());
        assert(out.payload_hash == 0xcbf29ce484222325ULL);
    }

    // 2. Sub-byte: 5 bits (0 full bytes, 5 leftover bits). Value 0x15 (21).
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = false;
        p.channel = 1;
        p.bunch_data_bits = 5;
        p.payload = std::vector<uint8_t>{0x15};
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.bunch_data_bits == 5);
        assert(out.payload_bytes.size() == 1);
        assert(out.payload_bytes[0] == 21);
        assert(out.payload_hash == aoc::fnv1a64(out.payload_bytes.data(), 1));
    }

    // 3. Exact 1 byte: 8 bits (1 full byte, 0 leftover bits).
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = false;
        p.channel = 1;
        p.bunch_data_bits = 8;
        p.payload = std::vector<uint8_t>{0xA3};
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.bunch_data_bits == 8);
        assert(out.payload_bytes.size() == 1);
        assert(out.payload_bytes[0] == 0xA3);
        assert(out.payload_hash == aoc::fnv1a64(out.payload_bytes.data(), 1));
    }

    // 4. 11 bits: 1 full byte + 3 leftover bits.
    // Byte 0 = 0x5C. Byte 1 has 3 bits: 0b101 = 5.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = false;
        p.channel = 1;
        p.bunch_data_bits = 11;
        p.payload = std::vector<uint8_t>{0x5C, 0x05};
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.bunch_data_bits == 11);
        assert(out.payload_bytes.size() == 2);
        assert(out.payload_bytes[0] == 0x5C);
        assert(out.payload_bytes[1] == 5);
        assert(out.payload_hash == aoc::fnv1a64(out.payload_bytes.data(), 2));
    }

    // 5. Exact 2 bytes: 16 bits (2 full bytes, 0 leftover bits).
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = false;
        p.channel = 1;
        p.bunch_data_bits = 16;
        p.payload = std::vector<uint8_t>{0x12, 0x34};
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.bunch_data_bits == 16);
        assert((out.payload_bytes == std::vector<uint8_t>{0x12, 0x34}));
        assert(out.payload_hash == aoc::fnv1a64(out.payload_bytes.data(), 2));
    }
}

void test_control_and_partial_subflags() {
    // 1. Control close bunch: bControl=1, bOpen=0, bClose=1, close_reason=7.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_control = true;
        p.is_open = false;
        p.is_close = true;
        p.close_reason = 7;
        p.channel = 0;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.b_control == true);
        assert(out.b_open == false);
        assert(out.b_close == true);
        assert(out.kind == aoc::BunchKind::ActorClose);
    }

    // 2. Control bunch without open or close.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_control = true;
        p.is_open = false;
        p.is_close = false;
        p.channel = 0;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.b_control == true);
        assert(out.b_open == false);
        assert(out.b_close == false);
        assert(out.kind == aoc::BunchKind::Control);
    }

    // 3. Partial continuation with b_partial_cef (AoC bPartialCustomExportsFinal extension)
    // and b_partial_final.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = true;
        p.channel = 3;
        p.ch_sequence = 100;
        p.is_partial = true;
        p.partial_initial = false;
        p.partial_has_comp_export = true; // CEF
        p.partial_final = true;
        p.ch_name_hardcoded = true;
        p.ch_name_ename_index = 102;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.b_partial == true);
        assert(out.b_partial_initial == false);
        assert(out.b_partial_cef == true);
        assert(out.b_partial_final == true);
        assert(out.kind == aoc::BunchKind::PartialCont);
    }

    // 4. Exports and GUIDs flags.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.channel = 2;
        p.has_exports = true;
        p.has_guids = true;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.b_exports == true);
        assert(out.b_guids == true);
        assert(out.kind == aoc::BunchKind::GUIDExport);
    }
}

void test_dynamic_fstring_channel_names() {
    // 1. Dynamic name with number != 0 appends suffix "_<number>".
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = true;
        p.channel = 5;
        p.ch_sequence = 1;
        p.ch_name_hardcoded = false;
        p.ch_name_fstring = "CustomChannel";
        p.ch_name_number = 42;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.ch_name == "CustomChannel_42");
    }

    // 2. Dynamic name with number == 0 has no suffix.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = true;
        p.channel = 5;
        p.ch_sequence = 2;
        p.ch_name_hardcoded = false;
        p.ch_name_fstring = "BaseChannel";
        p.ch_name_number = 0;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t b = 0;
        aoc::BunchSummary out;
        assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), b, out));
        assert(out.ch_name == "BaseChannel");
    }
}

void test_multi_bunch_stream_and_unaligned_offset() {
    aoc::protocol::emit::BunchWriter w;

    // Bunch 1: ActorUpdate on channel 1, 8 bits of payload.
    BunchSpec p1;
    p1.is_reliable = false;
    p1.channel = 1;
    p1.bunch_data_bits = 8;
    p1.payload = std::vector<uint8_t>{0x33};
    encode_bunch(w, p1);
    const size_t bunch1_end = w.bit_pos();

    // Bunch 2: ActorReliable on channel 2, chSeq=7, 8 bits of payload.
    BunchSpec p2;
    p2.is_reliable = true;
    p2.channel = 2;
    p2.ch_sequence = 7;
    p2.ch_name_hardcoded = true;
    p2.ch_name_ename_index = 50;
    p2.bunch_data_bits = 8;
    p2.payload = std::vector<uint8_t>{0x88};
    encode_bunch(w, p2);
    const size_t bunch2_end = w.bit_pos();

    // Parse Bunch 1
    size_t b = 0;
    aoc::BunchSummary s1;
    assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), bunch2_end, b, s1));
    assert(b == bunch1_end);
    assert(s1.ch_idx == 1);
    assert(s1.kind == aoc::BunchKind::ActorUpdate);
    assert(s1.payload_bytes.size() == 1);
    assert(s1.payload_bytes[0] == 0x33);

    // Parse Bunch 2 starting at b (which is bunch1_end, potentially unaligned)
    aoc::BunchSummary s2;
    assert(aoc::parse_sc_bunch(w.data(), w.byte_size(), bunch2_end, b, s2));
    assert(b == bunch2_end);
    assert(s2.ch_idx == 2);
    assert(s2.kind == aoc::BunchKind::ActorReliable);
    assert(s2.ch_seq == 7);
    assert(s2.ch_name == "EName[50]");
    assert(s2.payload_bytes.size() == 1);
    assert(s2.payload_bytes[0] == 0x88);

    // Calling again at stream end fails cleanly
    aoc::BunchSummary s3;
    assert(!aoc::parse_sc_bunch(w.data(), w.byte_size(), bunch2_end, b, s3));
}

void test_malformed_and_truncated_refusals() {
    uint8_t dummy = 0;
    size_t b = 0;
    aoc::BunchSummary s;

    // 1. Zero effective bits / empty stream returns false.
    assert(!aoc::parse_sc_bunch(&dummy, 1, 0, b, s));

    // 2. Cursor at or beyond effective bits returns false.
    b = 8;
    assert(!aoc::parse_sc_bunch(&dummy, 1, 8, b, s));
    b = 9;
    assert(!aoc::parse_sc_bunch(&dummy, 1, 8, b, s));

    // 3. Truncated header (e.g. 2 bits of header when more are required).
    b = 0;
    uint8_t partial_buf[1] = {0x01};
    assert(!aoc::parse_sc_bunch(partial_buf, 1, 2, b, s));

    // 4. Channel index exceeds parse_bunch_header ceiling of 100000.
    {
        aoc::protocol::emit::BunchWriter w;
        BunchSpec p;
        p.is_reliable = true;
        p.channel = 100001u;
        p.ch_name_hardcoded = true;
        p.ch_name_ename_index = 10;
        p.bunch_data_bits = 0;
        encode_bunch(w, p);

        size_t cur = 0;
        aoc::BunchSummary out;
        assert(!aoc::parse_sc_bunch(w.data(), w.byte_size(), w.bit_pos(), cur, out));
    }
}

} // namespace

int main() {
    test_bunch_kind_name();
    test_classify_bunch();
    test_fnv1a64();
    test_encode_decode_round_trip();
    test_channel_drift_guard_boundary();
    test_payload_length_boundary();
    test_payload_reproduction_edges();
    test_control_and_partial_subflags();
    test_dynamic_fstring_channel_names();
    test_multi_bunch_stream_and_unaligned_offset();
    test_malformed_and_truncated_refusals();

    std::cout << "test_sc_bunch_parser_edges: ok\n";
    return 0;
}
