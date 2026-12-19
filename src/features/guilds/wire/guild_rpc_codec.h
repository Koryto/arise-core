#pragma once
// The RPCs of UIntrepidGuildComponent, a subobject at pawn+40 (docs/guilds.md "Wire"; RESEARCH 2026-10-03-guilds section 1.1), and the
// guild RPCs on the player controller.
//
// Field indices. A component's FClassNetCache field is FieldsBase + own replicated properties + own net functions, sorted by name
// (docs/classnetcache-field-index.md:5-11): FieldsBase 2 (bReplicates, bIsActive), the component's 5 Net properties (GuildName, GuildData,
// GuildMemberData, GuildWarData, GuildCooldown) take 2-6, its 34 net functions take 7-40. The same table is in
// docs/game/re/other-player-layout.json layouts["40"].fields; test_guild_rpc_codec holds the constants below against it.
// The field header is SerializeInt(index, 42) (MaxIndex + 1 with 41 fields). The captures bound the bound to 42-44: with 41, field 9 reads
// five bits and its parameter length overruns; with 45, field 12 breaks. Only 42 is derived, so a field of 10 or 11 sent S>C (never
// captured) is unproven.
//
// A content block carrying an RPC to the component: [0 no rep layout][0 a subobject][u64 object id][u32 server id][u32 randomizer]
// {S>C only: [1 stably named]}[SIP payload bits][SerializeInt field][SIP parameter bits][parameters] (docs/subobject-block-header.md:7-21; C>S
// has no bStablyNamed bit). Parameters follow protocol/emit/rpc_parameters.h: each is preceded by a written bit, a bool is one bit alone,
// an array is a raw u16 count then the element leaves.
//
// Captured: S>C 9 (INV pkt439, pkt556, LEAVE pkt341), 12 (INV pkt439), C>S 15 (INV pkt547), 21 (LEAVE pkt66), 33 (LEAVE pkt329). Every
// other function here is derived from the SDK signature and the rules above, and says so.
#include "features/guilds/data/guild_enums.h"
#include "features/guilds/data/guild_types.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/skill_purchase_codec.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

/// FGuildGuidNamePair (client type layout): the parameter's element of ClientGetUpdatedGuildsList.
struct GuildNamePair {
    std::string name;
    aoc::guilds::Guid guid{};
    bool operator==(const GuildNamePair&) const = default;
};

/// FGuildMemberRankChangeInfo (:37781).
struct GuildRankChange {
    aoc::guilds::Guid member{};
    uint8_t new_rank = 0;
    bool operator==(const GuildRankChange&) const = default;
};

/// ServerSendMessageToGuild(FString, EChatCategory, FString) (client type layout roster; the parameter names are the SDK's).
struct GuildMessage {
    std::string text;
    uint8_t category = 0;
    std::string extra;
    bool operator==(const GuildMessage&) const = default;
};

/// What a C>S content block addresses: the object, the field and where its parameters start.
struct GuildRpcCall {
    FIntrepidNetworkGUID object;
    uint32_t field = 0;
    size_t parameters_pos = 0;
    size_t parameter_bits = 0;
};

class GuildRpcCodec {
public:
    static constexpr uint32_t kFieldBound = 42;
    static constexpr int kRequestTypeBits = 5;  // EGuildRequestType (_MAX 17): verified, INV pkt439/556, LEAVE pkt341
    static constexpr int kErrorTypeBits = 6;    // EGuildErrorType (_MAX 34): derived (CeilLogTwo(_MAX + 1)), never captured
    static constexpr int kChatCategoryBits = 8; // EChatCategory (ChatMessageCodec::kCategoryBits)

    // S>C functions of the component.
    static constexpr uint32_t kClientGetUpdatedGuildsList = 7, kClientGuildRequestFailed = 8, kClientGuildRequestSucceeded = 9,
                              kClientGuildRequestTimeout = 10, kClientHandleGuildStorageTransaction = 11,
                              kClientInvitePlayerToGuild = 12, kClientReceiveGuildResourceStorageTabs = 13, kClientReportGuildError = 14;
    // C>S functions of the component.
    static constexpr uint32_t kServerAcceptInviteToGuild = 15, kServerAssignGuildLeader = 16, kServerCreateGuild = 17,
                              kServerDeclareWar = 18, kServerDeclineInviteToGuild = 19, kServerDisbandGuild = 20,
                              kServerGetUpdatedGuildData = 21, kServerGetUpdatedGuildsList = 22, kServerGMCreateGuild = 26,
                              kServerInvitePlayerToGuild = 31, kServerKickPlayerFromGuild = 32, kServerLeaveGuild = 33,
                              kServerReassignMemberRanks = 34, kServerRemoveGuildDataListener = 35,
                              kServerRequestGuildStorageLedger = 36, kServerRequestSkillPurchase = 37, kServerRequestSkillRespec = 38,
                              kServerSendMessageToGuild = 39, kServerUpdateRankHierarchy = 40;
    // AAoCPlayerController (net_function_table.inc:167 and :171, base 117: index = line - 90 + 117; checked by test_guild_rpc_codec
    // against NetFunctionTable). No parameters; neither is captured on its own (:171 with the dialogue reset: docs/npc-interaction-vendor-quest.md:258).
    static constexpr uint32_t kControllerOpenCreateGuildPanel = 194, kControllerOpenGuildWarehouse = 198;

    // S>C parameters.
    /// 9. [1][5b type][1][FString message][1b bChatMessageOnly]; a None type and an empty message are left unwritten. Bit-exact: INV pkt439 (432 bits),
    /// pkt556 (368), LEAVE pkt341 (200).
    static BunchWriter request_succeeded(aoc::guilds::GuildRequestType type, const std::string& message, bool chat_only);
    /// 8, EGuildRequestType + FString. Derived: not captured.
    static BunchWriter request_failed(aoc::guilds::GuildRequestType type, const std::string& reason);
    /// 12. Three FStrings, each [1][FString] unless empty. Bit-exact: INV pkt439 (187 bits; the UUID was not written).
    static BunchWriter invite(const std::string& request_uuid, const std::string& inviter, const std::string& guild);
    /// 14, EGuildErrorType (6 bits). Derived.
    static BunchWriter report_error(aoc::guilds::GuildErrorType error);
    /// 7, TArray<FGuildGuidNamePair>: [1][u16 count]{FString name, FGuid}. Derived.
    static BunchWriter updated_guilds_list(const std::vector<GuildNamePair>& guilds);
    /// 10 and the controller's 194 and 198 take no parameter: an empty writer.
    static BunchWriter no_parameters() { return BunchWriter(); }

    /// The S>C content block of a stably named subobject: header, then the field and its parameters.
    static BunchWriter block(const FIntrepidNetworkGUID& component, uint32_t field, const BunchWriter& parameters);

    // C>S.
    /// Reads a C>S content block at `pos` (its first bit): header, field, parameter length. nullopt for a rep layout block, an actor
    /// block, a truncated one or a field of the bound or more.
    static std::optional<GuildRpcCall> read_call(const uint8_t* data, size_t bit_count, size_t pos);
    /// 17 ServerCreateGuild(FString), 26 ServerGMCreateGuild(FString), 31 ServerInvitePlayerToGuild(FString InviteeName). The string
    /// is empty when it was not written; nullopt when bits are left after the string (one parameter). 17 is derived (not captured).
    static std::optional<std::string> read_string(const uint8_t* data, size_t bit_count, size_t pos);
    /// 16 ServerAssignGuildLeader(FGuid), 32 ServerKickPlayerFromGuild(FGuid): the FGuid flattened to four int32 leaves. Derived; nullopt when bits are left after it (one parameter).
    static std::optional<aoc::guilds::Guid> read_guid(const uint8_t* data, size_t bit_count, size_t pos);
    /// 34 ServerReassignMemberRanks(TArray<FGuildMemberRankChangeInfo>): [1][u16 count]{4 x u32 guid, u8 rank}. Derived; nullopt when bits are left after the last element.
    static std::optional<std::vector<GuildRankChange>> read_rank_changes(const uint8_t* data, size_t bit_count, size_t pos);
    /// 40 ServerUpdateRankHierarchy(TArray<FGuildRankData>): [1][u16 count]{FString name, 35 flags of one bit}. Derived. 1-bit flags: struct side
    /// verified (FGuildRankData and FGuildPermissionsSettings have no native NetSerialize: TCppStructOps slot 0x50 is the shared `return false` stub
    /// protocol-ref, design generator struct_has_native_net_serialize on the retail exe, so FRepLayout writes each bool as one bit,
    /// FBoolProperty::NetSerializeItem; docs/plot-actors.md:382-389 proves that rule for FRuntimeTaxDetails). A capture of the RPC itself is still
    /// missing, so bits left after the last element refuse the call (nullopt).
    static std::optional<std::vector<aoc::guilds::GuildRank>> read_rank_hierarchy(const uint8_t* data, size_t bit_count, size_t pos);
    /// 37 ServerRequestSkillPurchase and 38 ServerRequestSkillRespec(TArray<FSkillRankId>): [1][u16 count]{[u64][u64][FName]}, the
    /// FDesignDataObjectId of SkillPurchaseCodec. Derived; nullopt when bits are left after the last element (one parameter).
    static std::optional<std::vector<DesignObjectId>> read_skill_ranks(const uint8_t* data, size_t bit_count, size_t pos);
    /// 39 ServerSendMessageToGuild(FString, EChatCategory, FString). Derived; guild chat itself goes through SendChatMessage (RESEARCH 3).
    static std::optional<GuildMessage> read_message(const uint8_t* data, size_t bit_count, size_t pos);
};

}  // namespace aoc::protocol::emit
