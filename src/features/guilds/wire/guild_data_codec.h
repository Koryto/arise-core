#pragma once
// The guild component's replicated state on the wire (docs/guilds.md "Wire"; the evidence is two protocol observations of the Rogue
// QiyanaSupport, 2026-02-04: INV social/guild_management/being_invited_into_a_guild, LEAVE social/guild_management/leaving_guild_with_guild_ui).
// Fixtures: src/protocol/tools/captured_guild_*.{bin,json}, design generator, held bit for bit in
// test_guild_data_codec.
//
// UIntrepidGuildComponent is a subobject at pawn+40. Its RepLayout stream is `[1 bit 0][SIP handle][value]... [SIP 0]` (the shape
// AlignmentCodec::alignments_properties writes), over the 22 handles of docs/game/re/other-player-layout.json layouts["40"]:
//   3 GuildName (FString)                            4 GuildData (ONE handle, native NetSerialize: docs/game/re/struct-net-serialize.json "FGuildData": true)
//   5 GuildMemberData.CharacterName (FString)        6-9 CharacterGuid A-D (int32 each)     10 RankIndex (u8)   11 CharacterLevel (u8)
//   12 CharacterClass (5 bits: ECharacterClass _MAX 22)   13 LastTimeOnlineRealTime (u64)   14 TimeJoinedRealTime (u64)
//   15 AssignedGroupIndex (i8)                       16-19 GuildGuid A-D (int32 each)       20 bIsOnline (1 bit)
//   21 GuildWarData (TArray<FWarDisplayData>, never seen)                                   22 GuildCooldown.Ticks (int64)
// Both captures send h5-h13 and h16-h20 together and never h14, h15 or h21, which hold their defaults; this codec does the same.
//
// FGuildData's native form is plain `Ar <<` in member order (INV bits 121-33921, decoded to the last bit): FString = int32 length
// (negative: UTF-16) + characters incl. the terminator, **a bool is 32 bits**, TArray = int32 count then the elements, an FGuid four u32
// words, FDesignDataObjectId [i64 Guid][i64 TypeId] (no FName). Its member order is guild_types.h, with the per-rank 35 flags as 35 u32
// and the member list's elements as [FString name][FGuid][u8 rank][u8 level][u8 class][u64 last online][u64 joined][i8 group][FGuid guild][u32 online].
#include "features/guilds/data/guild_types.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <cstdint>
#include <optional>
#include <string>

namespace aoc::protocol::emit {

/// One RepLayout update of the guild component: the properties that are present are written, in handle order.
struct GuildComponentState {
    std::optional<std::string> name;                     // h3
    std::optional<aoc::guilds::GuildData> data;          // h4
    std::optional<aoc::guilds::GuildMember> member;      // h5-h13, h16-h20 (time_joined and group are h14 and h15: not written)
    std::optional<int64_t> cooldown_ticks;               // h22, .NET ticks (100 ns since 0001-01-01 UTC)
    bool operator==(const GuildComponentState&) const = default;
};

class GuildDataCodec {
public:
    static constexpr uint32_t kHandleName = 3, kHandleData = 4, kHandleMemberName = 5, kHandleMemberLevel = 11,
                              kHandleMemberClass = 12, kHandleLastOnline = 13, kHandleTimeJoined = 14, kHandleGroup = 15,
                              kHandleOnline = 20, kHandleWarData = 21, kHandleCooldown = 22;
    static constexpr int kClassBits = 5;  // ECharacterClass, client type layout (_MAX 22); INV h12 is 5 bits
    static constexpr uint64_t kTicksAtUnixEpoch = 621355968000000000ULL;  // 1970-01-01 in .NET ticks

    /// The ticks of a unix time in seconds (INV/LEAVE: 639061953920000000 is 2026-02-09 00:56:32 UTC).
    static int64_t ticks_of_unix(int64_t seconds) { return static_cast<int64_t>(kTicksAtUnixEpoch) + seconds * 10000000LL; }

    /// FGuildData's native form (the payload of h4).
    static void write_guild_data(BunchWriter& out, const aoc::guilds::GuildData& data);
    /// Reads it back at `pos` (advanced). nullopt for a truncated or oversized input and for a non-empty
    /// WarDeclarationChargesOnCooldown, UnlockedGroups or GuildGuidToWarData (no capture shows an element).
    static std::optional<aoc::guilds::GuildData> read_guild_data(const uint8_t* data, size_t bit_count, size_t& pos);

    /// The RepLayout property stream of one update.
    static BunchWriter component_properties(const GuildComponentState& state);
    /// Reads one back: the first bit, the handles to the closing SIP 0. nullopt on a handle this codec does not know (14, 15, 21),
    /// a truncated stream or trailing bits.
    static std::optional<GuildComponentState> read_component_properties(const uint8_t* data, size_t bit_count, size_t pos);

    /// The content block of a stably named subobject carrying the stream (write_subobject_rep_layout_block).
    static BunchWriter component_block(const FIntrepidNetworkGUID& component, const GuildComponentState& state);
};

}  // namespace aoc::protocol::emit
