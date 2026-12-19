#include "features/guilds/wire/guild_rpc_codec.h"

#include "features/guilds/wire/guild_cursor.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"

namespace aoc::protocol::emit {

using aoc::guilds::GuildErrorType;
using aoc::guilds::GuildRank;
using aoc::guilds::GuildRequestType;
using aoc::guilds::Guid;
using aoc::guilds::kPermissionCount;

namespace {

// A parameter equal to its default is left unwritten (rpc_parameters.h): an empty string, the enum's 0.
void write_string(RpcParameterWriter& w, const std::string& text) {
    if (text.empty()) w.skipped();
    else w.structure([&](BunchWriter& b) { ChatMessageCodec::write_fstring(b, text); });
}
void write_enum(RpcParameterWriter& w, uint8_t value, int bits) {
    if (value == 0) w.skipped();
    else w.structure([&](BunchWriter& b) { b.write_bits(value, bits); });
}
std::string read_string_parameter(GuildCursor& in) { return in.present() ? in.fstring() : std::string(); }

// An array parameter: [1][u16 count] then the elements; one that was not written is empty.
size_t read_array_count(GuildCursor& in, size_t min_element_bits) {
    return in.present() ? in.count(in.bits(16), min_element_bits) : 0;
}

}  // namespace

BunchWriter GuildRpcCodec::request_succeeded(GuildRequestType type, const std::string& message, bool chat_only) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_enum(w, static_cast<uint8_t>(type), kRequestTypeBits);
    write_string(w, message);
    w.boolean(chat_only);
    return out;
}

BunchWriter GuildRpcCodec::request_failed(GuildRequestType type, const std::string& reason) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_enum(w, static_cast<uint8_t>(type), kRequestTypeBits);
    write_string(w, reason);
    return out;
}

BunchWriter GuildRpcCodec::invite(const std::string& request_uuid, const std::string& inviter, const std::string& guild) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_string(w, request_uuid);
    write_string(w, inviter);
    write_string(w, guild);
    return out;
}

BunchWriter GuildRpcCodec::report_error(GuildErrorType error) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_enum(w, static_cast<uint8_t>(error), kErrorTypeBits);
    return out;
}

BunchWriter GuildRpcCodec::updated_guilds_list(const std::vector<GuildNamePair>& guilds) {
    BunchWriter out;
    RpcParameterWriter w(out);
    if (guilds.empty()) {
        w.skipped();
        return out;
    }
    w.array(guilds, [](BunchWriter& b, const GuildNamePair& pair) {
        ChatMessageCodec::write_fstring(b, pair.name);
        for (const auto word : pair.guid) b.write_uint32(word);
    });
    return out;
}

BunchWriter GuildRpcCodec::block(const FIntrepidNetworkGUID& component, uint32_t field, const BunchWriter& parameters) {
    BunchWriter payload;
    payload.write_serialize_int(field, kFieldBound);
    payload.write_sip(parameters.bit_pos());
    payload.write_bit_range(parameters.data(), 0, parameters.bit_pos());
    BunchWriter out;
    out.write_bit(0);  // no rep layout: an RPC
    out.write_bit(0);  // addressed to a subobject
    write_intrepid_guid(out, component);
    out.write_bit(1);  // stably named
    out.write_sip(payload.bit_pos());
    out.write_bit_range(payload.data(), 0, payload.bit_pos());
    return out;
}

std::optional<GuildRpcCall> GuildRpcCodec::read_call(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        if (in.bit() || in.bit()) return std::nullopt;  // a rep layout stream, or an actor's own block
        GuildRpcCall call;
        call.object.ObjectId = in.bits(64);
        call.object.ServerId = static_cast<uint32_t>(in.bits(32));
        call.object.Randomizer = static_cast<uint32_t>(in.bits(32));
        const auto payload_bits = in.sip();
        const auto payload_start = pos;
        if (payload_bits > bit_count - pos) return std::nullopt;
        call.field = ue5::read_serialize_int(data, (bit_count + 7) / 8, pos, kFieldBound);
        if (pos > bit_count || call.field >= kFieldBound) return std::nullopt;
        call.parameter_bits = static_cast<size_t>(in.sip());
        call.parameters_pos = pos;
        if (call.parameter_bits > payload_start + payload_bits - pos) return std::nullopt;
        return call;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<std::string> GuildRpcCodec::read_string(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        auto text = read_string_parameter(in);
        if (pos != bit_count) return std::nullopt;  // one parameter (31: GameSystemsPlugin_parameters.hpp:43447), so a trailing bit is not this call
        return text;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<Guid> GuildRpcCodec::read_guid(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        const auto guid = in.present() ? in.guid() : Guid{};
        if (pos != bit_count) return std::nullopt;  // one parameter (16: GameSystemsPlugin_parameters.hpp:43341, 32: :43456), so a trailing bit is not this call
        return guid;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<std::vector<GuildRankChange>> GuildRpcCodec::read_rank_changes(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        std::vector<GuildRankChange> out;
        const auto count = read_array_count(in, 128 + 8);
        for (size_t i = 0; i < count; ++i) {
            GuildRankChange change;
            change.member = in.guid();
            change.new_rank = static_cast<uint8_t>(in.bits(8));
            out.push_back(change);
        }
        // Bits left unread mean the element is not what this reader assumes (derived, never captured): refuse it, do not act on half a call.
        if (pos != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<std::vector<GuildRank>> GuildRpcCodec::read_rank_hierarchy(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        std::vector<GuildRank> out;
        const auto count = read_array_count(in, 32 + kPermissionCount);
        for (size_t i = 0; i < count; ++i) {
            GuildRank rank;
            rank.name = in.fstring();
            for (auto& flag : rank.permissions) flag = in.bit();
            out.push_back(std::move(rank));
        }
        // The bool width inside an RPC array is unverified (RESEARCH 5, probe 4): a wider flag leaves bits unread, which must refuse the call.
        if (pos != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<std::vector<DesignObjectId>> GuildRpcCodec::read_skill_ranks(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        std::vector<DesignObjectId> out;
        const auto count = read_array_count(in, 64 + 64 + 1);
        for (size_t i = 0; i < count; ++i) {
            DesignObjectId id;
            id.guid = in.bits(64);
            id.type_id = in.bits(64);
            // FName: [1][SIP hardcoded index] (NAME_None) or [0][FString][i32 number], StaticSerializeName
            if (in.bit()) in.sip();
            else {
                id.name = in.fstring();
                in.bits(32);
            }
            out.push_back(std::move(id));
        }
        // One parameter, TArray<FSkillRankId> (GameSystemsPlugin_parameters.hpp:43474 for 37, :43483 for 38): a trailing bit is not this call.
        if (pos != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<GuildMessage> GuildRpcCodec::read_message(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        GuildMessage message;
        message.text = read_string_parameter(in);
        if (in.present()) message.category = static_cast<uint8_t>(in.bits(kChatCategoryBits));
        message.extra = read_string_parameter(in);
        return message;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::protocol::emit
