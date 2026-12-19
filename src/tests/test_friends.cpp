// The friends list (docs/friends.md, #191, #1754): retail PCAP bit-exact wire parity, FastArray delta
// chaining + explicit deletes, deferred post-bootstrap delivery + retry, callout notifications, and GameServer wiring pins.
#include "features/friends/net/friends_service.h"
#include "features/friends/wire/friends_codec.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"
#include "tests/source_pins.h"

#undef NDEBUG
#include <cassert>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace aoc::friends;

namespace {

const std::string kAnn = "0000000a0000000b0000000c0000000d", kBob = "0000001a0000001b0000001c0000001d",
                  kCat = "0000002a0000002b0000002c0000002d";

// protocol observations from wire fixture:
// - social/friend_management/aoc_rogue_add_friend_20260204_080915.pcap (pkts 640, 645, 648, 656, 1068)
// - ui_menues_inventory_management/social_menu/aoc_rogue_social_menu_ui_20260204_080754_hexdump.txt (pkt 717)
constexpr uint8_t kRetailFriendsFields1068[] = {
    0xb2, 0x88, 0x10, 0x03, 0x00, 0x00, 0xe0, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00,
    0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x60, 0x76, 0x8d, 0x60, 0x28, 0x75, 0x49, 0xab, 0xcc, 0x75,
    0xc0, 0x61, 0xd2, 0xad, 0x21, 0x69, 0xcf, 0x00, 0x00, 0x00, 0x80, 0x28, 0x2d, 0x6c, 0xec, 0x0d,
    0x00, 0x03, 0x00, 0x00, 0xa0, 0x80, 0x04, 0x00, 0x00, 0x80, 0xa6, 0x3c, 0x3a, 0xb4, 0xb4, 0xb1,
    0x30, 0x36, 0x80, 0xd4, 0x8a, 0x82, 0x69, 0x00, 0x00, 0x00, 0x00, 0x01};
constexpr size_t kRetailFriendsFields1068Bits = 601;

constexpr uint8_t kRetailCheckName423Pkt640[] = {0x0d, 0x00, 0x00, 0x00, 0x88, 0xd2, 0xc2, 0xc6, 0xde, 0x00, 0x00};
constexpr size_t kRetailCheckName423Pkt640Bits = 81;

constexpr uint8_t kRetailSendReq837Pkt645[] = {0x0d, 0x00, 0x00, 0x00, 0x88, 0xd2, 0xc2, 0xc6, 0xde, 0x00, 0x00};
constexpr size_t kRetailSendReq837Pkt645Bits = 81;

constexpr uint8_t kRetailCheckReply131Pkt648[] = {0x0d, 0x00, 0x00, 0x00, 0x88, 0xd2, 0xc2, 0xc6, 0xde, 0x00, 0x02};
constexpr size_t kRetailCheckReply131Pkt648Bits = 82;

constexpr uint8_t kRetailSendingFriendCallout115Pkt656[] = {
    0x0b, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x04, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x04, 0x10, 0x00, 0x00,
    0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0xaa, 0x92, 0x00, 0x2a, 0x00, 0x00, 0x00, 0xa6, 0xca, 0xdc, 0xc8, 0xd2,
    0xdc, 0xce, 0x8c, 0xe4, 0xd2, 0xca, 0xdc, 0xc8, 0xa4, 0xca, 0xe2, 0xea, 0xca, 0xe6, 0xe8, 0x00, 0x38, 0x00,
    0x00, 0x00, 0x8c, 0xe4, 0xd2, 0xca, 0xdc, 0xc8, 0x40, 0xe4, 0xca, 0xe2, 0xea, 0xca, 0xe6, 0xe8, 0x40, 0xe6,
    0xca, 0xdc, 0xe8, 0x40, 0xe8, 0xde, 0x40, 0xf6, 0x60, 0xfa, 0x5c, 0x00, 0x02, 0x00, 0x00, 0x00, 0x08, 0x04,
    0x00, 0x00, 0x00, 0xfe, 0x03, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x88, 0xd2, 0xc2, 0xc6, 0xde, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x08, 0x21, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0xa5, 0xb0,
    0x1a, 0x38, 0xe6, 0x8d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0xc5, 0xf1, 0xa9, 0x14, 0xb4, 0xd5,
    0x4d, 0x3d, 0x6c, 0x7e, 0x2b, 0x89, 0x3e, 0xae, 0x07};
constexpr size_t kRetailSendingFriendCallout115Pkt656Bits = 2084;

constexpr uint8_t kRetailCharNotExistCallout115Pkt717[] = {
    0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x04, 0x10, 0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0xaa, 0x92, 0x00, 0x2c, 0x00, 0x00,
    0x00, 0x86, 0xd0, 0xc2, 0xe4, 0xc2, 0xc6, 0xe8, 0xca, 0xe4, 0x88, 0xde, 0xca, 0xe6, 0x9c, 0xde,
    0xe8, 0x8a, 0xf0, 0xd2, 0xe6, 0xe8, 0x00, 0x44, 0x00, 0x00, 0x00, 0xa8, 0xd0, 0xca, 0x40, 0xc6,
    0xd0, 0xc2, 0xe4, 0xc2, 0xc6, 0xe8, 0xca, 0xe4, 0x40, 0xf6, 0x60, 0xfa, 0x40, 0xc8, 0xde, 0xca,
    0xe6, 0x40, 0xdc, 0xde, 0xe8, 0x40, 0xca, 0xf0, 0xd2, 0xe6, 0xe8, 0x5c, 0x00, 0x02, 0x00, 0x00,
    0x00, 0x08, 0x04, 0x00, 0x00, 0x00, 0xfe, 0x03, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0xd0,
    0xca, 0xd8, 0xd8, 0xde, 0xd8, 0x82, 0x9e, 0x86, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00,
    0x00, 0x48, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xac, 0xa8, 0xaf, 0x17, 0x38, 0xe6, 0x8d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x70,
    0x62, 0x8a, 0x7b, 0xd0, 0xfd, 0x24, 0x56, 0x80, 0x4c, 0x7d, 0xb3, 0x68, 0xb1, 0x87, 0x5e, 0x01};
constexpr size_t kRetailCharNotExistCallout115Pkt717Bits = 2172;

struct BitCursor {
    const uint8_t* data;
    size_t len;
    size_t end;
    size_t pos = 0;

    uint64_t bits(int n) {
        assert(pos + static_cast<size_t>(n) <= end);
        return ue5::read_bits(data, len, pos, n);
    }
    uint64_t sip() {
        uint64_t value = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            const uint64_t byte = bits(8);
            value |= (byte >> 1) << shift;
            if (!(byte & 1)) return value;
        }
        assert(false && "SIP exceeded 5 bytes");
        return value;
    }
    uint32_t serialize_int(uint32_t bound) {
        uint32_t value = 0;
        for (uint32_t mask = 1; mask && value + mask < bound; mask <<= 1)
            if (bits(1)) value |= mask;
        return value;
    }
    Guid guid() {
        Guid out{};
        for (auto& w : out) w = static_cast<uint32_t>(bits(32));
        return out;
    }
    std::string fstring() { return aoc::protocol::emit::ChatMessageCodec::read_fstring(data, end, pos); }
};

struct DecodedDelta {
    uint64_t component = 0;
    uint32_t field = 0;
    uint32_t leading_bit = 0;
    uint32_t array_key = 0;
    int32_t base_key = 0;
    std::vector<uint32_t> deleted_ids;
    std::vector<std::pair<uint32_t, FriendWire>> friends;
    std::vector<std::pair<uint32_t, RequestWire>> requests;
};

DecodedDelta decode_social_block(const aoc::protocol::emit::BunchWriter& block) {
    BitCursor in{block.data(), block.byte_size(), block.bit_pos(), 0};
    assert(in.bits(1) == 0);   // custom delta
    assert(in.bits(1) == 0);   // subobject
    DecodedDelta out;
    out.component = in.bits(64);
    assert(in.bits(32) == 0);
    assert(in.bits(32) == 0);
    assert(in.bits(1) == 1);   // stably named
    const uint64_t fields_bits = in.sip();
    assert(in.pos + fields_bits == in.end);
    out.field = in.serialize_int(FriendsCodec::kFieldMax);
    const uint64_t payload_bits = in.sip();
    assert(in.pos + payload_bits == in.end);
    out.leading_bit = static_cast<uint32_t>(in.bits(1));
    out.array_key = static_cast<uint32_t>(in.bits(32));
    out.base_key = static_cast<int32_t>(static_cast<uint32_t>(in.bits(32)));
    const uint32_t num_deleted = static_cast<uint32_t>(in.bits(32));
    const uint32_t num_changed = static_cast<uint32_t>(in.bits(32));
    for (uint32_t i = 0; i < num_deleted; ++i) out.deleted_ids.push_back(static_cast<uint32_t>(in.bits(32)));
    for (uint32_t i = 0; i < num_changed; ++i) {
        const uint32_t id = static_cast<uint32_t>(in.bits(32));
        if (out.field == FriendsCodec::kFriendsListField) {
            FriendWire f;
            f.guid = in.guid();
            f.name = in.fstring();
            f.level = static_cast<int32_t>(static_cast<uint32_t>(in.bits(32)));
            f.archetype = static_cast<uint8_t>(in.bits(FriendsCodec::kClassBits));
            assert(in.bits(FriendsCodec::kClassBits) == 0);
            f.guild = in.fstring();
            f.online = in.bits(1) != 0;
            f.last_online = static_cast<int64_t>(in.bits(64));
            assert(in.bits(1) == 1);
            out.friends.emplace_back(id, std::move(f));
        } else {
            assert(out.field == FriendsCodec::kPendingRequestsField);
            RequestWire r;
            r.sender = in.guid();
            r.sender_name = in.fstring();
            r.recipient = in.guid();
            r.expires = static_cast<int64_t>(in.bits(64));
            out.requests.emplace_back(id, std::move(r));
        }
    }
    assert(in.pos == in.end);
    return out;
}

void assert_same_bits(const uint8_t* actual, size_t actual_offset, size_t actual_bits, const uint8_t* expected,
                      size_t expected_bits) {
    assert(actual_bits == expected_bits);
    for (size_t i = 0; i < expected_bits; ++i) {
        const size_t ap = actual_offset + i;
        const int a = (actual[ap >> 3] >> (ap & 7)) & 1;
        const int e = (expected[i >> 3] >> (i & 7)) & 1;
        assert(a == e);
    }
}

struct MemoryStore final : IFriendRepository {
    std::map<std::string, FriendCharacter> characters;
    std::set<std::pair<std::string, std::string>> friends;
    std::map<std::pair<std::string, std::string>, int64_t> requests;
    std::set<std::string> ignoring;
    int reads = 0;

    std::optional<FriendCharacter> find_by_name(const std::string& name) override {
        ++reads;
        for (const auto& [id, c] : characters) {
            std::string a = c.name, b = name;
            for (auto& ch : a) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            for (auto& ch : b) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (a == b) return c;
        }
        return std::nullopt;
    }
    std::optional<FriendCharacter> find_by_id(const std::string& id) override {
        ++reads;
        const auto it = characters.find(id);
        return it == characters.end() ? std::nullopt : std::optional<FriendCharacter>(it->second);
    }
    std::vector<FriendCharacter> friends_of(const std::string& id) override {
        ++reads;
        std::vector<FriendCharacter> out;
        for (const auto& [a, b] : friends)
            if (a == id) out.push_back(characters.at(b));
        return out;
    }
    std::vector<FriendRequestRow> requests_to(const std::string& id, int64_t now) override {
        ++reads;
        std::vector<FriendRequestRow> out;
        for (const auto& [pair, expires] : requests)
            if (pair.second == id && expires > now) out.push_back({characters.at(pair.first), id, expires});
        return out;
    }
    bool are_friends(const std::string& a, const std::string& b) override {
        ++reads;
        return friends.count({a, b}) != 0;
    }
    std::optional<int64_t> request_expiry(const std::string& s, const std::string& r) override {
        ++reads;
        const auto it = requests.find({s, r});
        return it == requests.end() ? std::nullopt : std::optional<int64_t>(it->second);
    }
    void add_request(const std::string& s, const std::string& r, int64_t e) override { requests[{s, r}] = e; }
    void befriend(const std::string& a, const std::string& b) override {
        requests.erase({a, b});
        requests.erase({b, a});
        friends.insert({a, b});
        friends.insert({b, a});
    }
    void remove_request(const std::string& s, const std::string& r) override { requests.erase({s, r}); }
    void unfriend(const std::string& a, const std::string& b) override {
        friends.erase({a, b});
        friends.erase({b, a});
    }
    bool ignores_requests(const std::string& id) override {
        ++reads;
        return ignoring.count(id) != 0;
    }
    void set_ignores_requests(const std::string& id, bool ignore) override {
        if (ignore) ignoring.insert(id);
        else ignoring.erase(id);
    }
};

template <typename Fn>
bool throws_invalid_argument(Fn&& fn) {
    try {
        fn();
        return false;
    } catch (const std::invalid_argument&) {
        return true;
    }
}

void test_retail_pcap_parity() {
    // 1. Retail `aoc_rogue_add_friend_20260204_080915.pcap` pkt 1068: SocialComponent field 2 FriendsList
    //    adding "Diaco" (key 24, base 23, 0 deletes, 1 changed, id 24, leading bit 1, 601 field bits).
    FriendWire diaco;
    diaco.guid = {0x43046bb3u, 0x655a4ba9u, 0x930e03aeu, 0x7b490d6eu};
    diaco.name = "Diaco";
    diaco.level = 24;
    diaco.archetype = 5;
    diaco.guild = "Mythical";
    diaco.online = true;
    diaco.last_online = 1770162900;
    const auto block = FriendsCodec::friends_block(1669446, 24, {diaco}, {24}, 23, {});
    BitCursor header{block.data(), block.byte_size(), block.bit_pos(), 0};
    assert(header.bits(1) == 0 && header.bits(1) == 0);
    assert(header.bits(64) == 1669446);
    assert(header.bits(32) == 0 && header.bits(32) == 0 && header.bits(1) == 1);
    const uint64_t fields_bits = header.sip();
    assert_same_bits(block.data(), header.pos, static_cast<size_t>(fields_bits), kRetailFriendsFields1068,
                     kRetailFriendsFields1068Bits);
    const auto decoded = decode_social_block(block);
    assert(decoded.field == FriendsCodec::kFriendsListField && decoded.leading_bit == 1);
    assert(decoded.array_key == 24 && decoded.base_key == 23 && decoded.deleted_ids.empty());
    assert(decoded.friends.size() == 1 && decoded.friends[0].first == 24 && decoded.friends[0].second == diaco);

    // 2. Retail RPCs 423 (pkt 640), 837 (pkt 645), and reply 131 (pkt 648).
    assert(FriendsCodec::read_name(kRetailCheckName423Pkt640, kRetailCheckName423Pkt640Bits, 0) ==
           std::optional<std::string>("Diaco"));
    assert(FriendsCodec::read_name(kRetailSendReq837Pkt645, kRetailSendReq837Pkt645Bits, 0) ==
           std::optional<std::string>("Diaco"));
    const auto reply_diaco = FriendsCodec::check_name_reply("Diaco", true);
    assert_same_bits(reply_diaco.data(), 0, reply_diaco.bit_pos(), kRetailCheckReply131Pkt648,
                     kRetailCheckReply131Pkt648Bits);

    // 3. Retail callout toasts: pkt 656 (SendingFriendRequest) and social_menu_ui pkt 717 (CharacterDoesNotExist).
    auto sent_callout = FriendsCodec::sending_request_callout("Diaco");
    sent_callout.creation_ticks = 639057605704700000ULL;
    sent_callout.key = {0x9f1c5001u, 0xdd5b414au, 0xb7e6c3d4u, 0x7ae3e892u};
    const auto sent_wire = aoc::protocol::emit::CalloutCodec::added(5, 3, 2, sent_callout);
    assert_same_bits(sent_wire.data(), 0, sent_wire.bit_pos(), kRetailSendingFriendCallout115Pkt656,
                     kRetailSendingFriendCallout115Pkt656Bits);

    auto missing_callout = FriendsCodec::character_not_found_callout("hellolAOC");
    missing_callout.creation_ticks = 639057604898360000ULL;
    missing_callout.key = {0x07b8a627u, 0x05624fddu, 0x8b37d4c8u, 0x15e87b16u};
    const auto missing_wire = aoc::protocol::emit::CalloutCodec::added(2, 0, 1, missing_callout);
    assert_same_bits(missing_wire.data(), 0, missing_wire.bit_pos(), kRetailCharNotExistCallout115Pkt717,
                     kRetailCharNotExistCallout115Pkt717Bits);

    // 4. Explicit deletes, UTF-16 character/guild names, and codec validation guards.
    const auto del_block = FriendsCodec::friends_block(0x1234, 7, {}, {}, 6, {24, 9});
    const auto del_decoded = decode_social_block(del_block);
    assert(del_decoded.leading_bit == 1 && del_decoded.array_key == 7 && del_decoded.base_key == 6);
    assert(del_decoded.deleted_ids == (std::vector<uint32_t>{24, 9}) && del_decoded.friends.empty());

    const std::string utf8_name = "S\xC3\xB6ren";
    aoc::protocol::emit::BunchWriter utf16_rpc;
    utf16_rpc.write_bit(1);
    aoc::protocol::emit::ChatMessageCodec::write_fstring(utf16_rpc, utf8_name);
    assert(FriendsCodec::read_name(utf16_rpc.data(), utf16_rpc.bit_pos(), 0) == std::optional<std::string>(utf8_name));
    FriendWire utf8_friend{*FriendsCodec::guid_of(kBob), utf8_name, 12, 4, "Valk\xC3\xBC""re", true, 1'800'000'000};
    const auto utf8_decoded = decode_social_block(FriendsCodec::friends_block(0x1234, 1, {utf8_friend}, {1}));
    assert(utf8_decoded.friends.size() == 1 && utf8_decoded.friends[0].second == utf8_friend);

    assert(FriendsCodec::id_of(*FriendsCodec::guid_of(kBob)) == kBob);
    aoc::protocol::emit::BunchWriter guid;
    guid.write_bit(1);
    const auto bob = *FriendsCodec::guid_of(kBob);
    for (const auto word : bob) guid.write_uint32(word);
    assert(FriendsCodec::read_guid(guid.data(), guid.bit_pos(), 0) == FriendsCodec::guid_of(kBob));
    assert(FriendsCodec::handles(423) && FriendsCodec::handles(837) && FriendsCodec::handles(980) &&
           !FriendsCodec::handles(838));
    const auto empty_reply = FriendsCodec::check_name_reply("", false);
    aoc::protocol::emit::RpcParameterReader empty_in(empty_reply.data(), empty_reply.bit_pos(), 0);
    assert(!empty_in.fstring(FriendsCodec::kMaxNameChars).has_value() && !empty_in.boolean());

    assert(throws_invalid_argument([&] { FriendsCodec::friends_block(0x1234, 1, {}, {}, -2, {}); }));
    assert(throws_invalid_argument([&] { FriendsCodec::friends_block(0x1234, 1, {}, {}, 0, {0}); }));
    assert(throws_invalid_argument([&] { FriendsCodec::friends_block(0x1234, 1, {diaco}, {}, 0, {}); }));
    std::cout << "  [ok] retail PCAP bit-exact parity (pkt 640/645/648/656/717/1068), deletes, and UTF-16 names\n";
}

void test_deferred_bootstrap_and_retry() {
    MemoryStore store;
    store.characters[kAnn] = {kAnn, "Ann", 30, "Mage", "", 100};
    store.characters[kBob] = {kBob, "Bob", 25, "Tank", "Valhalla", 200};
    store.befriend(kAnn, kBob);
    store.add_request(kCat, kAnn, 1'800'000'500);
    store.characters[kCat] = {kCat, "Cat", 10, "Bard", "", 300};

    int64_t now = 1'800'000'000;
    std::map<std::string, std::string> online{{kAnn, "a"}};
    std::map<std::string, bool> ready{{"a", false}};
    int fail_sends = 0;
    std::vector<DecodedDelta> sent_a;

    FriendsService::Hooks hooks;
    hooks.now = [&] { return now; };
    hooks.character_of = [&](const std::string& key) -> std::optional<std::string> {
        for (const auto& [c, k] : online)
            if (k == key) return c;
        return std::nullopt;
    };
    hooks.connection_of = [&](const std::string& c) -> std::optional<std::string> {
        const auto it = online.find(c);
        return it == online.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    hooks.ready = [&](const std::string& key) { return ready[key]; };
    hooks.social_component = [](const std::string&) -> uint64_t { return 0x1234; };
    hooks.send_block = [&](const std::string& key, const aoc::protocol::emit::BunchWriter& block) {
        if (fail_sends > 0) {
            --fail_sends;
            return false;
        }
        if (key == "a") sent_a.push_back(decode_social_block(block));
        return true;
    };
    hooks.archetype = [](const std::string&) -> uint8_t { return 8; };
    FriendsService service(store, hooks);

    // Before world_bootstrap_complete: entered() populates are_friends cache, defers wire traffic cleanly.
    service.entered("a");
    assert(sent_a.empty());
    assert(service.are_friends(kAnn, kBob));
    service.tick("a");
    assert(sent_a.empty());

    // Ready flips true, but the second block (PendingFriendRequests) transiently fails: FriendsList advances to key 1
    // while PendingFriendRequests stays dirty and retries on the next tick without re-sending FriendsList.
    ready["a"] = true;
    fail_sends = 0;
    int call_no = 0;
    hooks.send_block = [&](const std::string& key, const aoc::protocol::emit::BunchWriter& block) {
        ++call_no;
        if (call_no == 2) return false;
        if (key == "a") sent_a.push_back(decode_social_block(block));
        return true;
    };
    FriendsService retry_service(store, hooks);
    ready["a"] = false;
    retry_service.entered("a");
    assert(sent_a.empty());
    ready["a"] = true;
    retry_service.tick("a");
    assert(sent_a.size() == 1);
    assert(sent_a[0].field == FriendsCodec::kFriendsListField && sent_a[0].array_key == 1 && sent_a[0].base_key == -1);
    assert(sent_a[0].friends.size() == 1 && sent_a[0].friends[0].second.name == "Bob");

    retry_service.tick("a");
    assert(sent_a.size() == 2);
    assert(sent_a[1].field == FriendsCodec::kPendingRequestsField && sent_a[1].array_key == 1 && sent_a[1].base_key == -1);
    assert(sent_a[1].requests.size() == 1 && sent_a[1].requests[0].second.sender_name == "Cat");

    // Once clean, tick() performs zero database reads and sends zero blocks.
    const int reads_before = store.reads;
    retry_service.tick("a");
    assert(store.reads == reads_before && sent_a.size() == 2);

    // Relog resets array_key to 1 and base_key to -1 and restores both lists after readiness.
    retry_service.left("a");
    ready["a"] = false;
    retry_service.entered("a");
    assert(sent_a.size() == 2);
    ready["a"] = true;
    retry_service.tick("a");
    assert(sent_a.size() == 4);
    assert(sent_a[2].field == FriendsCodec::kFriendsListField && sent_a[2].array_key == 1 && sent_a[2].base_key == -1);
    assert(sent_a[3].field == FriendsCodec::kPendingRequestsField && sent_a[3].array_key == 1 && sent_a[3].base_key == -1);
    std::cout << "  [ok] deferred post-bootstrap delivery, partial-failure retry, zero-read clean tick, and relog\n";
}

void test_game_server_wiring_pins() {
    const std::filesystem::path root(AOC_REPO_ROOT);
    const auto friends_inl = source_pins::without_comments(source_pins::read_source(root / "src/net/game_server/friends.inl"));
    source_pins::pin(source_pins::has(friends_inl, "cs->world_bootstrap_complete && cs->world_traffic_ready(key)"),
                     "friends.inl readiness hook", "FriendsService::Hooks::ready must gate on world_bootstrap_complete && world_traffic_ready");
    source_pins::pin(source_pins::has(friends_inl, "send_stamped_callout(key, callout)"),
                     "friends.inl callout hook", "FriendsService::Hooks::callout must forward to GameServer::send_stamped_callout");

    const auto world_entry =
        source_pins::without_comments(source_pins::read_source(root / "src/net/game_server/game_server_world_entry.cpp"));
    const auto on_boot = source_pins::between(world_entry, "void GameServer::on_world_bootstrap_complete(", "\n}\n",
                                              "on_world_bootstrap_complete flushes deferred friends");
    source_pins::pin(source_pins::has(on_boot, "friends_.tick(client_key);"),
                     "on_world_bootstrap_complete flushes deferred friends",
                     "on_world_bootstrap_complete must call friends_.tick(client_key)");

    const auto server = source_pins::without_comments(source_pins::read_source(root / "src/net/game_server/game_server.cpp"));
    const auto upkeep =
        source_pins::between(server, "void GameServer::connection_upkeep_locked(", "\n}\n", "upkeep ticks friends");
    source_pins::pin(source_pins::has(upkeep, "step(\"friends_tick\"") && source_pins::has(upkeep, "friends_.tick(client_key);"),
                     "upkeep ticks friends", "connection_upkeep_locked must flush deferred/retried friends deltas");
    std::cout << "  [ok] GameServer wiring pins (readiness gate, callout hook, bootstrap + upkeep flush)\n";
}

}  // namespace

int main() {
    test_retail_pcap_parity();
    test_deferred_bootstrap_and_retry();
    test_game_server_wiring_pins();

    MemoryStore store;
    store.characters[kAnn] = {kAnn, "Ann", 30, "Mage", "", 100};
    store.characters[kBob] = {kBob, "Bob", 25, "Tank", "Valhalla", 200};
    store.characters[kCat] = {kCat, "Cat", 10, "Bard", "", 300};
    int64_t now = 1'800'000'000;
    std::map<std::string, std::string> online{{kAnn, "a"}, {kBob, "b"}};   // character -> connection
    std::map<std::string, std::string> socket_chars;                       // optional socket -> character (#1101)
    std::map<std::string, std::vector<DecodedDelta>> deltas;
    std::map<std::string, int> toggles;
    std::vector<std::pair<std::string, bool>> name_checks;
    std::vector<std::pair<std::string, std::string>> told;
    std::vector<std::pair<std::string, aoc::protocol::emit::Callout>> callouts;
    std::vector<std::pair<std::string, std::string>> unfriended;
    FriendsService::Hooks hooks;
    hooks.now = [&] { return now; };
    hooks.character_of = [&](const std::string& key) -> std::optional<std::string> {
        if (const auto it = socket_chars.find(key); it != socket_chars.end()) return it->second;
        for (const auto& [c, k] : online)
            if (k == key) return c;
        return std::nullopt;
    };
    hooks.connection_of = [&](const std::string& c) -> std::optional<std::string> {
        const auto it = online.find(c);
        return it == online.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    hooks.social_component = [](const std::string&) -> uint64_t { return 0x1234; };
    hooks.send_block = [&](const std::string& key, const aoc::protocol::emit::BunchWriter& block) {
        deltas[key].push_back(decode_social_block(block));
        return true;
    };
    hooks.send_controller = [&](const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) {
        if (field == FriendsCodec::kToggleIgnoreReplyField) ++toggles[key];
        if (field == FriendsCodec::kCheckNameReplyField) {
            aoc::protocol::emit::RpcParameterReader in(p.data(), p.bit_pos(), 0);
            const auto checked = in.fstring(FriendsCodec::kMaxNameChars).value_or("");
            const bool exists = in.boolean();
            name_checks.emplace_back(checked, exists);
        }
        return true;
    };
    hooks.tell = [&](const std::string& key, const std::string& text) { told.emplace_back(key, text); };
    hooks.callout = [&](const std::string& key, const aoc::protocol::emit::Callout& c) {
        callouts.emplace_back(key, c);
        return true;
    };
    hooks.archetype = [](const std::string&) -> uint8_t { return 8; };
    hooks.on_unfriend = [&](const std::string& a, const std::string& b) { unfriended.emplace_back(a, b); };
    FriendsService service(store, hooks);

    // Baseline login for Ann and Bob: initial empty lists with base_key = -1, array_key = 1, leading_bit = 1.
    service.entered("a");
    service.entered("b");
    assert(deltas["a"].size() == 2 && deltas["b"].size() == 2);
    for (const auto& d : deltas["a"]) assert(d.leading_bit == 1 && d.array_key == 1 && d.base_key == -1);
    for (const auto& d : deltas["b"]) assert(d.leading_bit == 1 && d.array_key == 1 && d.base_key == -1);

    // The Add Friend modal's character-name check (423 -> 131): existing name true, missing or ignoring name false.
    {
        auto send_check = [&](const std::string& name) {
            aoc::protocol::emit::BunchWriter p;
            if (name.empty()) p.write_bit(0);
            else { p.write_bit(1); p.write_fstring_ansi(name); }
            return service.on_rpc("a", FriendsCodec::kCheckNameField, p.data(), p.bit_pos(), 0);
        };
        assert(send_check("bob") && name_checks.back() == (std::pair<std::string, bool>{"bob", true}));
        assert(send_check("Nobody") && name_checks.back() == (std::pair<std::string, bool>{"Nobody", false}));
        store.ignoring.insert(kCat);
        assert(send_check("Cat") && name_checks.back() == (std::pair<std::string, bool>{"Cat", false}));
        store.ignoring.clear();
        assert(send_check("") && name_checks.back() == (std::pair<std::string, bool>{"", false}));
        std::cout << "  [ok] character-name check answers 131 for existing, missing, ignoring and empty names\n";
    }

    // Ann asks Bob: Bob gets a chained PendingFriendRequests delta (base 1 -> key 2) and chat notice; Ann gets retail
    // SendingFriendRequest callout. Unchanged FriendsList is not re-sent to Bob.
    deltas.clear();
    told.clear();
    callouts.clear();
    assert(service.send_request("a", "bob") && store.request_expiry(kAnn, kBob) == now + FriendsService::kRequestSeconds);
    assert(deltas["b"].size() == 1 && deltas["b"][0].field == FriendsCodec::kPendingRequestsField);
    assert(deltas["b"][0].array_key == 2 && deltas["b"][0].base_key == 1 && deltas["b"][0].deleted_ids.empty());
    assert(deltas["b"][0].requests.size() == 1 && deltas["b"][0].requests[0].second.sender_name == "Ann");
    const uint32_t bob_req_id = deltas["b"][0].requests[0].first;
    assert(callouts.size() == 1 && callouts[0].first == "a" && callouts[0].second.text &&
           callouts[0].second.text->key == "SendingFriendRequest");
    assert(told.size() == 2 && told[0] == (std::pair<std::string, std::string>{"a", "Friend request sent to Bob."}) &&
           told[1] == (std::pair<std::string, std::string>{"b", "Ann sent you a friend request."}));

    // Not a name, not oneself, an ignoring character: refused with retail CharacterDoesNotExist callout for missing/ignoring.
    assert(!service.send_request("a", "Nobody") && callouts.back().second.text &&
           callouts.back().second.text->key == "CharacterDoesNotExist");
    assert(!service.send_request("a", "Ann"));
    store.ignoring.insert(kCat);
    assert(!service.send_request("a", "Cat") &&
           told.back() == (std::pair<std::string, std::string>{"a", "No character named Cat could be found."}) &&
           callouts.back().second.text && callouts.back().second.text->key == "CharacterDoesNotExist");
    std::cout << "  [ok] request sends chained PendingFriendRequests delta, retail callouts, and recipient notice\n";

    // Bob accepts: both get chained FriendsList deltas (base 1 -> key 2), Bob gets an explicit PendingFriendRequests
    // delete (base 2 -> key 3, deleted_ids = {bob_req_id}), and BOTH get chat + callout acceptance notifications.
    deltas.clear();
    told.clear();
    callouts.clear();
    assert(service.accept("b", "Ann") && store.are_friends(kAnn, kBob) && store.are_friends(kBob, kAnn));
    assert(service.are_friends(kAnn, kBob) && service.are_friends(kBob, kAnn));
    assert(store.requests.empty());
    assert(deltas["a"].size() == 1 && deltas["a"][0].field == FriendsCodec::kFriendsListField);
    assert(deltas["a"][0].array_key == 2 && deltas["a"][0].base_key == 1 && deltas["a"][0].friends.size() == 1 &&
           deltas["a"][0].friends[0].second.name == "Bob");
    const uint32_t ann_bob_id = deltas["a"][0].friends[0].first;
    assert(deltas["b"].size() == 2);
    assert(deltas["b"][0].field == FriendsCodec::kFriendsListField && deltas["b"][0].array_key == 2 &&
           deltas["b"][0].base_key == 1 && deltas["b"][0].friends.size() == 1 &&
           deltas["b"][0].friends[0].second.name == "Ann");
    const uint32_t bob_ann_id = deltas["b"][0].friends[0].first;
    assert(deltas["b"][1].field == FriendsCodec::kPendingRequestsField && deltas["b"][1].array_key == 3 &&
           deltas["b"][1].base_key == 2 && deltas["b"][1].deleted_ids == (std::vector<uint32_t>{bob_req_id}) &&
           deltas["b"][1].requests.empty());
    assert(callouts.size() == 2 &&
           callouts[0].first == "b" && callouts[0].second.message == "Ann is now your friend." &&
           callouts[1].first == "a" && callouts[1].second.message == "Bob accepted your friend request.");
    assert(told.size() == 2 &&
           told[0] == (std::pair<std::string, std::string>{"b", "Ann is now your friend."}) &&
           told[1] == (std::pair<std::string, std::string>{"a", "Bob accepted your friend request."}));

    // Already friends: a second request refused.
    assert(!service.send_request("a", "Bob"));
    // An expired request cannot be accepted; asking back someone who asked you is accepting.
    online[kCat] = "c";
    service.entered("c");
    store.ignoring.clear();
    store.add_request(kCat, kAnn, now - 1);
    assert(!service.accept("a", "Cat"));
    store.add_request(kCat, kAnn, now + 100);
    assert(service.send_request("a", "Cat") && store.are_friends(kAnn, kCat));
    std::cout << "  [ok] accept chains deltas, explicitly deletes pending request, and sends callout + chat notices\n";

    // Unchanged online friend stability: time advances, Cat logs off; Ann's delta updates ONLY Cat (not Bob).
    deltas.clear();
    now += 60;
    service.left("c");
    online.erase(kCat);
    assert(deltas["a"].size() == 1 && deltas["a"][0].field == FriendsCodec::kFriendsListField);
    assert(deltas["a"][0].friends.size() == 1 && deltas["a"][0].friends[0].second.name == "Cat" &&
           !deltas["a"][0].friends[0].second.online && deltas["a"][0].friends[0].second.last_online == now);

    // A stale socket reaped after reconnect does not mark a live character offline (#1101).
    deltas.clear();
    socket_chars = {{"a", kAnn}, {"b_old", kBob}, {"b_new", kBob}};
    online[kBob] = "b_new";
    service.left("b_old");
    socket_chars.erase("b_old");
    assert(deltas["a"].empty());

    // Bob logs off on his live socket: Ann receives ONE chained FriendsList delta (Bob offline).
    service.left("b_new");
    socket_chars.clear();
    online.erase(kBob);
    assert(deltas["a"].size() == 1 && deltas["a"][0].field == FriendsCodec::kFriendsListField);
    assert(deltas["a"][0].friends.size() == 1 && deltas["a"][0].friends[0].first == ann_bob_id &&
           !deltas["a"][0].friends[0].second.online);

    // Bob logs back in, then Ann removes Bob by his guid: BOTH receive explicit NumDeletes = 1 deltas.
    online[kBob] = "b";
    service.entered("b");
    deltas.clear();
    assert(service.remove("a", *FriendsCodec::guid_of(kBob)) && !store.are_friends(kAnn, kBob) &&
           !store.are_friends(kBob, kAnn));
    assert(!service.are_friends(kAnn, kBob) && unfriended.size() == 1 &&
           unfriended[0] == (std::pair<std::string, std::string>{kAnn, kBob}));
    assert(deltas["a"].size() == 1 && deltas["a"][0].field == FriendsCodec::kFriendsListField &&
           deltas["a"][0].deleted_ids == (std::vector<uint32_t>{ann_bob_id}) && deltas["a"][0].friends.empty());
    assert(deltas["b"].size() == 1 && deltas["b"][0].field == FriendsCodec::kFriendsListField &&
           deltas["b"][0].deleted_ids == (std::vector<uint32_t>{bob_ann_id}) && deltas["b"][0].friends.empty());

    // The ignore switch: stored, and the client told.
    service.toggle_ignore("a");
    assert(store.ignores_requests(kAnn) && toggles["a"] == 1);
    service.toggle_ignore("a");
    assert(!store.ignores_requests(kAnn) && toggles["a"] == 2);

    // Decline: request removed with explicit PendingFriendRequests delete, nobody becomes friends.
    store.add_request(kCat, kBob, now + 100);
    service.entered("b");
    deltas.clear();
    assert(service.decline("b", "Cat") && !store.request_expiry(kCat, kBob) && !store.are_friends(kBob, kCat));
    assert(deltas["b"].size() == 1 && deltas["b"][0].field == FriendsCodec::kPendingRequestsField &&
           deltas["b"][0].deleted_ids.size() == 1 && deltas["b"][0].requests.empty());
    std::cout << "  [ok] leaving, explicit friend/request deletes, decline, and ignore switch verified\n";
    std::cout << "friends verified\n";
    return 0;
}
