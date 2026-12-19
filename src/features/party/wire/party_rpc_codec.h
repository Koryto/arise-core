#pragma once
// The group (party and raid) RPCs of AAoCPlayerController (docs/party-frame.md; the SDK signatures are
// client type layout, class AAoCPlayerController at :10808).
//
// Field indices: the controller's own net functions start at 117 and follow the roster of src/net/rpc/net_function_table.inc in order
// (docs/classnetcache-field-index.md:18,207), so field = 117 + (inc line - 90). Check: ClientUpdateGroup is inc line 273 -> 300
// (docs/party-frame.md:12, GroupUpdateCodec::kClientUpdateGroup).
//
// Parameters follow docs/rpc-parameter-wire.md:10-20 (protocol/emit/rpc_parameters.h): per parameter a "was written" bit, then the value; a
// parameter still at its default is left out as a 0 bit. An FString is int32 length + characters, an FGuid four u32.
//
// 249 ClientRequestJoinGroup: the layout above was DERIVED and is now live-confirmed for the Party type (2026-10-11 14:49 UTC, local runtime,
// character TankRE): the client showed the join popup; Accept sent 378 (210 bits) with the same GroupGuid and InviterName, Decline sent 461 the
// same way. A Raid-type 249 was answered with 378 as well (not used in phase 1). docs/party-system.md.
//
// Captured: 697 ServerInviteToGroup and 989 ServerTransferGroupLeadership, both [1][FString CharacterName] (the 81-bit payload
// 0d00000088d2c2c6de0000 = [1][i32 6]["Diaco\0"]); the capture is recorded in docs/party-frame.md, "The invite and promote captures"
// (invite #148 of the invite capture social/party_management/promote/invite_friend_to_party_trough_social_ui/aoc_rogue_invite_friend_to_par_20260204_081037.pcap,
// promote #289 of the promote capture social/party_management/promote/aoc_rogue_promote_party_leader_20260204_081234.pcap); fixtures
// src/protocol/tools/captured_party_invite_697_pkt148.json and captured_party_promote_989_pkt289.json.
// Every other layout here is derived from the SDK signature and the rule above. The raid RPCs (247, 309, 311 and the C>S ones from 375 on) were never
// captured and not yet seen from a live client: their fields are checked against net_function_table.inc and the SDK signatures only (#527).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/group_update_codec.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

class PartyRpcCodec {
public:
    // Controller fields (net_function_table.inc:<line> -> 117 + (line - 90)). The signatures are the SDK's, client type layout:<line>.
    static constexpr uint32_t kClientRequestGroupLootAllocationMethodsApproval = 248;  // inc:221; sdk:11331 (FString RequestingPlayer, FLootAllocationMethods Methods); S>C
    static constexpr uint32_t kClientRequestJoinGroup = 249;  // inc:222; sdk:11332 (FGuid GroupGuid, FString InviterName, EAoCGroupType GroupType); S>C
    static constexpr uint32_t kServerAcceptJoinGroup = 378;   // inc:351; sdk:12001 (FGuid GroupGuid, FString InviterName)
    static constexpr uint32_t kServerApproveGroupLootAllocationMethods = 406;  // inc:379; sdk:12029 (FLootAllocationMethods Methods)
    static constexpr uint32_t kServerDeclineJoinGroup = 461;  // inc:434; sdk:12084 (FGuid GroupGuid, FString InviterName)
    static constexpr uint32_t kServerDisbandGroup = 469;      // inc:442; sdk:12092 ()
    static constexpr uint32_t kServerInviteToGroup = 697;     // inc:670; sdk:12323 (FString CharacterName); captured
    static constexpr uint32_t kServerKickFromGroup = 699;     // inc:672; sdk:12325 (FString CharacterNameToKick)
    static constexpr uint32_t kServerLeaveGroup = 701;        // inc:674; sdk:12327 ()
    static constexpr uint32_t kServerNotifyInviterOfPendingGroupInvitation = 723;  // inc:696; sdk:12349 (FString InviterName)
    static constexpr uint32_t kServerRejectGroupLootAllocationMethods = 768;       // inc:741; sdk:12395 (FLootAllocationMethods Methods)
    static constexpr uint32_t kServerSetGroupMasterLooter = 871;      // inc:844; sdk:12498 (FString MasterLooterName)
    static constexpr uint32_t kServerSetPartyEnableMemberShouts = 893;             // inc:866; sdk:12520 (bool bEnableMemberShouts)
    static constexpr uint32_t kServerTransferGroupLeadership = 989;   // inc:962; sdk:12615 (FString CharacterNameToPromote); captured
    static constexpr uint32_t kServerTrySetPartyLootAllocationMethods = 992;       // inc:965; sdk:12618 (FLootAllocationMethods Methods)

    // Raid RPCs (#527). Field = 117 + (inc line - 90); the signatures are the SDK's client type layout:<line>.
    static constexpr uint32_t kClientRequestConvertToRaid = 247;   // inc:220; sdk:11330 (FString InvitedPlayer); S>C; the HUD's "Convert party to raid by adding {CharName}?"
    static constexpr uint32_t kClientUpdateRaidSettings = 309;     // inc:282; sdk:11397 (FAoCRaidSettings); S>C
    static constexpr uint32_t kClientUpdateSquadSettings = 311;    // inc:284; sdk:11399 (int32 SquadNum, FAoCRaidSquadSettings); S>C
    static constexpr uint32_t kServerAcceptConvertToRaid = 375;    // inc:348; sdk:11998 (FString InvitedPlayer)
    static constexpr uint32_t kServerConvertPartyToRaid = 446;     // inc:419; sdk:12069 (); sent by the HUD's ConvertToRaidButton (sdk:41323)
    static constexpr uint32_t kServerConvertRaidToParty = 447;     // inc:420; sdk:12070 ()
    static constexpr uint32_t kServerDemoteSquadLeader = 465;      // inc:438; sdk:12088 (FString)
    static constexpr uint32_t kServerMoveRaidMember = 715;         // inc:688; sdk:12341 (FString CharacterName, int32 NewSquadNum)
    static constexpr uint32_t kServerSetRaidShoutPrivilege = 903;  // inc:876; sdk:12529 (ERaidShoutPrivilege, 2 bits)
    static constexpr uint32_t kServerSetSquadEnableMemberShouts = 912;  // inc:885; sdk:12538 (bool)
    static constexpr uint32_t kServerSetSquadLeader = 913;         // inc:886; sdk:12539 (FString)
    static constexpr uint32_t kServerSummonRaid = 959;             // inc:932; sdk:12585 ()
    static constexpr uint32_t kServerTrySetRaidLootAllocationMethods = 993;  // inc:966; sdk:12619 (FLootAllocationMethods, as 992)

    // Target markers (#1866; docs/party-system.md, "Target markers"). 736 ServerPlaceMarker: inc:709; sdk:12363 (int32 MarkerIndex,
    // FMarkerData MarkerData), not NetReliable (FunctionsInfo.json). FMarkerData (client type layout) is FGuid TargetGuid +
    // bool bIsPlayerCharacter. DERIVED from the SDK and docs/rpc-parameter-wire.md, never captured.
    static constexpr uint32_t kServerPlaceMarker = 736;
    /// AAoCPlayerController::MarkedTargets (TArray<FMarkerData>, Net + RepNotify OnRep_MarkedTargets, sdk:11066, :11831): handle 139 of the
    /// controller's rep layout (combat_settings_codec.h, design generator: CharacterInGameSettings 58-138, MarkedTargets 139).
    static constexpr uint32_t kMarkedTargetsHandle = 139;
    /// An FMarkerData element's rep commands: the FGuid's four words (no native net serialiser, so flattened, as mob_loot_codec.h's FGuid
    /// arrays) and the bool.
    static constexpr uint32_t kMarkerDataCommands = 5;

    // EAoCGroupType (client type layout): Party 0, Raid 1, _MAX 2.
    static constexpr uint8_t kGroupTypeParty = 0, kGroupTypeRaid = 1;
    // An enum parameter takes min(8, CeilLogTwo(_MAX + 1)) bits (docs/rpc-parameter-wire.md:68): CeilLogTwo(3) = 2.
    static constexpr int kGroupTypeBits = 2;

    /// Whether `field` is one of the group RPCs above.
    static bool handles(uint32_t field);

    /// One FMarkerData: the marked character's or creature's FGuid (all zero = no target) and whether it is a player character.
    struct Marker {
        GroupGuid target{};
        bool player = false;
        bool empty() const { return target == GroupGuid{}; }
        bool operator==(const Marker&) const = default;
    };
    /// What a parameter block holds. `guid` is set for the two FGuid + FString shapes (378, 461), `name` for every shape with an FString,
    /// `loot` for FLootAllocationMethods (406, 992, 993), `flag` for bool parameters (893, 912) and `number` for the int32 of 715 (the squad, 0 when
    /// left out), the enum of 903 (ERaidShoutPrivilege, 0 = All when left out) and 736's MarkerIndex (0 when left out). `marker` is 736's
    /// FMarkerData (a 0 bit = the struct's default, no target).
    struct Decoded {
        std::optional<GroupGuid> guid;
        std::optional<std::string> name;
        std::optional<PartyLootSettings> loot;
        std::optional<bool> flag;
        std::optional<int32_t> number;
        std::optional<Marker> marker;
    };
    /// Reads the parameters of `field` from bit `pos` to bit `end` (the end position of the block, not a count). nullopt for another field,
    /// a short read or bits left over.
    static std::optional<Decoded> read(uint32_t field, const uint8_t* data, size_t end, size_t pos);

    /// 248 ClientRequestGroupLootAllocationMethodsApproval: [1][FString RequestingPlayer] (empty -> 0 bit), then [1][FLootAllocationMethods,
    /// 23 bits: 2-bit Default + 7 x 3-bit Common..Artifact] (GameSystemsPlugin_parameters.hpp:10538; item_storage_codec.cpp:79-81). DERIVED.
    static BunchWriter request_loot_approval(const std::string& requester, const PartyLootSettings& methods);

    /// 249 ClientRequestJoinGroup, what the server sends an invitee: [1][128 bits, four u32 GroupGuid][1][FString InviterName][GroupType].
    /// DERIVED, live-confirmed 2026-10-11 for Party (never captured from retail; the client took it, see the header). Party is the enum's default, so it is a 0 bit; Raid is
    /// [1][2 bits 1]. A zero guid or an empty name is a 0 bit like any default.
    static BunchWriter request_join_group(const GroupGuid& group, const std::string& inviter, uint8_t group_type);

    /// ClientUpdateGroupSettings, controller field 301 (net_function_table.inc:274 -> 117 + (274 - 90) = 301; client type layout,
    /// (FAoCPartySettings, FAoCRaidSettings, FAoCRaidSquadSettings)).
    static constexpr uint32_t kClientUpdateGroupSettings = 301;
    /// Encodes the 84-bit ClientUpdateGroupSettings parameter block (matching captured_party_settings_301_pkt293.json byte-for-byte when `party` is default).
    /// `raid` and `squad_shouts` are the raid's settings and squad 1's bEnableMemberShouts; their defaults are retail's party values.
    static BunchWriter group_settings(const PartyLootSettings& party = {}, const RaidSettings& raid = {}, bool squad_shouts = true);

    /// 247 ClientRequestConvertToRaid: [1][FString InvitedPlayer] (an empty name is a 0 bit).
    static BunchWriter request_convert_to_raid(const std::string& invited);
    /// 309 ClientUpdateRaidSettings: [1] and the 41 bits of FAoCRaidSettings (write_raid_settings) = 42 bits.
    static BunchWriter raid_settings(const RaidSettings& settings);
    /// 311 ClientUpdateSquadSettings: [1][i32 SquadNum][1][bEnableMemberShouts] = 35 bits; squad 0 is the int32's default, a 0 bit.
    static BunchWriter squad_settings(int32_t squad, bool member_shouts);

    /// The controller's MarkedTargets as a property block for the controller channel, framed like CombatSettingsCodec::property_block:
    /// [1][1][SIP bits][0 no checksum][SIP 139][u16 n]{per element: [SIP 1+5i+w][u32 word] for w 0..3, [SIP 5+5i][bool]}[SIP 0 array end]
    /// [SIP 0]. Element i is marker i (FMarkerData carries no index, so the position is the marker); every element is written, so the
    /// client's array ends up equal to `markers`, whatever it held.
    static BunchWriter marked_targets(const std::vector<Marker>& markers);
};

}  // namespace aoc::protocol::emit
