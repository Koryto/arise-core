// The layout these edge cases run against is cited in src/tests/test_citizenship_window_codec.cpp
// (protocol notes). The bit counts and values asserted below are this code's own
// output at the edges, pinned so that a change shows; they are not captured
// values, and where one disagrees with a capture the capture is right.

// Edge behaviors of the citizenship window codec: wire bit layouts, independent ue5 primitive decoding, non-zero bool words, bounded count limits, empty and populated structures, and truncation refusals.
#include "features/nodes/wire/citizenship_window_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ChatMessageCodec;
using aoc::protocol::emit::CitizenshipAltCharacter;
using aoc::protocol::emit::CitizenshipCharacterBlock;
using aoc::protocol::emit::CitizenshipDues;
using aoc::protocol::emit::CitizenshipGuid;
using aoc::protocol::emit::CitizenshipMapEntryA;
using aoc::protocol::emit::CitizenshipMapEntryB;
using aoc::protocol::emit::CitizenshipNotification;
using aoc::protocol::emit::CitizenshipWindowCodec;
using aoc::protocol::emit::EssentialCitizenshipWindowData;

namespace {

// Independent bitstream reader using ue5 primitives and ChatMessageCodec::read_fstring.
struct IndependentWindowReader {
    const uint8_t* data = nullptr;
    size_t len = 0;
    size_t bit_count = 0;
    size_t at = 0;

    explicit IndependentWindowReader(const BunchWriter& w)
        : data(w.data()), len(w.byte_size()), bit_count(w.bit_pos()), at(0) {}

    IndependentWindowReader(const uint8_t* d, size_t bc, size_t start_at = 0)
        : data(d), len((bc + 7) / 8), bit_count(bc), at(start_at) {}

    uint64_t bits(int n) {
        return ue5::read_bits(data, len, at, n);
    }

    CitizenshipGuid guid() {
        CitizenshipGuid g{};
        for (auto& w : g) {
            w = static_cast<uint32_t>(bits(32));
        }
        return g;
    }

    std::string fstring() {
        return ChatMessageCodec::read_fstring(data, bit_count, at);
    }

    double read_dbl() {
        const uint64_t raw = bits(64);
        double v = 0.0;
        std::memcpy(&v, &raw, sizeof(v));
        return v;
    }
};

// Reads each encoded field in exact write order and verifies agreement with the expected model.
void verify_independent_decode(const BunchWriter& w, const EssentialCitizenshipWindowData& expected) {
    IndependentWindowReader r(w);

    // 1. Structure present bit
    assert(r.bits(1) == 1u);

    // 2. Notifications array
    const auto notif_count = static_cast<int32_t>(r.bits(32));
    assert(notif_count == static_cast<int32_t>(expected.notifications.size()));
    for (int32_t i = 0; i < notif_count; ++i) {
        const auto& exp = expected.notifications[static_cast<size_t>(i)];
        assert(r.bits(8) == exp.type);
        assert(r.bits(64) == static_cast<uint64_t>(exp.t08));
        assert(r.bits(64) == static_cast<uint64_t>(exp.t10));
        assert(r.fstring() == exp.s18);
        assert(r.bits(8) == exp.u29);  // read before u28
        assert(r.bits(8) == exp.u28);
        assert(r.bits(64) == static_cast<uint64_t>(exp.i30));
        assert(r.bits(64) == static_cast<uint64_t>(exp.i38));
        assert(r.bits(8) == exp.u48);  // read before i40
        assert(r.bits(64) == static_cast<uint64_t>(exp.i40));
        assert(r.bits(32) == static_cast<uint32_t>(exp.i4c));
        assert(r.bits(64) == static_cast<uint64_t>(exp.i50));
        assert(r.bits(64) == static_cast<uint64_t>(exp.i58));
        assert(r.bits(64) == static_cast<uint64_t>(exp.i60));
        assert(r.bits(64) == static_cast<uint64_t>(exp.i68));
        assert(r.bits(32) == (exp.b70 ? 1u : 0u));
        assert(r.bits(8) == exp.u71);
        assert(r.bits(64) == static_cast<uint64_t>(exp.i78));
    }

    // 3. Election state
    assert(r.bits(8) == expected.election_state);

    // 4. Map08 (+0x08)
    const auto map08_count = static_cast<int32_t>(r.bits(32));
    assert(map08_count == static_cast<int32_t>(expected.map08.size()));
    for (int32_t i = 0; i < map08_count; ++i) {
        const auto& exp = expected.map08[static_cast<size_t>(i)];
        assert((r.guid() == exp.guid));
        assert(r.fstring() == exp.name);
        const auto mem_count = static_cast<int32_t>(r.bits(32));
        assert(mem_count == static_cast<int32_t>(exp.members.size()));
        for (int32_t j = 0; j < mem_count; ++j) {
            assert((r.guid() == exp.members[static_cast<size_t>(j)]));
        }
    }

    // 5. Map58 (+0x58)
    const auto map58_count = static_cast<int32_t>(r.bits(32));
    assert(map58_count == static_cast<int32_t>(expected.map58.size()));
    for (int32_t i = 0; i < map58_count; ++i) {
        const auto& exp = expected.map58[static_cast<size_t>(i)];
        assert((r.guid() == exp.guid));
        assert(r.fstring() == exp.name);
    }

    // 6. Countdown (+0xA8)
    assert(r.bits(32) == static_cast<uint32_t>(expected.countdown));

    // 7. Character block (+0xC0)
    const auto& exp_c = expected.character;
    assert((r.guid() == exp_c.guid));
    assert(r.fstring() == exp_c.name);
    const auto alt_count = static_cast<int32_t>(r.bits(32));
    assert(alt_count == static_cast<int32_t>(exp_c.alts.size()));
    for (int32_t i = 0; i < alt_count; ++i) {
        const auto& exp_alt = exp_c.alts[static_cast<size_t>(i)];
        assert((r.guid() == exp_alt.guid));
        assert(r.fstring() == exp_alt.name);
    }
    assert(r.bits(32) == static_cast<uint32_t>(exp_c.dues_paid));
    assert(r.bits(32) == static_cast<uint32_t>(exp_c.dues_required));
    assert(r.read_dbl() == exp_c.level_impact);
    assert(r.read_dbl() == exp_c.rank_impact);
    assert(r.read_dbl() == exp_c.non_property_owner_impact);
    assert(r.bits(64) == static_cast<uint64_t>(exp_c.i80));  // read before dues_overdue
    assert(r.bits(32) == (exp_c.dues_overdue ? 1u : 0u));
    assert(r.bits(32) == static_cast<uint32_t>(exp_c.citizenship_rank));
    assert(r.bits(32) == static_cast<uint32_t>(exp_c.player_level));
    assert(r.bits(32) == static_cast<uint32_t>(exp_c.highest_character_level));
    assert(r.bits(8) == exp_c.property_ownership_state);

    // 8. Dues (+0x150)
    const auto& exp_d = expected.dues;
    assert(r.bits(64) == static_cast<uint64_t>(exp_d.due));
    assert(r.bits(64) == static_cast<uint64_t>(exp_d.overdue));
    assert(r.bits(8) == exp_d.flag);

    // Reader position must exactly equal the writer's bit count
    assert(r.at == w.bit_pos());
}

}  // namespace

int main() {
    // 1. Public constants and architectural bit bounds
    {
        // AoCPlayerController RPC field indices (ClientPopulateCitizenshipData: 209, ServerSetEssentialCitizenshipWindowData: 862).
        assert(CitizenshipWindowCodec::kReplyField == 209u);
        assert(CitizenshipWindowCodec::kRequestField == 862u);

        // Defensive per-element bounds match leaf bit sums.
        assert(CitizenshipWindowCodec::kGuidBits == 128u);
        assert(CitizenshipWindowCodec::kMapAMinBits == 192u);
        assert(CitizenshipWindowCodec::kMapBMinBits == 160u);
        assert(CitizenshipWindowCodec::kAltMinBits == 160u);
        assert(CitizenshipWindowCodec::kNotificationMinBits == 776u);

        // Exact leaf sum relationships.
        assert(CitizenshipWindowCodec::kMapAMinBits == CitizenshipWindowCodec::kGuidBits + 32u + 32u);
        assert(CitizenshipWindowCodec::kMapBMinBits == CitizenshipWindowCodec::kGuidBits + 32u);
        assert(CitizenshipWindowCodec::kAltMinBits == CitizenshipWindowCodec::kGuidBits + 32u);
        assert(CitizenshipWindowCodec::kMapBMinBits == CitizenshipWindowCodec::kAltMinBits);
        assert(CitizenshipWindowCodec::kNotificationMinBits == 8u + 64u + 64u + 32u + 8u + 8u + 64u + 64u + 8u + 64u + 32u + 64u + 64u + 64u + 64u + 32u + 8u + 64u);
    }

    // 2. Structure bit and all-default empty struct encoding
    {
        // Unwritten structure bit (0) answers a real all-default struct.
        const uint8_t zero_byte[2] = {0x00, 0xFF};
        const auto dec_def1 = CitizenshipWindowCodec::decode(zero_byte, 1, 0);
        assert(dec_def1.has_value());
        assert(dec_def1->notifications.empty());
        assert(dec_def1->election_state == 0);
        assert(dec_def1->map08.empty() && dec_def1->map58.empty());
        assert(dec_def1->countdown == 0);
        assert((dec_def1->character.guid == CitizenshipGuid{0, 0, 0, 0}));
        assert(dec_def1->character.name.empty());
        assert(dec_def1->character.alts.empty());
        assert(dec_def1->character.dues_paid == 0 && dec_def1->character.dues_required == 0);
        assert(dec_def1->character.level_impact == 0.0);
        assert(dec_def1->character.rank_impact == 0.0);
        assert(dec_def1->character.non_property_owner_impact == 0.0);
        assert(dec_def1->character.i80 == 0);
        assert(dec_def1->character.dues_overdue == false);
        assert(dec_def1->character.citizenship_rank == 0);
        assert(dec_def1->character.player_level == 0);
        assert(dec_def1->character.highest_character_level == 0);
        assert(dec_def1->character.property_ownership_state == 0);
        assert(dec_def1->dues.due == 0 && dec_def1->dues.overdue == 0 && dec_def1->dues.flag == 0);

        // Unwritten structure bit does not read past bit 0 even if buffer has trailing bits.
        const auto dec_def16 = CitizenshipWindowCodec::decode(zero_byte, 16, 0);
        assert(dec_def16.has_value() && dec_def16->notifications.empty());

        // Zero total bits cannot hold even the structure bit and returns nullopt.
        assert(!CitizenshipWindowCodec::decode(zero_byte, 0, 0).has_value());

        // Structure bit set (1) with no following payload bits returns nullopt.
        const uint8_t one_byte = 0x01;
        assert(!CitizenshipWindowCodec::decode(&one_byte, 1, 0).has_value());

        // An all-default struct encodes to exactly 921 bits: 1 structure + 136 header leaves + 648 char + 136 dues.
        EssentialCitizenshipWindowData empty_data{};
        const auto empty_enc = CitizenshipWindowCodec::encode(empty_data);
        assert(empty_enc.bit_pos() == 921u);
        assert(empty_enc.byte_size() == 116u);

        // Independent ue5 reader verifies all 23 flattened leaves in exact order.
        verify_independent_decode(empty_enc, empty_data);

        // Empty struct round-trip decode preserves all default fields.
        const auto empty_dec = CitizenshipWindowCodec::decode(empty_enc.data(), empty_enc.bit_pos(), 0);
        assert(empty_dec.has_value());
        assert(empty_dec->notifications.empty());
        assert(empty_dec->election_state == 0);
        assert(empty_dec->map08.empty() && empty_dec->map58.empty());
        assert(empty_dec->countdown == 0);
        assert((empty_dec->character.guid == CitizenshipGuid{0, 0, 0, 0}));
        assert(empty_dec->character.name.empty());
        assert(empty_dec->character.alts.empty());
        assert(empty_dec->character.dues_paid == 0 && empty_dec->character.dues_required == 0);
        assert(empty_dec->character.dues_overdue == false);
        assert(empty_dec->dues.due == 0 && empty_dec->dues.overdue == 0 && empty_dec->dues.flag == 0);
    }

    // 3. Fully populated struct with asymmetric leaves verified field-by-field
    {
        EssentialCitizenshipWindowData pop_data{};

        CitizenshipNotification notif{};
        notif.type = 42;
        notif.t08 = 0x0123456789ABCDEFLL;
        notif.t10 = -12345678901234LL;
        notif.s18 = "EdgeNotice";
        notif.u29 = 0xAA;  // read before u28
        notif.u28 = 0x55;  // read after u29
        notif.i30 = 1000000001LL;
        notif.i38 = -2000000002LL;
        notif.u48 = 0xCC;  // read before i40
        notif.i40 = 0x1122334455667788LL;  // read after u48
        notif.i4c = -99999;
        notif.i50 = 3000000003LL;
        notif.i58 = -4000000004LL;
        notif.i60 = 5000000005LL;
        notif.i68 = -6000000006LL;
        notif.b70 = true;
        notif.u71 = 77;
        notif.i78 = 7000000007LL;
        pop_data.notifications.push_back(notif);

        pop_data.election_state = 3;

        CitizenshipMapEntryA entry_a{};
        entry_a.guid = {0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u};
        entry_a.name = "GuildAlpha";
        entry_a.members.push_back(CitizenshipGuid{0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu, 0xDDDDDDDDu});
        entry_a.members.push_back(CitizenshipGuid{0xEEEEEEEEu, 0xFFFFFFFFu, 0x00000001u, 0x00000002u});
        pop_data.map08.push_back(entry_a);

        CitizenshipMapEntryB entry_b{};
        entry_b.guid = {0x55555555u, 0x66666666u, 0x77777777u, 0x88888888u};
        entry_b.name = "AllianceBeta";
        pop_data.map58.push_back(entry_b);

        pop_data.countdown = 86400;

        pop_data.character.guid = {0x99999999u, 0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu};
        pop_data.character.name = "GrandHero";
        CitizenshipAltCharacter alt1{};
        alt1.guid = {0xDDDDDDDDu, 0xEEEEEEEEu, 0xFFFFFFFFu, 0x12345678u};
        alt1.name = "AltOne";
        pop_data.character.alts.push_back(alt1);
        pop_data.character.dues_paid = 1500;
        pop_data.character.dues_required = 3000;
        pop_data.character.level_impact = 3.141592653589793;
        pop_data.character.rank_impact = 2.718281828459045;
        pop_data.character.non_property_owner_impact = 1.4142135623730951;
        pop_data.character.i80 = 0x0FEDCBA987654321LL;  // read before dues_overdue
        pop_data.character.dues_overdue = true;
        pop_data.character.citizenship_rank = 55;
        pop_data.character.player_level = 45;
        pop_data.character.highest_character_level = 50;
        pop_data.character.property_ownership_state = 1;

        pop_data.dues.due = 1800000000LL;
        pop_data.dues.overdue = 1800604800LL;
        pop_data.dues.flag = 7;

        const auto pop_enc = CitizenshipWindowCodec::encode(pop_data);
        verify_independent_decode(pop_enc, pop_data);

        // Decode round-trip matches all composite and scalar values.
        const auto pop_dec = CitizenshipWindowCodec::decode(pop_enc.data(), pop_enc.bit_pos(), 0);
        assert(pop_dec.has_value());
        assert(pop_dec->notifications.size() == 1);
        assert(pop_dec->notifications[0].type == 42);
        assert(pop_dec->notifications[0].u29 == 0xAA && pop_dec->notifications[0].u28 == 0x55);
        assert(pop_dec->notifications[0].u48 == 0xCC && pop_dec->notifications[0].i40 == 0x1122334455667788LL);
        assert(pop_dec->notifications[0].b70 == true);
        assert(pop_dec->election_state == 3);
        assert(pop_dec->map08.size() == 1 && pop_dec->map08[0].members.size() == 2);
        assert((pop_dec->map08[0].members[0] == CitizenshipGuid{0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu, 0xDDDDDDDDu}));
        assert(pop_dec->map58.size() == 1 && pop_dec->map58[0].name == "AllianceBeta");
        assert(pop_dec->countdown == 86400);
        assert(pop_dec->character.name == "GrandHero");
        assert(pop_dec->character.alts.size() == 1);
        assert(pop_dec->character.alts[0].name == "AltOne");
        assert(pop_dec->character.dues_paid == 1500 && pop_dec->character.dues_required == 3000);
        assert(pop_dec->character.level_impact == 3.141592653589793);
        assert(pop_dec->character.i80 == 0x0FEDCBA987654321LL);
        assert(pop_dec->character.dues_overdue == true);
        assert(pop_dec->dues.due == 1800000000LL && pop_dec->dues.overdue == 1800604800LL && pop_dec->dues.flag == 7);
    }

    // 4. Notifications count variations and bit linearity
    {
        EssentialCitizenshipWindowData d_n0{};
        const auto enc_n0 = CitizenshipWindowCodec::encode(d_n0);

        EssentialCitizenshipWindowData d_n1{};
        d_n1.notifications.resize(1);
        const auto enc_n1 = CitizenshipWindowCodec::encode(d_n1);
        assert(enc_n1.bit_pos() == enc_n0.bit_pos() + CitizenshipWindowCodec::kNotificationMinBits);

        EssentialCitizenshipWindowData d_n3{};
        d_n3.notifications.resize(3);
        const auto enc_n3 = CitizenshipWindowCodec::encode(d_n3);
        assert(enc_n3.bit_pos() == enc_n0.bit_pos() + 3u * CitizenshipWindowCodec::kNotificationMinBits);

        const auto dec_n3 = CitizenshipWindowCodec::decode(enc_n3.data(), enc_n3.bit_pos(), 0);
        assert(dec_n3.has_value());
        assert(dec_n3->notifications.size() == 3);
    }

    // 5. FString leaves: empty, multibyte, long, and refusal paths
    {
        // Empty FString encodes to 32 bits (int32 length 0).
        BunchWriter empty_str_bw;
        ChatMessageCodec::write_fstring(empty_str_bw, "");
        assert(empty_str_bw.bit_pos() == 32u);
        size_t empty_str_pos = 0;
        assert(ChatMessageCodec::read_fstring(empty_str_bw.data(), empty_str_bw.bit_pos(), empty_str_pos).empty());
        assert(empty_str_pos == 32u);

        // Multibyte UTF-8 FString round-trips through ChatMessageCodec.
        const std::string utf8_text = "Zedoru™\xC3\xBC";
        BunchWriter utf8_bw;
        ChatMessageCodec::write_fstring(utf8_bw, utf8_text);
        size_t utf8_pos = 0;
        assert(ChatMessageCodec::read_fstring(utf8_bw.data(), utf8_bw.bit_pos(), utf8_pos) == utf8_text);

        // Long FString (500 chars) in character name round-trips.
        EssentialCitizenshipWindowData long_name_data{};
        long_name_data.character.name = std::string(500, 'Z');
        const auto long_enc = CitizenshipWindowCodec::encode(long_name_data);
        const auto long_dec = CitizenshipWindowCodec::decode(long_enc.data(), long_enc.bit_pos(), 0);
        assert(long_dec.has_value());
        assert(long_dec->character.name == std::string(500, 'Z'));

        // Max allowed FString (1023 chars + NUL = 1024 units <= kMaxStringChars) decodes.
        EssentialCitizenshipWindowData max_str_data{};
        max_str_data.character.name = std::string(1023, 'M');
        const auto max_enc = CitizenshipWindowCodec::encode(max_str_data);
        const auto max_dec = CitizenshipWindowCodec::decode(max_enc.data(), max_enc.bit_pos(), 0);
        assert(max_dec.has_value());
        assert(max_dec->character.name.size() == 1023);

        // FString count > 1024 exceeds kMaxStringChars and throws std::invalid_argument.
        bool caught_too_long = false;
        try {
            BunchWriter w;
            w.write_int32(1025);
            for (int i = 0; i < 1025; ++i) w.write_uint8('a');
            size_t at = 0;
            ChatMessageCodec::read_fstring(w.data(), w.bit_pos(), at);
        } catch (const std::invalid_argument&) {
            caught_too_long = true;
        }
        assert(caught_too_long);

        // Truncated FString stream throws std::invalid_argument in ChatMessageCodec reader.
        bool caught_truncated_str = false;
        try {
            BunchWriter w;
            w.write_int32(100);
            size_t at = 0;
            ChatMessageCodec::read_fstring(w.data(), w.bit_pos(), at);
        } catch (const std::invalid_argument&) {
            caught_truncated_str = true;
        }
        assert(caught_truncated_str);

        // Missing NUL terminator throws std::invalid_argument in ChatMessageCodec reader.
        bool caught_no_nul = false;
        try {
            BunchWriter w;
            w.write_int32(4);
            w.write_uint8('a');
            w.write_uint8('b');
            w.write_uint8('c');
            w.write_uint8('d');
            size_t at = 0;
            ChatMessageCodec::read_fstring(w.data(), w.bit_pos(), at);
        } catch (const std::invalid_argument&) {
            caught_no_nul = true;
        }
        assert(caught_no_nul);
    }

    // 6. 32-bit wire bool semantics (0, 1, and non-zero words)
    {
        // dues_overdue wire bits: 32 bits, false is 0, true is 1, non-zero word decodes as true and normalizes to 1.
        EssentialCitizenshipWindowData d{};
        d.character.dues_overdue = false;
        auto enc = CitizenshipWindowCodec::encode(d);

        IndependentWindowReader r(enc);
        r.bits(1);    // struct
        r.bits(32);   // notif count
        r.bits(8);    // election
        r.bits(32);   // map08
        r.bits(32);   // map58
        r.bits(32);   // countdown
        r.guid();     // char guid
        r.fstring();  // name
        r.bits(32);   // alts
        r.bits(32);   // dues_paid
        r.bits(32);   // dues_required
        r.read_dbl(); // level_impact
        r.read_dbl(); // rank_impact
        r.read_dbl(); // non_property_owner_impact
        r.bits(64);   // i80
        const size_t overdue_offset = r.at;
        assert(overdue_offset == 649u);
        assert(ue5::read_bits_at(enc.data(), enc.byte_size(), overdue_offset, 32) == 0u);

        // Wire word 1 decodes to true.
        enc.overwrite_bits(overdue_offset, 1u, 32);
        auto dec1 = CitizenshipWindowCodec::decode(enc.data(), enc.bit_pos(), 0);
        assert(dec1.has_value() && dec1->character.dues_overdue == true);

        // Wire word 2 (non-zero) decodes to true and normalizes to canonical 1 on re-encode.
        enc.overwrite_bits(overdue_offset, 2u, 32);
        auto dec2 = CitizenshipWindowCodec::decode(enc.data(), enc.bit_pos(), 0);
        assert(dec2.has_value() && dec2->character.dues_overdue == true);
        auto reenc2 = CitizenshipWindowCodec::encode(*dec2);
        assert(ue5::read_bits_at(reenc2.data(), reenc2.byte_size(), overdue_offset, 32) == 1u);

        // Wire word 0xCAFEBABE decodes to true and normalizes to canonical 1.
        enc.overwrite_bits(overdue_offset, 0xCAFEBABEu, 32);
        auto dec_large = CitizenshipWindowCodec::decode(enc.data(), enc.bit_pos(), 0);
        assert(dec_large.has_value() && dec_large->character.dues_overdue == true);
        auto reenc_large = CitizenshipWindowCodec::encode(*dec_large);
        assert(ue5::read_bits_at(reenc_large.data(), reenc_large.byte_size(), overdue_offset, 32) == 1u);

        // Overwrite back to 0 decodes to false.
        enc.overwrite_bits(overdue_offset, 0u, 32);
        auto dec0 = CitizenshipWindowCodec::decode(enc.data(), enc.bit_pos(), 0);
        assert(dec0.has_value() && dec0->character.dues_overdue == false);

        // Notification b70 wire bits: 32 bits, non-zero word decodes as true and normalizes to 1.
        EssentialCitizenshipWindowData d_notif{};
        d_notif.notifications.resize(1);
        d_notif.notifications[0].b70 = false;
        auto enc_notif = CitizenshipWindowCodec::encode(d_notif);

        IndependentWindowReader r_notif(enc_notif);
        r_notif.bits(1);    // struct
        r_notif.bits(32);   // notif count
        r_notif.bits(8);    // type
        r_notif.bits(64);   // t08
        r_notif.bits(64);   // t10
        r_notif.fstring();  // s18
        r_notif.bits(8);    // u29
        r_notif.bits(8);    // u28
        r_notif.bits(64);   // i30
        r_notif.bits(64);   // i38
        r_notif.bits(8);    // u48
        r_notif.bits(64);   // i40
        r_notif.bits(32);   // i4c
        r_notif.bits(64);   // i50
        r_notif.bits(64);   // i58
        r_notif.bits(64);   // i60
        r_notif.bits(64);   // i68
        const size_t b70_offset = r_notif.at;
        assert(b70_offset == 705u);
        assert(ue5::read_bits_at(enc_notif.data(), enc_notif.byte_size(), b70_offset, 32) == 0u);

        enc_notif.overwrite_bits(b70_offset, 0x87654321u, 32);
        auto dec_b70 = CitizenshipWindowCodec::decode(enc_notif.data(), enc_notif.bit_pos(), 0);
        assert(dec_b70.has_value() && dec_b70->notifications[0].b70 == true);
        auto reenc_b70 = CitizenshipWindowCodec::encode(*dec_b70);
        assert(ue5::read_bits_at(reenc_b70.data(), reenc_b70.byte_size(), b70_offset, 32) == 1u);
    }

    // 7. Character block and dues limits
    {
        EssentialCitizenshipWindowData lim_data{};
        lim_data.character.guid = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
        lim_data.character.name = "ExtremeHero";
        lim_data.character.dues_paid = std::numeric_limits<int32_t>::min();
        lim_data.character.dues_required = std::numeric_limits<int32_t>::max();
        lim_data.character.level_impact = -0.0;
        lim_data.character.rank_impact = std::numeric_limits<double>::infinity();
        lim_data.character.non_property_owner_impact = -std::numeric_limits<double>::infinity();
        lim_data.character.i80 = std::numeric_limits<int64_t>::min();
        lim_data.character.dues_overdue = true;
        lim_data.character.citizenship_rank = std::numeric_limits<int32_t>::max();
        lim_data.character.player_level = std::numeric_limits<int32_t>::min();
        lim_data.character.highest_character_level = std::numeric_limits<int32_t>::max();
        lim_data.character.property_ownership_state = 255;

        lim_data.dues.due = std::numeric_limits<int64_t>::min();
        lim_data.dues.overdue = std::numeric_limits<int64_t>::max();
        lim_data.dues.flag = 255;

        const auto lim_enc = CitizenshipWindowCodec::encode(lim_data);
        const auto lim_dec = CitizenshipWindowCodec::decode(lim_enc.data(), lim_enc.bit_pos(), 0);
        assert(lim_dec.has_value());
        assert((lim_dec->character.guid == CitizenshipGuid{0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu}));
        assert(lim_dec->character.dues_paid == std::numeric_limits<int32_t>::min());
        assert(lim_dec->character.dues_required == std::numeric_limits<int32_t>::max());
        assert(std::signbit(lim_dec->character.level_impact));
        assert(std::isinf(lim_dec->character.rank_impact) && lim_dec->character.rank_impact > 0.0);
        assert(std::isinf(lim_dec->character.non_property_owner_impact) && lim_dec->character.non_property_owner_impact < 0.0);
        assert(lim_dec->character.i80 == std::numeric_limits<int64_t>::min());
        assert(lim_dec->character.dues_overdue == true);
        assert(lim_dec->character.citizenship_rank == std::numeric_limits<int32_t>::max());
        assert(lim_dec->character.player_level == std::numeric_limits<int32_t>::min());
        assert(lim_dec->character.highest_character_level == std::numeric_limits<int32_t>::max());
        assert(lim_dec->character.property_ownership_state == 255);
        assert(lim_dec->dues.due == std::numeric_limits<int64_t>::min());
        assert(lim_dec->dues.overdue == std::numeric_limits<int64_t>::max());
        assert(lim_dec->dues.flag == 255);

        // Finite floating-point boundary limits.
        EssentialCitizenshipWindowData lim_data2{};
        lim_data2.character.level_impact = std::numeric_limits<double>::lowest();
        lim_data2.character.rank_impact = std::numeric_limits<double>::max();
        lim_data2.character.non_property_owner_impact = std::numeric_limits<double>::denorm_min();
        lim_data2.character.i80 = std::numeric_limits<int64_t>::max();
        const auto lim_enc2 = CitizenshipWindowCodec::encode(lim_data2);
        const auto lim_dec2 = CitizenshipWindowCodec::decode(lim_enc2.data(), lim_enc2.bit_pos(), 0);
        assert(lim_dec2.has_value());
        assert(lim_dec2->character.level_impact == std::numeric_limits<double>::lowest());
        assert(lim_dec2->character.rank_impact == std::numeric_limits<double>::max());
        assert(lim_dec2->character.non_property_owner_impact == std::numeric_limits<double>::denorm_min());
        assert(lim_dec2->character.i80 == std::numeric_limits<int64_t>::max());
    }

    // 8. Bounded count limits and negative count refusals across all five arrays
    {
        // Array 1: Notifications
        {
            // Negative count is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(-1);
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos() + 100, 0).has_value());
        }
        {
            // Count exceeding remaining bits is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(2);  // needs 2 * 776 = 1552 bits
            for (size_t b = 0; b < CitizenshipWindowCodec::kNotificationMinBits; ++b) w.write_bit(0);
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos(), 0).has_value());
        }

        // Array 2: Map08 (+0x08)
        {
            // Negative count is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(0);    // notifications
            w.write_bits(0, 8);  // election_state
            w.write_int32(-1);   // map08 count = -1
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos() + 100, 0).has_value());
        }
        {
            // Count exceeding remaining bits is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(0);
            w.write_bits(0, 8);
            w.write_int32(2);  // needs 2 * 192 = 384 bits
            for (size_t b = 0; b < CitizenshipWindowCodec::kMapAMinBits; ++b) w.write_bit(0);
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos(), 0).has_value());
        }

        // Array 3: Map08 entry members
        {
            // Negative count is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(0);
            w.write_bits(0, 8);
            w.write_int32(1);  // map08 count = 1
            for (int i = 0; i < 4; ++i) w.write_uint32(0);  // entry guid
            ChatMessageCodec::write_fstring(w, "");         // entry name
            w.write_int32(-1);                              // members count = -1
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos() + 100, 0).has_value());
        }
        {
            // Count exceeding remaining bits is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(0);
            w.write_bits(0, 8);
            w.write_int32(1);
            for (int i = 0; i < 4; ++i) w.write_uint32(0);
            ChatMessageCodec::write_fstring(w, "");
            w.write_int32(2);  // needs 2 * 128 = 256 bits
            for (size_t b = 0; b < CitizenshipWindowCodec::kGuidBits; ++b) w.write_bit(0);
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos(), 0).has_value());
        }

        // Array 4: Map58 (+0x58)
        {
            // Negative count is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(0);
            w.write_bits(0, 8);
            w.write_int32(0);
            w.write_int32(-1);  // map58 count = -1
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos() + 100, 0).has_value());
        }
        {
            // Count exceeding remaining bits is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(0);
            w.write_bits(0, 8);
            w.write_int32(0);
            w.write_int32(2);  // needs 2 * 160 = 320 bits
            for (size_t b = 0; b < CitizenshipWindowCodec::kMapBMinBits; ++b) w.write_bit(0);
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos(), 0).has_value());
        }

        // Array 5: Character alternate characters (+0x20)
        {
            // Negative count is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(0);
            w.write_bits(0, 8);
            w.write_int32(0);
            w.write_int32(0);
            w.write_int32(0);
            for (int i = 0; i < 4; ++i) w.write_uint32(0);  // char guid
            ChatMessageCodec::write_fstring(w, "");         // char name
            w.write_int32(-1);                              // alts count = -1
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos() + 100, 0).has_value());
        }
        {
            // Count exceeding remaining bits is refused.
            BunchWriter w;
            w.write_bit(1);
            w.write_int32(0);
            w.write_bits(0, 8);
            w.write_int32(0);
            w.write_int32(0);
            w.write_int32(0);
            for (int i = 0; i < 4; ++i) w.write_uint32(0);
            ChatMessageCodec::write_fstring(w, "");
            w.write_int32(2);  // needs 2 * 160 = 320 bits
            for (size_t b = 0; b < CitizenshipWindowCodec::kAltMinBits; ++b) w.write_bit(0);
            assert(!CitizenshipWindowCodec::decode(w.data(), w.bit_pos(), 0).has_value());
        }
    }

    // 9. Truncation at progressive structural boundaries
    {
        const auto valid_block = CitizenshipWindowCodec::encode(CitizenshipWindowCodec::fresh_mayor(CitizenshipGuid{1, 2, 3, 4}, "Zedoru"));
        const size_t total = valid_block.bit_pos();
        assert(total == 977u);

        const size_t trunc_points[] = {0, 1, 32, 33, 41, 73, 105, 137, 300, 600, total - 1};
        for (size_t pts : trunc_points) {
            assert(!CitizenshipWindowCodec::decode(valid_block.data(), pts, 0).has_value());
        }
        assert(CitizenshipWindowCodec::decode(valid_block.data(), total, 0).has_value());
    }

    // 10. own_mayor_window edges and CharacterGuidCodec parse fallbacks
    {
        constexpr int64_t kMayorNode = 0x12345678LL;
        constexpr int64_t kCitizenNode = 0x87654321LL;
        const std::string valid_id = "0123456789abcdef0123456789abcdef";
        const CitizenshipGuid expected_id_guid = {0x01234567u, 0x89abcdefu, 0x01234567u, 0x89abcdefu};

        // Mayor != 0 and citizen == 0 (mayor only) answers nullopt.
        assert(!CitizenshipWindowCodec::own_mayor_window(kMayorNode, 0, valid_id, "MayorZed").has_value());

        // Mayor == 0 and citizen != 0 (citizen only) answers nullopt.
        assert(!CitizenshipWindowCodec::own_mayor_window(0, kCitizenNode, valid_id, "MayorZed").has_value());

        // Neither (0, 0) answers nullopt.
        assert(!CitizenshipWindowCodec::own_mayor_window(0, 0, valid_id, "MayorZed").has_value());

        // Mismatched node IDs answers nullopt.
        assert(!CitizenshipWindowCodec::own_mayor_window(kMayorNode, kCitizenNode, valid_id, "MayorZed").has_value());

        // Negative matching node IDs (-99, -99) passes mayor == citizen != 0.
        const auto neg_node_res = CitizenshipWindowCodec::own_mayor_window(-99, -99, valid_id, "MayorZed");
        assert(neg_node_res.has_value());
        assert((neg_node_res->character.guid == expected_id_guid));

        // Valid mayor and valid character ID parses guid and sets name.
        const auto mayor_res = CitizenshipWindowCodec::own_mayor_window(kMayorNode, kMayorNode, valid_id, "MayorZed");
        assert(mayor_res.has_value());
        assert((mayor_res->character.guid == expected_id_guid));
        assert(mayor_res->character.name == "MayorZed");

        // Invalid character_id falls back to all-zero GUID:
        // Empty string
        const auto empty_id_res = CitizenshipWindowCodec::own_mayor_window(kMayorNode, kMayorNode, "", "MayorZed");
        assert(empty_id_res.has_value());
        assert((empty_id_res->character.guid == CitizenshipGuid{0, 0, 0, 0}));

        // Non-hex string
        const auto non_hex_res = CitizenshipWindowCodec::own_mayor_window(kMayorNode, kMayorNode, "invalid_non_hex_guid_string_32ch", "MayorZed");
        assert(non_hex_res.has_value());
        assert((non_hex_res->character.guid == CitizenshipGuid{0, 0, 0, 0}));

        // Short string
        const auto short_id_res = CitizenshipWindowCodec::own_mayor_window(kMayorNode, kMayorNode, "012345", "MayorZed");
        assert(short_id_res.has_value());
        assert((short_id_res->character.guid == CitizenshipGuid{0, 0, 0, 0}));

        // All-zero GUID string
        const auto zero_str_res = CitizenshipWindowCodec::own_mayor_window(kMayorNode, kMayorNode, std::string(32, '0'), "MayorZed");
        assert(zero_str_res.has_value());
        assert((zero_str_res->character.guid == CitizenshipGuid{0, 0, 0, 0}));

        // Empty mayor name preserved.
        const auto empty_name_res = CitizenshipWindowCodec::own_mayor_window(kMayorNode, kMayorNode, valid_id, "");
        assert(empty_name_res.has_value());
        assert(empty_name_res->character.name.empty());
    }

    // 11. fresh_mayor and citizen_window invariants
    {
        // fresh_mayor with empty name is exactly 921 bits.
        const CitizenshipGuid test_guid = {0x11223344u, 0x55667788u, 0x99AABBCCu, 0xDDEEFF00u};
        const auto fresh_empty_name = CitizenshipWindowCodec::fresh_mayor(test_guid, "");
        const auto enc_empty_fresh = CitizenshipWindowCodec::encode(fresh_empty_name);
        assert(enc_empty_fresh.bit_pos() == 921u);

        // Verify all 15 fresh_mayor fields.
        assert(fresh_empty_name.election_state == 4);
        assert(fresh_empty_name.countdown == 0);
        assert((fresh_empty_name.character.guid == test_guid));
        assert(fresh_empty_name.character.name.empty());
        assert(fresh_empty_name.character.alts.empty());
        assert(fresh_empty_name.character.dues_paid == 0);
        assert(fresh_empty_name.character.dues_required == 0);
        assert(fresh_empty_name.character.level_impact == 5.0);
        assert(fresh_empty_name.character.rank_impact == 1.36);
        assert(fresh_empty_name.character.non_property_owner_impact == 1.0);
        assert(fresh_empty_name.character.i80 == 0);
        assert(fresh_empty_name.character.dues_overdue == false);
        assert(fresh_empty_name.character.citizenship_rank == 34);
        assert(fresh_empty_name.character.player_level == 13);
        assert(fresh_empty_name.character.highest_character_level == 25);
        assert(fresh_empty_name.character.property_ownership_state == 2);
        assert(fresh_empty_name.dues.due == 0 && fresh_empty_name.dues.overdue == 0 && fresh_empty_name.dues.flag == 1);
        assert(fresh_empty_name.notifications.empty() && fresh_empty_name.map08.empty() && fresh_empty_name.map58.empty());

        // citizen_window preserves custom character and dues, setting election_state 4 and countdown 0.
        CitizenshipCharacterBlock custom_c{};
        custom_c.guid = test_guid;
        custom_c.name = "CitizenBob";
        custom_c.dues_paid = 50;
        custom_c.dues_required = 100;
        custom_c.level_impact = 4.2;
        custom_c.rank_impact = 1.8;
        custom_c.non_property_owner_impact = 1.0;
        custom_c.i80 = 12345;
        custom_c.dues_overdue = true;
        custom_c.citizenship_rank = 12;
        custom_c.player_level = 18;
        custom_c.highest_character_level = 22;
        custom_c.property_ownership_state = 1;

        CitizenshipDues custom_d{};
        custom_d.due = 500000;
        custom_d.overdue = 600000;
        custom_d.flag = 3;

        const auto cwin = CitizenshipWindowCodec::citizen_window(custom_c, custom_d);
        assert(cwin.election_state == 4);
        assert(cwin.countdown == 0);
        assert(cwin.notifications.empty() && cwin.map08.empty() && cwin.map58.empty());
        assert(cwin.character.name == "CitizenBob");
        assert(cwin.character.dues_paid == 50 && cwin.character.dues_required == 100);
        assert(cwin.character.dues_overdue == true);
        assert(cwin.dues.due == 500000 && cwin.dues.overdue == 600000 && cwin.dues.flag == 3);
    }

    // 12. Non-zero pos offset and stream concatenation
    {
        // Decoding payload at non-zero start bit position.
        BunchWriter stream;
        stream.write_bits(0x1555u, 13);
        const auto fresh = CitizenshipWindowCodec::fresh_mayor(CitizenshipGuid{5, 6, 7, 8}, "MayorZ");
        const auto fresh_enc = CitizenshipWindowCodec::encode(fresh);
        stream.write_bit_range(fresh_enc.data(), 0, fresh_enc.bit_pos());

        const auto dec_shifted = CitizenshipWindowCodec::decode(stream.data(), stream.bit_pos(), 13);
        assert(dec_shifted.has_value());
        assert((dec_shifted->character.guid == CitizenshipGuid{5, 6, 7, 8}));
        assert(dec_shifted->character.name == "MayorZ");
        assert(dec_shifted->election_state == 4);

        // Concatenated streams in a single buffer decoded sequentially at respective bit offsets.
        BunchWriter stream_seq;
        const auto w1 = CitizenshipWindowCodec::fresh_mayor(CitizenshipGuid{1, 1, 1, 1}, "FirstMayor");
        const auto w2 = CitizenshipWindowCodec::fresh_mayor(CitizenshipGuid{2, 2, 2, 2}, "SecondMayor");
        const auto e1 = CitizenshipWindowCodec::encode(w1);
        const auto e2 = CitizenshipWindowCodec::encode(w2);
        stream_seq.write_bit_range(e1.data(), 0, e1.bit_pos());
        stream_seq.write_bit_range(e2.data(), 0, e2.bit_pos());

        const auto dec1 = CitizenshipWindowCodec::decode(stream_seq.data(), e1.bit_pos(), 0);
        assert(dec1.has_value());
        assert(dec1->character.name == "FirstMayor");
        assert((dec1->character.guid == CitizenshipGuid{1, 1, 1, 1}));

        const auto dec2 = CitizenshipWindowCodec::decode(stream_seq.data(), stream_seq.bit_pos(), e1.bit_pos());
        assert(dec2.has_value());
        assert(dec2->character.name == "SecondMayor");
        assert((dec2->character.guid == CitizenshipGuid{2, 2, 2, 2}));
    }

    std::cout << "test_citizenship_window_codec_edges: ok\n";
    return 0;
}
