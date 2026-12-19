#include "protocol/emit/group_update_codec.h"

#include <algorithm>

namespace aoc::protocol::emit {

namespace {

void write_guid(BunchWriter& out, const GroupGuid& guid) {
    for (const auto word : guid) out.write_uint32(word);
}

// Bits a two's-complement value needs, sign included.
int bits_needed(int64_t value) {
    auto magnitude = static_cast<uint64_t>(value < 0 ? ~value : value);
    int bits = 1;
    while (magnitude) {
        ++bits;
        magnitude >>= 1;
    }
    return bits;
}

// FAoCPartyMemberStats: HealthPercent, MaxHealth, ManaPercent, MaxMana, Level, AliveStatus [2], Location, MapMarkerLocation, Heading.
void write_stats(BunchWriter& out, const PartyMemberData& member) {
    out.write_float(member.health_percent);
    out.write_float(member.max_health);
    out.write_float(member.mana_percent);
    out.write_float(member.max_mana);
    out.write_int32(member.level);
    out.write_bits(member.dead ? 1 : 0, 2);
    GroupUpdateCodec::write_quantized_vector(out, member.location);
    GroupUpdateCodec::write_quantized_vector(out, member.map_marker);
    out.write_float(member.heading);
}

}  // namespace

void GroupUpdateCodec::write_quantized_vector(BunchWriter& out, const int64_t (&value)[3]) {
    int bits = 1;
    for (const auto component : value) bits = std::max(bits, bits_needed(component));
    out.write_bits(static_cast<uint64_t>(bits) | 0x40u, 7);
    const uint64_t mask = bits >= 64 ? ~uint64_t(0) : (uint64_t(1) << bits) - 1;
    for (const auto component : value) out.write_bits(static_cast<uint64_t>(component) & mask, bits);
}

BunchWriter GroupUpdateCodec::parameters(const GroupClientData& group) {
    BunchWriter out;
    out.write_bit(1);   // NewGroup was written
    write_guid(out, group.group);
    write_guid(out, group.leader);
    write_guid(out, group.master_looter);
    out.write_bits(group.type, 2);
    out.write_uint16(static_cast<uint16_t>(group.squads.size()));
    for (const auto& squad : group.squads) {
        out.write_int32(squad.number);
        out.write_uint16(static_cast<uint16_t>(squad.members.size()));
        for (const auto& member : squad.members) {
            out.write_fstring_ansi(member.name);
            write_guid(out, member.guid);
            out.write_bits(member.primary_class, 5);
            out.write_bit(member.online);
            write_stats(out, member);
        }
        out.write_uint16(static_cast<uint16_t>(squad.leaders.size()));
        for (const auto& leader : squad.leaders) write_guid(out, leader);
        out.write_bit(squad.member_shouts);
    }
    // RaidSettings: retail's are ShoutPrivilege 2, no override, the default loot methods (RaidSettings{}).
    write_raid_settings(out, group.raid_settings);
    // PartySettings: member shouts, the party's loot methods.
    out.write_bit(group.party_settings.member_shouts);
    write_loot_methods(out, group.party_settings);
    return out;
}

BunchWriter GroupUpdateCodec::member_stats_delta(const MemberStatsDelta& delta) {
    BunchWriter out;
    out.write_bit(1);   // the FastMap's leading flag: 1 in every retail delta, as CalloutQueueReplication's
    out.write_uint32(delta.array_key);
    out.write_int32(delta.base_key);
    out.write_uint32(0);   // nothing deleted: an item of a member who left matches no row of the client's group and is ignored (docs/party-frame.md)
    out.write_uint32(static_cast<uint32_t>(delta.items.size()));
    for (const auto& item : delta.items) {
        out.write_uint32(item.id);
        write_stats(out, item.member);
        write_guid(out, item.member.guid);
    }
    return out;
}

}  // namespace aoc::protocol::emit
