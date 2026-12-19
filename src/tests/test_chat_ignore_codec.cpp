#undef NDEBUG
#include "features/chat_ignore/wire/chat_ignore_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"

#include <array>
#include <cassert>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using aoc::chat_ignore::Action;
using aoc::chat_ignore::ChatIgnoreCodec;
using aoc::chat_ignore::NameChange;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ChatMessageCodec;
using aoc::protocol::emit::RpcParameterWriter;

namespace {

// Captured parameter/property windows, realigned to bit0. Source:
// aoc_tank_everything_20260203_211909.pcap, SHA256
// e4a040e685a8959b807bc68c0f4e3f4b9b70ae5b653a186f5ce8a0612972220c.
// Preserved recovery archive/probe provenance: docs/chat-ignore.md.
// C>S frames29673(field690) and29977(field776), both name Elta, 73bits.
constexpr std::array<uint8_t, 10> kName = {0x0b,0x00,0x00,0x00,0x8a,0xd8,0xe8,0xc2,0x00,0x00};
// S>C frame29680(field164 AddedToIgnore), frame29983(RemovedFromIgnore), 77bits.
constexpr std::array<uint8_t, 10> kAdded = {0xbb,0x00,0x00,0x00,0xa0,0x88,0x8d,0x2e,0x0c,0x00};
constexpr std::array<uint8_t, 10> kRemoved = {0xbd,0x00,0x00,0x00,0xa0,0x88,0x8d,0x2e,0x0c,0x00};
// Same two frames, OwnerInfo rep streams: append Elta to slot19, then truncate
// to18 slots. The capture does NOT supply the other18 names in this window.
constexpr std::array<uint8_t, 16> kAppend = {
    0x44,0x27,0x00,0x4c,0x0a,0x00,0x00,0x00,0x8a,0xd8,0xe8,0xc2,0x00,0x00,0x00,0x00};
constexpr std::array<uint8_t, 6> kTruncate = {0x44,0x25,0x00,0x00,0x00,0x00};

template <size_t N>
void captured(const BunchWriter& actual, const std::array<uint8_t, N>& bytes, size_t bits) {
    assert(actual.bit_pos() == bits);
    for (size_t i = 0; i < bits; ++i)
        assert(((actual.data()[i / 8] >> (i % 8)) & 1) == ((bytes[i / 8] >> (i % 8)) & 1));
}

template <class F>
void rejects(F&& action) {
    bool threw = false;
    try { action(); } catch (const std::invalid_argument&) { threw = true; }
    assert(threw);
}

struct NamesRead {
    uint16_t length = 0;
    std::vector<NameChange> changed;
};

NamesRead read_names(const uint8_t* data, size_t bytes, size_t bits) {
    size_t pos = 0;
    const auto u = [&](int width) {
        assert(pos <= bits && static_cast<size_t>(width) <= bits - pos);
        return ue5::read_bits(data, bytes, pos, width);
    };
    const auto sip = [&] {
        const auto value = ue5::read_sip(data, bytes, pos);
        assert(pos <= bits);
        return value;
    };
    assert(u(1) == 0);
    assert(sip() == 81);
    NamesRead result;
    result.length = static_cast<uint16_t>(u(16));
    uint64_t index = sip();
    while (index) {
        assert(index <= result.length);
        result.changed.push_back({static_cast<uint16_t>(index), ChatMessageCodec::read_fstring(data, bits, pos)});
        index = sip();
    }
    assert(sip() == 0);
    assert(pos == bits);
    return result;
}

BunchWriter name_parameter(const std::string& name) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& value) { ChatMessageCodec::write_fstring(value, name); });
    return out;
}

}  // namespace

int main() {
    assert(ChatIgnoreCodec::handles(690));
    assert(ChatIgnoreCodec::handles(776));
    for (const uint32_t field : {689u,691u,692u,693u,777u,371u}) assert(!ChatIgnoreCodec::handles(field));

    for (const uint32_t field : {690u,776u}) {
        const auto read = ChatIgnoreCodec::read_request(field, kName.data(), kName.size(), 73, 0);
        assert(read && read->name == "Elta");
        assert(read->action == (field == 690 ? Action::Add : Action::Remove));
        captured(name_parameter(read->name), kName, 73);
        // Every shorter declared parameter range rejects, including cuts in the
        // presence bit, signed length, content and final NUL.
        for (size_t bits = 0; bits < 73; ++bits)
            assert(!ChatIgnoreCodec::read_request(field, kName.data(), kName.size(), bits, 0));
        for (size_t bytes = 0; bytes < kName.size(); ++bytes)
            assert(!ChatIgnoreCodec::read_request(field, kName.data(), bytes, 73, 0));
        assert(!ChatIgnoreCodec::read_request(field, kName.data(), kName.size(), 74, 0));
        assert(!ChatIgnoreCodec::read_request(field, kName.data(), kName.size(), 73, 74));
        assert(!ChatIgnoreCodec::read_request(field, nullptr, kName.size(), 73, 0));

        BunchWriter prefixed;
        prefixed.write_bits(5, 3);
        prefixed.write_bit_range(kName.data(), 0, 73);
        const auto offset = ChatIgnoreCodec::read_request(field, prefixed.data(), prefixed.byte_size(), prefixed.bit_pos(), 3);
        assert(offset && offset->name == "Elta");

        const std::array<uint8_t, 1> omitted{0};
        const auto absent = ChatIgnoreCodec::read_request(field, omitted.data(), omitted.size(), 1, 0);
        assert(absent && absent->name.empty());
        const auto empty = name_parameter("");
        const auto empty_read = ChatIgnoreCodec::read_request(field, empty.data(), empty.byte_size(), empty.bit_pos(), 0);
        assert(empty_read && empty_read->name.empty());
        const auto unicode = name_parameter("\xc3\x89lta\xf0\x9f\x8c\x99");
        const auto unicode_read = ChatIgnoreCodec::read_request(field, unicode.data(), unicode.byte_size(), unicode.bit_pos(), 0);
        assert(unicode_read && unicode_read->name == "\xc3\x89lta\xf0\x9f\x8c\x99");

        BunchWriter malformed;
        malformed.write_bit(1);
        malformed.write_int32(2);
        malformed.write_uint8('A');
        malformed.write_uint8('B');  // no NUL
        assert(!ChatIgnoreCodec::read_request(field, malformed.data(), malformed.byte_size(), malformed.bit_pos(), 0));
        const auto excessive = name_parameter(std::string(ChatMessageCodec::kMaxStringChars, 'A'));
        assert(!ChatIgnoreCodec::read_request(field, excessive.data(), excessive.byte_size(), excessive.bit_pos(), 0));
    }
    // The legacy ServerIgnoreList command uses a different GUID/name store;
    // docs/chat-ignore.md. It must not refresh the modern character-name array.
    assert(!ChatIgnoreCodec::read_request(692, nullptr, 0, 0, 0));
    assert(!ChatIgnoreCodec::read_request(692, kName.data(), kName.size(), 1, 0));
    assert(!ChatIgnoreCodec::read_request(689, kName.data(), kName.size(), 73, 0));
    assert(!ChatIgnoreCodec::read_request(690, kName.data(), kName.size(), std::numeric_limits<size_t>::max(), 0));

    const auto append_read = read_names(kAppend.data(), kAppend.size(), 121);
    assert(append_read.length == 19 && append_read.changed.size() == 1);
    assert(append_read.changed[0].index == 19 && append_read.changed[0].name == "Elta");
    captured(ChatIgnoreCodec::ignored_names_delta(append_read.length, append_read.changed), kAppend, 121);
    const auto truncate_read = read_names(kTruncate.data(), kTruncate.size(), 41);
    assert(truncate_read.length == 18 && truncate_read.changed.empty());
    captured(ChatIgnoreCodec::ignored_names_delta(truncate_read.length, truncate_read.changed), kTruncate, 41);

    const std::vector<std::string> names{"Elta", "Another", "\xc3\x89lta\xf0\x9f\x8c\x99"};
    const auto full = ChatIgnoreCodec::ignored_names_properties(names);
    const auto full_read = read_names(full.data(), full.byte_size(), full.bit_pos());
    assert(full_read.length == names.size() && full_read.changed.size() == names.size());
    for (size_t i = 0; i < names.size(); ++i)
        assert(full_read.changed[i].index == i + 1 && full_read.changed[i].name == names[i]);
    const auto cleared = ChatIgnoreCodec::ignored_names_properties({});
    const auto cleared_read = read_names(cleared.data(), cleared.byte_size(), cleared.bit_pos());
    assert(cleared_read.length == 0 && cleared_read.changed.empty());
    rejects([] { ChatIgnoreCodec::ignored_names_delta(1, {{0,"Elta"}}); });
    rejects([] { ChatIgnoreCodec::ignored_names_delta(1, {{2,"Elta"}}); });
    rejects([] { ChatIgnoreCodec::ignored_names_delta(2, {{2,"A"},{1,"B"}}); });
    rejects([] { ChatIgnoreCodec::ignored_names_delta(2, {{1,"A"},{1,"B"}}); });
    rejects([] { ChatIgnoreCodec::ignored_names_properties(std::vector<std::string>(65536)); });

    captured(ChatIgnoreCodec::response_parameters(true, "Elta"), kAdded, 77);
    captured(ChatIgnoreCodec::response_parameters(false, "Elta"), kRemoved, 77);
    std::cout << "test_chat_ignore_codec: captured add/remove/list deltas and responses round-trip; bounded requests pass\n";
}
