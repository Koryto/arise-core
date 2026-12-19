#include "features/guilds/wire/guild_data_codec.h"

#include "features/guilds/wire/guild_cursor.h"
#include "protocol/emit/chat_message_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

using aoc::guilds::DesignId;
using aoc::guilds::GuildData;
using aoc::guilds::GuildMember;
using aoc::guilds::GuildRank;
using aoc::guilds::GuildSkillPoints;
using aoc::guilds::kPermissionWireOrder;
using aoc::guilds::Guid;
using aoc::guilds::kPermissionCount;

namespace {

void write_guid(BunchWriter& out, const Guid& guid) {
    for (const auto word : guid) out.write_uint32(word);
}

void write_design_id(BunchWriter& out, const DesignId& id) {
    out.write_uint64(id.guid);
    out.write_uint64(id.type_id);
}

void write_member(BunchWriter& out, const GuildMember& m) {
    ChatMessageCodec::write_fstring(out, m.name);
    write_guid(out, m.guid);
    out.write_uint8(m.rank_index);
    out.write_uint8(m.level);
    out.write_uint8(m.character_class);
    out.write_uint64(m.last_online);
    out.write_uint64(m.time_joined);
    out.write_uint8(static_cast<uint8_t>(m.group));
    write_guid(out, m.guild_guid);
    out.write_uint32(m.online ? 1 : 0);
}

GuildMember read_member(GuildCursor& in) {
    GuildMember m;
    m.name = in.fstring();
    m.guid = in.guid();
    m.rank_index = static_cast<uint8_t>(in.bits(8));
    m.level = static_cast<uint8_t>(in.bits(8));
    m.character_class = static_cast<uint8_t>(in.bits(8));
    m.last_online = in.bits(64);
    m.time_joined = in.bits(64);
    m.group = static_cast<int8_t>(in.bits(8));
    m.guild_guid = in.guid();
    m.online = in.bits(32) != 0;
    return m;
}

constexpr size_t kMinMemberBits = 32 + 128 + 8 + 8 + 8 + 64 + 64 + 8 + 128 + 32;

}  // namespace

void GuildDataCodec::write_guild_data(BunchWriter& out, const GuildData& d) {
    // FGeneralGuildInfo, client type layout; the order is the member order of the struct, INV bits 121-33921.
    ChatMessageCodec::write_fstring(out, d.name);
    write_guid(out, d.guid);
    out.write_uint32(static_cast<uint32_t>(d.ranks.size()));
    for (const auto& rank : d.ranks) {
        ChatMessageCodec::write_fstring(out, rank.name);
        // a bool under Ar<< is 32 bits, in the client's own order (kPermissionWireOrder, not the declaration order)
        for (const auto index : kPermissionWireOrder) out.write_uint32(rank.permissions[index] ? 1 : 0);
    }
    out.write_uint8(d.level);
    out.write_uint32(d.experience);
    out.write_uint32(static_cast<uint32_t>(d.skill_points.size()));
    for (const auto& sp : d.skill_points) {
        write_design_id(out, sp.type);
        out.write_int32(sp.count);
    }
    out.write_uint16(d.capacity);
    out.write_uint8(d.level_cap);
    out.write_uint32(static_cast<uint32_t>(d.purchased_skill_ranks.size()));
    for (const auto& id : d.purchased_skill_ranks) write_design_id(out, id);
    out.write_uint32(0);  // WarDeclarationChargesOnCooldown
    out.write_uint32(0);  // UnlockedGroups
    // FGuildData.Members (:27792), then GuildGuidToWarData (:27793, a TMap, count 0 in every capture)
    out.write_uint32(static_cast<uint32_t>(d.members.size()));
    for (const auto& m : d.members) write_member(out, m);
    out.write_uint32(0);
}

std::optional<GuildData> GuildDataCodec::read_guild_data(const uint8_t* data, size_t bit_count, size_t& pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        GuildData d;
        d.name = in.fstring();
        d.guid = in.guid();
        const auto ranks = in.count32(32 + kPermissionCount * 32);
        for (uint32_t i = 0; i < ranks; ++i) {
            GuildRank rank;
            rank.name = in.fstring();
            for (const auto index : kPermissionWireOrder) rank.permissions[index] = in.bits(32) != 0;
            d.ranks.push_back(std::move(rank));
        }
        d.level = static_cast<uint8_t>(in.bits(8));
        d.experience = static_cast<uint32_t>(in.bits(32));
        const auto points = in.count32(160);
        for (uint32_t i = 0; i < points; ++i) {
            GuildSkillPoints sp;
            sp.type = in.design_id();
            sp.count = static_cast<int32_t>(in.bits(32));
            d.skill_points.push_back(sp);
        }
        d.capacity = static_cast<uint16_t>(in.bits(16));
        d.level_cap = static_cast<uint8_t>(in.bits(8));
        const auto purchased = in.count32(128);
        for (uint32_t i = 0; i < purchased; ++i) d.purchased_skill_ranks.push_back(in.design_id());
        if (in.bits(32) != 0 || in.bits(32) != 0) return std::nullopt;  // charges, groups: no element layout is known
        const auto members = in.count32(kMinMemberBits);
        for (uint32_t i = 0; i < members; ++i) d.members.push_back(read_member(in));
        if (in.bits(32) != 0) return std::nullopt;  // GuildGuidToWarData
        return d;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter GuildDataCodec::component_properties(const GuildComponentState& s) {
    BunchWriter out;
    out.write_bit(0);
    if (s.name) {
        out.write_sip(kHandleName);
        ChatMessageCodec::write_fstring(out, *s.name);
    }
    if (s.data) {
        out.write_sip(kHandleData);
        write_guild_data(out, *s.data);
    }
    if (s.member) {
        const auto& m = *s.member;
        out.write_sip(kHandleMemberName);
        ChatMessageCodec::write_fstring(out, m.name);
        for (uint32_t i = 0; i < 4; ++i) { out.write_sip(6 + i); out.write_uint32(m.guid[i]); }
        out.write_sip(10); out.write_uint8(m.rank_index);
        out.write_sip(kHandleMemberLevel); out.write_uint8(m.level);
        out.write_sip(kHandleMemberClass); out.write_bits(m.character_class, kClassBits);
        out.write_sip(kHandleLastOnline); out.write_uint64(m.last_online);
        for (uint32_t i = 0; i < 4; ++i) { out.write_sip(16 + i); out.write_uint32(m.guild_guid[i]); }
        out.write_sip(kHandleOnline); out.write_bit(m.online);
    }
    if (s.cooldown_ticks) {
        out.write_sip(kHandleCooldown);
        out.write_uint64(static_cast<uint64_t>(*s.cooldown_ticks));
    }
    out.write_sip(0);
    return out;
}

std::optional<GuildComponentState> GuildDataCodec::read_component_properties(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        GuildComponentState s;
        in.bits(1);
        for (;;) {
            const auto h = static_cast<uint32_t>(in.sip());
            if (h == 0) break;
            if (h == kHandleName) s.name = in.fstring();
            else if (h == kHandleData) {
                s.data = read_guild_data(data, bit_count, pos);
                if (!s.data) return std::nullopt;
            } else if (h >= kHandleMemberName && h <= kHandleOnline) {
                if (!s.member) s.member = GuildMember{};
                auto& m = *s.member;
                if (h == kHandleMemberName) m.name = in.fstring();
                else if (h <= 9) m.guid[h - 6] = static_cast<uint32_t>(in.bits(32));
                else if (h == 10) m.rank_index = static_cast<uint8_t>(in.bits(8));
                else if (h == kHandleMemberLevel) m.level = static_cast<uint8_t>(in.bits(8));
                else if (h == kHandleMemberClass) m.character_class = static_cast<uint8_t>(in.bits(kClassBits));
                else if (h == kHandleLastOnline) m.last_online = in.bits(64);
                else if (h == kHandleTimeJoined) m.time_joined = in.bits(64);
                else if (h == kHandleGroup) m.group = static_cast<int8_t>(in.bits(8));
                else if (h <= 19) m.guild_guid[h - 16] = static_cast<uint32_t>(in.bits(32));
                else m.online = in.bits(1) != 0;
            } else if (h == kHandleCooldown) s.cooldown_ticks = static_cast<int64_t>(in.bits(64));
            else return std::nullopt;
        }
        if (pos != bit_count) return std::nullopt;
        return s;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter GuildDataCodec::component_block(const FIntrepidNetworkGUID& component, const GuildComponentState& state) {
    return write_subobject_rep_layout_block(component, component_properties(state));
}

}  // namespace aoc::protocol::emit
