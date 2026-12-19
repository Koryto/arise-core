#include "features/party/wire/party_rpc_codec.h"

#include "features/guilds/wire/guild_cursor.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <algorithm>
#include <exception>
#include <iterator>
#include <type_traits>

namespace aoc::protocol::emit {

namespace {

static_assert(std::is_same_v<GroupGuid, aoc::guilds::Guid>, "GuildCursor::guid() reads a GroupGuid");

enum class Shape { None, Name, GuidName, Loot, Bool, NameInt, Enum2, Marker };
struct Function {
    uint32_t field;
    Shape shape;
};
using P = PartyRpcCodec;
constexpr Function kFunctions[] = {
    {P::kClientRequestJoinGroup, Shape::None},  // written by request_join_group, not read
    {P::kServerAcceptJoinGroup, Shape::GuidName},
    {P::kServerApproveGroupLootAllocationMethods, Shape::Loot},
    {P::kServerDeclineJoinGroup, Shape::GuidName},
    {P::kServerDisbandGroup, Shape::None},
    {P::kServerInviteToGroup, Shape::Name},
    {P::kServerKickFromGroup, Shape::Name},
    {P::kServerLeaveGroup, Shape::None},
    {P::kServerNotifyInviterOfPendingGroupInvitation, Shape::Name},
    {P::kServerRejectGroupLootAllocationMethods, Shape::Loot},
    {P::kServerSetGroupMasterLooter, Shape::Name},
    {P::kServerSetPartyEnableMemberShouts, Shape::Bool},
    {P::kServerTransferGroupLeadership, Shape::Name},
    {P::kServerTrySetPartyLootAllocationMethods, Shape::Loot},
    {P::kServerAcceptConvertToRaid, Shape::Name},
    {P::kServerConvertPartyToRaid, Shape::None},
    {P::kServerConvertRaidToParty, Shape::None},
    {P::kServerDemoteSquadLeader, Shape::Name},
    {P::kServerMoveRaidMember, Shape::NameInt},
    {P::kServerSetRaidShoutPrivilege, Shape::Enum2},
    {P::kServerSetSquadEnableMemberShouts, Shape::Bool},
    {P::kServerSetSquadLeader, Shape::Name},
    {P::kServerSummonRaid, Shape::None},
    {P::kServerTrySetRaidLootAllocationMethods, Shape::Loot},
    {P::kServerPlaceMarker, Shape::Marker},
};

const Function* find(uint32_t field) {
    const auto it = std::find_if(std::begin(kFunctions), std::end(kFunctions), [field](const Function& f) { return f.field == field; });
    return it == std::end(kFunctions) ? nullptr : &*it;
}

}  // namespace

bool PartyRpcCodec::handles(uint32_t field) { return find(field) != nullptr; }

std::optional<PartyRpcCodec::Decoded> PartyRpcCodec::read(uint32_t field, const uint8_t* data, size_t end, size_t pos) {
    const auto* function = find(field);
    // 249 is S>C only: a client never sends it, so it is not read.
    if (!function || field == kClientRequestJoinGroup) return std::nullopt;
    try {
        aoc::protocol::emit::GuildCursor in{data, end, pos};
        Decoded out;
        if (function->shape == Shape::GuidName) out.guid = in.present() ? in.guid() : GroupGuid{};
        if (function->shape == Shape::Name || function->shape == Shape::GuidName || function->shape == Shape::NameInt) {
            out.name = in.present() ? in.fstring() : std::string();
            // 715: the squad is the second parameter, int32 (a 0 bit = 0, which no squad is).
            if (function->shape == Shape::NameInt) out.number = in.present() ? static_cast<int32_t>(in.bits(32)) : 0;
        } else if (function->shape == Shape::Loot) {
            PartyLootSettings settings;
            settings.rarity_method = {0, 0, 0, 0, 0, 0, 0};
            if (in.present()) {
                settings.default_method = static_cast<uint8_t>(in.bits(2));
                for (auto& m : settings.rarity_method) m = static_cast<uint8_t>(in.bits(3));
                if (pos + 15 == end) (void)in.bits(15);
            }
            out.loot = settings;
        } else if (function->shape == Shape::Enum2) {
            // ERaidShoutPrivilege: 4 values, 2 bits (an enum takes CeilLogTwo(_MAX + 1), docs/rpc-parameter-wire.md:68); a 0 bit = All.
            out.number = in.present() ? static_cast<int32_t>(in.bits(2)) : 0;
        } else if (function->shape == Shape::Bool) {
            const bool first = in.present();
            out.flag = (pos + 1 == end) ? in.present() : first;
        } else if (function->shape == Shape::Marker) {
            // 736: [1][i32 MarkerIndex] (0 is a 0 bit), then [1][FMarkerData: four u32 of TargetGuid][bIsPlayerCharacter] -- inside a struct a
            // bool is its 1 bit, the "was written" bit belongs to the parameter only (docs/rpc-parameter-wire.md).
            out.number = in.present() ? static_cast<int32_t>(static_cast<uint32_t>(in.bits(32))) : 0;
            Marker marker;
            if (in.present()) {
                marker.target = in.guid();
                marker.player = in.bit();
            }
            out.marker = marker;
        }
        if (pos != end) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter PartyRpcCodec::request_loot_approval(const std::string& requester, const PartyLootSettings& methods) {
    BunchWriter out;
    RpcParameterWriter w(out);
    if (requester.empty()) w.skipped();
    else w.structure([&](BunchWriter& b) { ChatMessageCodec::write_fstring(b, requester); });
    // FLootAllocationMethods is 23 bits (2-bit Default + 7 x 3-bit Common..Artifact, docs/gathering-wire.md:5229).
    w.structure([&](BunchWriter& b) {
        b.write_bits(methods.default_method & 0x3u, 2);
        for (const auto m : methods.rarity_method) b.write_bits(m & 0x7u, 3);
    });
    return out;
}

BunchWriter PartyRpcCodec::request_join_group(const GroupGuid& group, const std::string& inviter, uint8_t group_type) {
    BunchWriter out;
    RpcParameterWriter w(out);
    if (group == GroupGuid{}) w.skipped();
    else w.structure([&](BunchWriter& b) { for (const auto word : group) b.write_uint32(word); });
    if (inviter.empty()) w.skipped();
    else w.structure([&](BunchWriter& b) { ChatMessageCodec::write_fstring(b, inviter); });
    if (group_type == kGroupTypeParty) w.skipped();
    else w.structure([&](BunchWriter& b) { b.write_bits(group_type, kGroupTypeBits); });
    return out;
}

BunchWriter PartyRpcCodec::group_settings(const PartyLootSettings& party, const RaidSettings& raid, bool squad_shouts) {
    // 84 bits (captured_party_settings_301_pkt293.json):
    //   [1][PartySettings: 39 bits][1][RaidSettings: 41 bits][1][SquadSettings: 1 bit]
    BunchWriter out;
    out.write_bit(1);
    out.write_bit(party.member_shouts);
    write_loot_methods(out, party);
    out.write_bit(1);
    write_raid_settings(out, raid);
    out.write_bit(1);
    out.write_bit(squad_shouts);
    return out;
}

BunchWriter PartyRpcCodec::request_convert_to_raid(const std::string& invited) {
    BunchWriter out;
    RpcParameterWriter w(out);
    if (invited.empty()) w.skipped();
    else w.structure([&](BunchWriter& b) { ChatMessageCodec::write_fstring(b, invited); });
    return out;
}

BunchWriter PartyRpcCodec::raid_settings(const RaidSettings& settings) {
    BunchWriter out;
    out.write_bit(1);
    write_raid_settings(out, settings);
    return out;
}

BunchWriter PartyRpcCodec::squad_settings(int32_t squad, bool member_shouts) {
    BunchWriter out;
    RpcParameterWriter w(out);
    if (squad == 0) w.skipped();
    else w.int32(squad);
    // FAoCRaidSquadSettings{bEnableMemberShouts}: the struct's own present bit, then the one bool.
    w.structure([&](BunchWriter& b) { b.write_bit(member_shouts); });
    return out;
}

BunchWriter PartyRpcCodec::marked_targets(const std::vector<Marker>& markers) {
    BunchWriter properties;
    properties.write_bit(0);  // no checksum
    properties.write_sip(kMarkedTargetsHandle);
    properties.write_uint16(static_cast<uint16_t>(markers.size()));
    for (size_t i = 0; i < markers.size(); ++i) {
        const auto first = 1 + kMarkerDataCommands * static_cast<uint32_t>(i);
        for (uint32_t w = 0; w < markers[i].target.size(); ++w) {
            properties.write_sip(first + w);
            properties.write_uint32(markers[i].target[w]);
        }
        properties.write_sip(first + kMarkerDataCommands - 1);
        properties.write_bit(markers[i].player);
    }
    properties.write_sip(0);  // the end of MarkedTargets
    properties.write_sip(0);  // the end of the changed handles
    BunchWriter out;
    out.write_bit(1);  // a rep layout stream
    out.write_bit(1);  // the channel's actor itself
    out.write_sip(properties.bit_pos());
    out.write_bit_range(properties.data(), 0, properties.bit_pos());
    return out;
}

}  // namespace aoc::protocol::emit
