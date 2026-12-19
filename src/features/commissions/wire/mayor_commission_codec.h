#pragma once
// The mayor's Commissions tab on the wire (docs/mayor-commissions.md): the panel asks with
// ServerRequestMayoralCommissionHand (804, no parameters), buys with ServerPurchaseMayoralCommission (750, one
// int64) and is answered with ClientReceiveMayoralCommissionHand (228, one FNodeMayorCommissionData).
//
// The 228's parameter is the archive form of FNodeMayorCommissionData, bit-exact on nine retail payloads
// (16545..28215 bits, consumed == bits; ~/.local/share/aoc-re-exports/2026-09-30-commissions/dec228.txt), four of
// them committed as src/protocol/tools/captured_commission_hand_228_*:
//   [1 structure bit][u64 Node]
//   [u16 n] n x { u64 CommissionRecordId, FRewardInstance }                                        the hand
//   [u16 n] n x { FGuid InstanceGuid, u64 CommissionRecordId, i64 ExpirationTime, u64 TargetNode,
//                 [u16 n] n x FGuid CharactersCompleted, i32 Completions, 1 bSupercharged,
//                 FRewardInstance }                                                                 the actives
//   [u16 n] n x { u64 CommissionRecordId, i64 CooldownTimeEnd, 1 bCompleted, 1 bAcknowledged }      the cooling
//   [i32 SlotCount]
// FRewardInstance (archive form, i32 counts):
//   [i32 n] n x FItemInstance (ItemInstanceCodec: present bit first), [i32 NodeActivityExperience],
//   [i32 GuildActivityExperience], [i32 n] n x { u64 guid, u64 type, i32 } Experience, the same for Currency,
//   [i32 n] n x { u64 guid, u64 type } SourceRewardTableIds.
// A cooling entry was never non-empty in a capture: its layout is the struct's, not measured.
//
// The mayoral board's list, ClientReceiveMayoralCommissions (229, TArray<FMayoralCommissionClientData> CommissionList,
// int64 NodeGuid), was never captured (~/.local/share/aoc-re-exports/2026-09-30-commissions/NOTES.md:15). Its layout
// below is INFERRED from the 228: the struct's property order (client type layout),
// RpcParameterWriter's array and int64 parameter forms (rpc_parameters.h:11-16), and the archive form of FGuid and
// FRewardInstance the 228 measured:
//   [1 present][u16 n] n x { u64 CommissionRecordId, FGuid CommissionInstanceGuid, 1 bSupercharged, i32 Completions,
//                            1 bPlayerAlreadyCompleted, i64 Expiration, FRewardInstance Reward }
//   [1 present][u64 NodeGuid]
// The 229 is the only call that opens the client's "Mayoral Commission Board" window (client CL439850: its handler builds a
// UCommissionBoardMaster titled so, docs/mayor-commissions.md "The Mayoral board"). A card's button sends
// ServerActivateMayoralCommission (382, one FGuid: the card's CommissionInstanceGuid), also never captured:
//   382  [1][FGuid], 129 bits -- the shape of 718's (CommissionBoardCodec::read_guid_parameter reads both).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

/// An FDesignDataObjectId on the wire in a reward: the record guid and its type hash (no name; skill_purchase_codec.h's DesignObjectId is the named form).
struct RewardObjectId {
    uint64_t guid = 0;
    uint64_t type = 0;
    bool operator==(const RewardObjectId&) const = default;
};

struct RewardAmount {
    RewardObjectId id;
    int32_t amount = 0;
};

struct RewardInstance {
    std::vector<PlainItemWireState> items;
    int32_t node_experience = 0;
    int32_t guild_experience = 0;
    std::vector<RewardAmount> experience;
    std::vector<RewardAmount> currency;
    std::vector<RewardObjectId> sources;
};

using WireGuid = std::array<uint32_t, 4>;

struct MayorHandEntry {
    uint64_t record = 0;
    RewardInstance reward;
};

struct MayorActiveCommission {
    WireGuid instance_guid{};
    uint64_t record = 0;
    int64_t expiration_time = 0;  // the game-instance clock (docs/cooldown-clock.md), seconds
    uint64_t target_node = 0;
    std::vector<WireGuid> characters_completed;
    int32_t completions = 0;
    bool supercharged = false;
    RewardInstance reward;
};

struct MayorCoolingCommission {
    uint64_t record = 0;
    int64_t cooldown_time_end = 0;
    bool completed = false;
    bool acknowledged = false;
};

/// One FMayoralCommissionClientData: an active commission as the board's window lists it.
struct MayoralCommissionClientData {
    uint64_t record = 0;
    WireGuid instance_guid{};
    bool supercharged = false;
    int32_t completions = 0;
    bool player_already_completed = false;
    int64_t expiration = 0;  // the game-instance clock, seconds (as the 228's ExpirationTime)
    RewardInstance reward;
};

/// A 229's two parameters.
struct MayoralCommissionList {
    std::vector<MayoralCommissionClientData> commissions;
    int64_t node = 0;
};

struct NodeMayorCommissionData {
    int64_t node = 0;
    std::vector<MayorHandEntry> hand;
    std::vector<MayorActiveCommission> active;
    std::vector<MayorCoolingCommission> cooling;
    int32_t slot_count = 0;
};

class MayorCommissionCodec {
public:
    // net_function_table.inc row + 27 (ServerPurchaseMayoralCommission :723, ServerRequestMayoralCommissionHand
    // :777, ClientReceiveMayoralCommissionHand :201); the captured field indices agree
    // (captured_commission_*.json "rpc_field").
    static constexpr uint32_t kRequestField = 804;
    static constexpr uint32_t kPurchaseField = 750;
    static constexpr uint32_t kHandField = 228;
    // net_function_table.inc :202 (ClientReceiveMayoralCommissions) + 27, one row after the 228's; never captured.
    static constexpr uint32_t kListField = 229;
    // net_function_table.inc :355 (ServerActivateMayoralCommission) + 27; never captured.
    static constexpr uint32_t kActivateField = 382;

    /// 382 as the client writes it (tests and probes): [1][FGuid]. GameServer reads it with
    /// CommissionBoardCodec::read_guid_parameter, 718's reader.
    static BunchWriter activate_request(const WireGuid& instance_guid);

    /// 228. Throws std::invalid_argument for an item ItemInstanceCodec::encode_plain refuses or a count that does not
    /// fit its field.
    static BunchWriter hand_reply(const NodeMayorCommissionData& data);

    /// A 228 as the client reads it (tests, probes); nullopt on a truncated payload, an item the codec does not
    /// model, or bits left over. Never throws.
    static std::optional<NodeMayorCommissionData> read_hand_reply(const uint8_t* data, size_t bit_count, size_t pos);

    /// 229 (layout INFERRED, see the top). Throws std::invalid_argument for an item ItemInstanceCodec::encode_plain
    /// refuses or more than 65535 commissions. An empty list is still written present with a zero count: the reader
    /// takes either form, and this one needs no second guess at what the client omits.
    static BunchWriter commission_list(int64_t node, const std::vector<MayoralCommissionClientData>& commissions);

    /// A 229 as the client would read it (tests, probes); nullopt on a truncated payload or bits left over. A clear
    /// present bit is the parameter's default (no commissions, node 0). Never throws.
    static std::optional<MayoralCommissionList> read_commission_list(const uint8_t* data, size_t bit_count, size_t pos);

    /// 750: [1][u64 CommissionRecordId]. nullopt when truncated or bits are left over; a clear present bit is the
    /// default record 0. Never throws.
    static std::optional<uint64_t> read_purchase(const uint8_t* data, size_t bit_count, size_t pos);

    /// 750 as the client writes it (tests and probes).
    static BunchWriter purchase_request(uint64_t record);
};

}  // namespace aoc::protocol::emit
