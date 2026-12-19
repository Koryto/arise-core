#pragma once
// `AAoCPlayerController::ClientUpdateGroup(FGroupClientData NewGroup)`: the
// party frame (docs/party-frame.md).
//
// Controller field 300 (base 117 + its place in the net function roster).
// The parameter is the RPC's "was written" bit, then the struct's leaves
// flattened in `StructsInfo.json` order (no other field: the 16 bits once
// read as a prefix, 0x8363 / 0x8d3c, are the RPC's own SerializeIntPacked
// length 483 / 1724 read one bit late -- docs/party-frame.md):
//
//   GroupGuid, LeaderGuid, MasterLooterGuid   FGuid, four u32 each
//   GroupType [2]                             Party 0, Raid 1
//   Squads [u16 count] of
//     SquadNumber i32, SquadMembers [u16] of
//       PlayerName FString, PlayerGuid, PrimaryClass [5], bIsOnline [1],
//       HealthPercent f32, MaxHealth f32, ManaPercent f32, MaxMana f32,
//       Level i32, AliveStatus [2], Location and MapMarkerLocation
//       (FVector_NetQuantize, below), Heading f32
//     SquadLeaders [u16] of FGuid, bEnableMemberShouts [1]
//   RaidSettings  ShoutPrivilege [2], bOverridePartyLootSettings [1], loot
//   PartySettings bEnableMemberShouts [1], loot
//   loot = Default [2], seven rarities [3] each, five deprecated [3] each
//
// Read by session 2's design generator (feature/game-knowledge) to
// the last bit of all 36 retail updates; test_group_update_codec writes the
// party of two (1750 bits) and a solo update (509 bits) back bit for bit.
#include "protocol/emit/bunch_writer.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

using GroupGuid = std::array<uint32_t, 4>;

/// A GroupGuid as 32 lowercase hex digits, for logs and the party frame's change key.
inline std::string guid_text(const GroupGuid& guid) {
    char text[33];
    std::snprintf(text, sizeof(text), "%08x%08x%08x%08x", guid[0], guid[1], guid[2], guid[3]);
    return text;
}

struct PartyMemberData {
    std::string name;
    GroupGuid guid{};
    uint8_t primary_class = 0;   // ECharacterClass: Ranger 1, Bard 2, ... Mage 8
    bool online = true;
    float health_percent = 1.0f; // 0..1
    float max_health = 0.0f;
    float mana_percent = 1.0f;
    float max_mana = 0.0f;
    int32_t level = 1;
    bool dead = false;           // AliveStatus: ALIVE 0, DEAD 1
    int64_t location[3] = {0, 0, 0};   // whole centimetres
    int64_t map_marker[3] = {0, 0, 0};
    float heading = 0.0f;        // degrees
};

struct RaidSquadData {
    int32_t number = 1;
    std::vector<PartyMemberData> members;
    std::vector<GroupGuid> leaders;
    bool member_shouts = true;
};

struct PartyLootSettings {
    bool member_shouts = true;
    uint8_t default_method = 0;  // EDefaultLootAllocationMethod: 0 RoundRobin, 1 FreeForAll
    std::array<uint8_t, 7> rarity_method = {0, 2, 2, 2, 2, 2, 2};  // ELootAllocationMethod: 0 Default, 1 RollPass, 2 NeedGreed, 3 MasterLooter
    bool operator==(const PartyLootSettings&) const = default;
};

/// FAoCRaidSettings. The shout privilege is ERaidShoutPrivilege (client type layout: All 0, SquadLeadersOnly 1, RaidLeaderOnly 2,
/// _MAX 3, so 2 bits); 2 is what every retail 300 and 301 carries (docs/party-frame.md:204).
struct RaidSettings {
    uint8_t shout_privilege = 2;
    bool override_party_loot = false;
    PartyLootSettings loot{};
    bool operator==(const RaidSettings&) const = default;
};

/// The loot methods of a settings block: Default [2], seven rarities [3] each, five deprecated [3] each (all 0). Inline, because aoc_party does
/// not link group_update_codec.cpp.
inline void write_loot_methods(BunchWriter& out, const PartyLootSettings& settings) {
    out.write_bits(settings.default_method, 2);
    for (const auto method : settings.rarity_method) out.write_bits(method, 3);
    for (int i = 0; i < 5; ++i) out.write_bits(0, 3);
}

/// FAoCRaidSettings, 41 bits: ShoutPrivilege [2], bOverridePartyLootSettings [1], the loot methods (no member shouts: the raid struct has none).
inline void write_raid_settings(BunchWriter& out, const RaidSettings& settings) {
    out.write_bits(settings.shout_privilege, 2);
    out.write_bit(settings.override_party_loot);
    write_loot_methods(out, settings.loot);
}

struct GroupClientData {
    GroupGuid group{};
    GroupGuid leader{};
    GroupGuid master_looter{};
    uint8_t type = 0;            // Party
    std::vector<RaidSquadData> squads;
    PartyLootSettings party_settings{};
    RaidSettings raid_settings{};
};

/// One delta of the receiving player's PlayerStatsReplication: the other members whose stats changed, each under its own
/// replication id; `base_key` is the ArrayReplicationKey of the delta before it (0 before the first), as retail chains them.
struct MemberStatsDelta {
    struct Item {
        uint32_t id = 0;
        PartyMemberData member;   // its guid is the map's key; name, class and online are not sent
    };
    uint32_t array_key = 0;
    int32_t base_key = 0;
    std::vector<Item> items;
};

class GroupUpdateCodec {
public:
    static constexpr uint32_t kClientUpdateGroup = 300;

    /// The RPC's parameter, from its "was written" bit on. The settings
    /// blocks are retail's in every one of the 36 updates: shouts on,
    /// round-robin by default, Need/Greed from Uncommon up.
    static BunchWriter parameters(const GroupClientData& group);

    /// FVector_NetQuantize: a 7-bit header (the component width | 0x40),
    /// then three two's-complement components of that width. The width is
    /// the bits the largest component needs: 21 for -1032560, 1 for zero
    /// (the retail party's members and their empty map markers).
    static void write_quantized_vector(BunchWriter& out, const int64_t (&value)[3]);

    /// UIntrepidSocialComponent's `PlayerStatsReplication` (client type layout, a FastMap of FGuid ->
    /// FAoCPartyMemberStats): its class net cache field, 2 + the third of its four replicated properties
    /// (docs/mail-wire.md "On the social component"), a custom delta like FriendsList (field 2).
    static constexpr uint32_t kPlayerStatsReplicationField = 4;
    /// The FastMap delta changing `items`: [1 legacy][u32 ArrayReplicationKey][i32 BaseReplicationKey][u32 0 deleted]
    /// [u32 n] n x [u32 ReplicationID][Value: FAoCPartyMemberStats, the 300's member stats leaves][Key: FGuid, the
    /// member's PlayerGuid]. Retail's to the last bit (test_party_member_stats_codec; docs/party-frame.md, "Where a member is").
    static BunchWriter member_stats_delta(const MemberStatsDelta& delta);
};

}  // namespace aoc::protocol::emit
