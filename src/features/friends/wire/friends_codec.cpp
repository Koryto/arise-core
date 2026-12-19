#include "features/friends/wire/friends_codec.h"

#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <cstdio>
#include <stdexcept>

namespace aoc::friends {
namespace {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::Callout;
using aoc::protocol::emit::CalloutFormatText;
using aoc::protocol::emit::ChatMessageCodec;
using aoc::protocol::emit::RpcParameterReader;

void fstring_leaf(BunchWriter& w, const std::string& text) {
    ChatMessageCodec::write_fstring(w, text);
}

void guid_leaf(BunchWriter& w, const Guid& guid) {
    for (const auto word : guid) w.write_uint32(word);
}

// A custom FastArray NetDelta of `field` on the stably named SocialComponent. Matches retail `aoc_rogue_add_friend`
// pkt 1068 bit-for-bit: leading bit 1 (delta struct support), chained BaseReplicationKey (-1 only on initial sync),
// explicit NumDeletes followed by deleted ReplicationIDs, then NumChanged followed by [ReplicationID][item] pairs.
template <typename Item, typename Write>
BunchWriter delta_array(uint64_t component, uint32_t field, uint32_t array_key, int32_t base_key,
                        const std::vector<uint32_t>& deleted_ids, const std::vector<Item>& items,
                        const std::vector<uint32_t>& ids, Write&& write_item) {
    if (!component || array_key == 0 || array_key > 0x7fffffff || base_key < -1)
        throw std::invalid_argument("Invalid friends delta");
    if (ids.size() != items.size()) throw std::invalid_argument("One replication id per item");
    BunchWriter delta;
    delta.write_uint32(array_key);
    delta.write_int32(base_key);
    delta.write_uint32(static_cast<uint32_t>(deleted_ids.size()));
    delta.write_uint32(static_cast<uint32_t>(items.size()));
    for (const uint32_t deleted_id : deleted_ids) {
        if (deleted_id == 0 || deleted_id > 0x7fffffff) throw std::invalid_argument("Invalid friends deleted id");
        delta.write_uint32(deleted_id);
    }
    for (size_t i = 0; i < items.size(); ++i) {
        if (ids[i] == 0 || ids[i] > 0x7fffffff) throw std::invalid_argument("Invalid friends item id");
        delta.write_uint32(ids[i]);
        write_item(delta, items[i]);
    }
    BunchWriter fields;
    fields.write_serialize_int(field, FriendsCodec::kFieldMax);
    fields.write_sip(1 + delta.bit_pos());
    fields.write_bit(1);   // delta struct support: 1 in retail (add_friend pkt 1068)
    fields.write_bit_range(delta.data(), 0, delta.bit_pos());
    BunchWriter out;
    out.write_bit(0);
    out.write_bit(0);   // custom delta, subobject
    out.write_uint64(component);
    out.write_uint32(0);
    out.write_uint32(0);
    out.write_bit(1);   // stably named, exported
    out.write_sip(fields.bit_pos());
    out.write_bit_range(fields.data(), 0, fields.bit_pos());
    return out;
}

}  // namespace

BunchWriter FriendsCodec::friends_block(uint64_t component, uint32_t array_key, const std::vector<FriendWire>& friends,
                                        const std::vector<uint32_t>& ids, int32_t base_key,
                                        const std::vector<uint32_t>& deleted_ids) {
    return delta_array(component, kFriendsListField, array_key, base_key, deleted_ids, friends, ids,
                       [](BunchWriter& w, const FriendWire& f) {
                           guid_leaf(w, f.guid);
                           fstring_leaf(w, f.name);
                           w.write_int32(f.level);
                           w.write_bits(f.archetype, kClassBits);
                           w.write_bits(0, kClassBits);   // SubArchetype: none
                           fstring_leaf(w, f.guild);
                           w.write_bit(f.online);
                           w.write_uint64(static_cast<uint64_t>(f.last_online));
                           w.write_bit(1);   // bIsStillFriend
                       });
}

BunchWriter FriendsCodec::requests_block(uint64_t component, uint32_t array_key, const std::vector<RequestWire>& requests,
                                         const std::vector<uint32_t>& ids, int32_t base_key,
                                         const std::vector<uint32_t>& deleted_ids) {
    return delta_array(component, kPendingRequestsField, array_key, base_key, deleted_ids, requests, ids,
                       [](BunchWriter& w, const RequestWire& r) {
                           guid_leaf(w, r.sender);
                           fstring_leaf(w, r.sender_name);
                           guid_leaf(w, r.recipient);
                           w.write_uint64(static_cast<uint64_t>(r.expires));
                       });
}

BunchWriter FriendsCodec::toggle_reply() { return BunchWriter{}; }

BunchWriter FriendsCodec::check_name_reply(const std::string& name, bool exists) {
    BunchWriter out;
    if (name.empty()) {
        out.write_bit(0);
    } else {
        out.write_bit(1);
        fstring_leaf(out, name);
    }
    out.write_bit(exists);
    return out;
}

Callout FriendsCodec::sending_request_callout(const std::string& recipient_name) {
    Callout out;
    out.type = kCalloutType;
    out.chat_category = kFriendCalloutCategory;
    out.text = CalloutFormatText{"UI", "SendingFriendRequest", "Friend request sent to {0}.", {{"0", recipient_name}}, true};
    return out;
}

Callout FriendsCodec::character_not_found_callout(const std::string& name) {
    Callout out;
    out.type = kCalloutType;
    out.chat_category = kNotFoundCalloutCategory;
    out.text = CalloutFormatText{"UI", "CharacterDoesNotExist", "The character {0} does not exist.", {{"0", name}}, true};
    return out;
}

Callout FriendsCodec::notice_callout(const std::string& message) {
    Callout out;
    out.type = kCalloutType;
    out.chat_category = kFriendCalloutCategory;
    out.message = message;
    return out;
}

std::optional<std::string> FriendsCodec::read_name(const uint8_t* data, size_t end, size_t pos) {
    if (!data || pos >= end) return std::nullopt;
    try {
        RpcParameterReader in(data, end, pos);
        if (!in.present()) return std::nullopt;
        size_t cursor = in.position();
        size_t units = 0;
        auto name = ChatMessageCodec::read_fstring_counted(data, end, cursor, units, kMaxNameChars + 1);
        if (name.empty() || units > kMaxNameChars || cursor > end) return std::nullopt;
        return name;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool FriendsCodec::name_omitted(const uint8_t* data, size_t end, size_t pos) {
    if (!data || pos >= end) return false;
    RpcParameterReader in(data, end, pos);
    return !in.present();
}

std::optional<Guid> FriendsCodec::read_guid(const uint8_t* data, size_t end, size_t pos) {
    if (!data || pos >= end) return std::nullopt;
    try {
        RpcParameterReader in(data, end, pos);
        if (!in.present()) return std::nullopt;
        Guid out{};
        for (auto& word : out) word = static_cast<uint32_t>(in.leaf(32));
        if (in.position() > end) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<Guid> FriendsCodec::guid_of(const std::string& character_id) {
    return aoc::protocol::emit::CharacterGuidCodec::parse(character_id);
}

std::string FriendsCodec::id_of(const Guid& guid) {
    char text[40];
    std::snprintf(text, sizeof text, "%08x%08x%08x%08x", guid[0], guid[1], guid[2], guid[3]);
    return text;
}

}  // namespace aoc::friends
