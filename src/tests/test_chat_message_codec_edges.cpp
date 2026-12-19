// Edges of the chat codec's FString path: the SDK's DEFAULT category, a
// multi-byte character in the first position, a lead byte with no
// continuation, a non-BMP character written out, and a supplementary code
// point decoded from a UTF-16 surrogate pair.
#include "protocol/emit/chat_message_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace aoc::protocol::emit;

namespace {
// The int32 length word a negative (UTF-16) FString carries: -(characters + 1).
uint32_t neg_length(size_t units) { return static_cast<uint32_t>(-static_cast<int32_t>(units + 1)); }

// A wide FString as the client writes it: int32 count, the units, the NUL.
std::vector<uint8_t> wide_fstring(const std::vector<char16_t>& units) {
    BunchWriter out;
    out.write_int32(-static_cast<int32_t>(units.size() + 1));
    for (const char16_t unit : units) out.write_uint16(static_cast<uint16_t>(unit));
    out.write_uint16(0);
    return out.bytes();
}
} // namespace

int main() {
    // DEFAULT is 2 in the SDK's EChatCategory (client type layout,
    // the dump chat_message_codec.h:47 numbers its six values from), so a line
    // carrying it puts 2 in the batch's 8-bit category field.
    assert(static_cast<uint8_t>(ChatCategory::Default) == 2);
    const ChatLine plain{"plain", "Server", static_cast<uint8_t>(ChatCategory::Default), "", false};
    const auto plain_batch = ChatMessageCodec::receive_messages({plain});
    size_t pos = 0;
    assert(ue5::read_bits(plain_batch.data(), plain_batch.byte_size(), pos, 1) == 1);
    assert(ue5::read_bits(plain_batch.data(), plain_batch.byte_size(), pos, 16) == 1);
    assert(ChatMessageCodec::read_fstring(plain_batch.data(), plain_batch.bit_pos(), pos) == "plain");
    assert(ChatMessageCodec::read_fstring(plain_batch.data(), plain_batch.bit_pos(), pos) == "Server");
    assert(ue5::read_bits(plain_batch.data(), plain_batch.byte_size(), pos, 8) == 2);

    // "ü" is U+00FC = C3 BC, and its lead byte sits at index 0: utf16() reads the
    // continuation because 0 + 1 + 0 < utf8.size(), giving (0x03 << 6) | 0x3C =
    // 0x00FC. One unit, so the length word is -(1 + 1) and 64 bits follow.
    BunchWriter u_fc;
    ChatMessageCodec::write_fstring(u_fc, "\xC3\xBC");
    assert(u_fc.bit_pos() == 32 + 16 * 2);
    pos = 0;
    assert(ue5::read_bits(u_fc.data(), u_fc.byte_size(), pos, 32) == neg_length(1));
    assert(ue5::read_bits(u_fc.data(), u_fc.byte_size(), pos, 16) == 0x00FCu);
    assert(ue5::read_bits(u_fc.data(), u_fc.byte_size(), pos, 16) == 0x0000u);
    pos = 0;
    assert(ChatMessageCodec::read_fstring(u_fc.data(), u_fc.bit_pos(), pos) == "\xC3\xBC");

    // "€" is U+20AC = E2 82 AC: (0x02 << 12) | (0x02 << 6) | 0x2C = 0x20AC from
    // the two continuation bytes at indices 1 and 2, read under 0 + 1 + k < size.
    BunchWriter euro;
    ChatMessageCodec::write_fstring(euro, "\xE2\x82\xAC");
    assert(euro.bit_pos() == 32 + 16 * 2);
    pos = 0;
    assert(ue5::read_bits(euro.data(), euro.byte_size(), pos, 32) == neg_length(1));
    assert(ue5::read_bits(euro.data(), euro.byte_size(), pos, 16) == 0x20ACu);
    assert(ue5::read_bits(euro.data(), euro.byte_size(), pos, 16) == 0x0000u);
    pos = 0;
    assert(ChatMessageCodec::read_fstring(euro.data(), euro.bit_pos(), pos) == "\xE2\x82\xAC");

    // A lead byte whose continuation byte is missing: the bound 1 + 1 + 0 < 2
    // is false, so the C3 contributes only its 5 payload bits and stands for
    // U+0003 beside the 'a'.
    BunchWriter tail;
    ChatMessageCodec::write_fstring(tail, "a\xC3");
    assert(tail.bit_pos() == 32 + 16 * 3);
    pos = 0;
    assert(ue5::read_bits(tail.data(), tail.byte_size(), pos, 32) == neg_length(2));
    assert(ue5::read_bits(tail.data(), tail.byte_size(), pos, 16) == 0x0061u);
    assert(ue5::read_bits(tail.data(), tail.byte_size(), pos, 16) == 0x0003u);
    assert(ue5::read_bits(tail.data(), tail.byte_size(), pos, 16) == 0x0000u);

    // U+1F600 is F0 9F 98 80, so code 0x1F600 is above 0x10000 and utf16()
    // splits it: 0xD800 + (0xF600 >> 10) = 0xD83D and 0xDC00 + (0xF600 & 0x3FF)
    // = 0xDE00. Two units, so the length word is -(2 + 1).
    BunchWriter grin;
    ChatMessageCodec::write_fstring(grin, "\xF0\x9F\x98\x80");
    assert(grin.bit_pos() == 32 + 16 * 3);
    pos = 0;
    assert(ue5::read_bits(grin.data(), grin.byte_size(), pos, 32) == neg_length(2));
    assert(ue5::read_bits(grin.data(), grin.byte_size(), pos, 16) == 0xD83Du);
    assert(ue5::read_bits(grin.data(), grin.byte_size(), pos, 16) == 0xDE00u);
    assert(ue5::read_bits(grin.data(), grin.byte_size(), pos, 16) == 0x0000u);
    pos = 0;
    assert(ChatMessageCodec::read_fstring(grin.data(), grin.bit_pos(), pos) == "\xF0\x9F\x98\x80");

    // The read side: a supplementary code point arrives from the client as the
    // surrogate pair 0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00) and goes
    // back out as the four UTF-8 bytes 0xF0 | (code >> 18) and 0x80 | each
    // following 6-bit group.
    const auto u10000 = wide_fstring(std::vector<char16_t>{0xD800, 0xDC00});
    pos = 0;
    assert(ChatMessageCodec::read_fstring(u10000.data(), u10000.size() * 8, pos) == "\xF0\x90\x80\x80");
    const auto grin_pair = wide_fstring(std::vector<char16_t>{0xD83D, 0xDE00});
    pos = 0;
    assert(ChatMessageCodec::read_fstring(grin_pair.data(), grin_pair.size() * 8, pos) == "\xF0\x9F\x98\x80");
    const auto u1f4a9 = wide_fstring(std::vector<char16_t>{0xD83D, 0xDCA9});
    pos = 0;
    assert(ChatMessageCodec::read_fstring(u1f4a9.data(), u1f4a9.size() * 8, pos) == "\xF0\x9F\x92\xA9");
    const auto u10ffff = wide_fstring(std::vector<char16_t>{0xDBFF, 0xDFFF});
    pos = 0;
    assert(ChatMessageCodec::read_fstring(u10ffff.data(), u10ffff.size() * 8, pos) == "\xF4\x8F\xBF\xBF");

    // A high surrogate with no low surrogate after it keeps its own value: the
    // pair needs i + 1 < units.size(), so U+D83D is encoded on three bytes as
    // 0xE0 | (0xD83D >> 12) = 0xED, 0x80 | ((0xD83D >> 6) & 0x3F) = 0xA0 and
    // 0x80 | (0xD83D & 0x3F) = 0xBD.
    const auto lone_high = wide_fstring(std::vector<char16_t>{0xD83D});
    pos = 0;
    assert(ChatMessageCodec::read_fstring(lone_high.data(), lone_high.size() * 8, pos) == "\xED\xA0\xBD");

    std::cout << "test_chat_message_codec_edges: ok\n";
    return 0;
}
