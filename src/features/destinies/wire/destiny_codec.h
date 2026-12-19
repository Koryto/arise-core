#pragma once
// The Destinies window's five controller RPCs (docs/destinies.md "Wire"; decoded to the last bit from
// pcaps/wire reference trace frames 46798-47728 and classes/tank/
// aoc_tank_everything_20260203_211909.pcap frames 19317-19328; src/protocol/tools/captured_destiny_*, design generator).
//
// Field indices: 117 + the function's position in src/net/rpc/net_function_table.inc (inc line - 90), the rule of
// features/party/wire/party_rpc_codec.h; the lines are the table's, reliability is "reliable" for all five.
//
//   215 ClientReceiveBlacklistedQuestCompletion(FNarrativeQuestInstance) S>C  inc:188
//   221 ClientReceiveDestinyClientData(FDestinyClientData)               S>C  inc:194
//   222 ClientReceiveDestinyTrackMilestoneRewards(int64, TArray<FQuestPreview>)  S>C  inc:195
//   528 ServerGetDestinyClientData(TArray<FDestinyTrackData>)            C>S  inc:501
//   529 ServerGetDestinyTrackMilestoneRewards(FDestinyTrackData)         C>S  inc:502
//   901 ServerSetQuestBlacklisted(FGuid, bool)                           C>S  inc:874
//
// Shapes (docs/rpc-parameter-wire.md; protocol/emit/rpc_parameters.h): every parameter but a bool is preceded by one "sent" bit,
// a TArray is a u16 count and the elements' leaves, a struct is flattened into its leaves, an F*Id is [u64 Guid][u64 TypeId][FName]
// (QuestCodec::write_design_id; the client sends and the server answers every Name as NAME_None, bar the 222 previews' quest ids).
//
//   528  [1][u16 n] n x FDestinyTrackData                      4908 bits for the six tracks
//        FDestinyTrackData = [FNarrativeQuestV2Id DestinyTrackQuest][FSkillTreeId DestinyTrackSkillTree]
//                            [u16 m] m x [FNarrativeObjectiveV2Id MilestoneRewardObjectives]
//   529  [1] FDestinyTrackData                                 839 bits (702 for Combat, m = 3)
//   221  [1][u16 n] n x { [FNarrativeQuestV2Id][FGuid DestinyTrackInstanceGuid][i32 CompletedTrackQuests][i32 TotalTrackQuests][1 bIsActive] }
//                                                              1997 bits for six
//   222  [1][i64 DestinyTrackQuest = the root quest id][1][u16 n] n x FQuestPreview
//        FQuestPreview = [FGuid InstanceGuid][FNarrativeQuestV2Id QuestId][u16 k] k x [FNarrativeObjectiveV2Id InitialObjectives]
//                        [FRewardInstance (QuestCodec::write_reward)][i64 NodeId][1 bCompletedAlready]
//   901  [1][FGuid QuestInstanceGuid][1 bSetBlacklisted]       130 bits
//   215  [1] FNarrativeQuestInstance with its base FIRST: [FGuid InstanceGuid][u64 RecordId], then the members in QuestCodec::write_quest_members' order
//        (the FastArray item carries the base last). Captured, reference trace frames 263 (a task, 2115 bits), 324 (a milestone,
//        3051), 325 (the track quest 4951, the root quest 2016): src/protocol/tools/captured_destiny_blacklisted_215_*; every payload decodes to its last bit.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/quest_codec.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::destinies {

using aoc::protocol::emit::QuestDesignId;
using aoc::protocol::emit::QuestGuid;
using aoc::protocol::emit::RewardInstanceWire;

/// FDestinyTrackData (SDK 0x80): what 528 lists and 529 names; the client sends the DestinySystem record verbatim.
struct DestinyTrackData {
    QuestDesignId quest;       // DestinyTrackQuest: the root quest
    QuestDesignId skill_tree;  // DestinyTrackSkillTree
    std::vector<QuestDesignId> milestone_objectives;
    bool operator==(const DestinyTrackData&) const = default;
};

/// FDestinyTrackClientData (SDK 0x58).
struct DestinyTrackClientData {
    QuestDesignId quest;       // DestinyTrackQuest: the root quest
    QuestGuid instance{};      // DestinyTrackInstanceGuid: the instance of the track quest in the quest cache
    int32_t completed = 0, total = 0;
    bool active = false;
    bool operator==(const DestinyTrackClientData&) const = default;
};

/// FQuestPreview (SDK 0x180).
struct DestinyQuestPreview {
    QuestGuid instance{};
    QuestDesignId quest;
    std::vector<QuestDesignId> initial_objectives;
    RewardInstanceWire reward;
    int64_t node = 0;
    bool completed_already = false;
};

struct DestinyMilestoneRewards {
    uint64_t track_quest = 0;  // the root quest's guid alone, as the int64 parameter carries it
    std::vector<DestinyQuestPreview> previews;
};

struct QuestBlacklistRequest {
    QuestGuid instance{};
    bool blacklisted = false;
};

class DestinyCodec {
public:
    static constexpr uint32_t kClientReceiveBlacklistedQuestCompletion = 215;
    static constexpr uint32_t kClientReceiveDestinyClientData = 221;
    static constexpr uint32_t kClientReceiveDestinyTrackMilestoneRewards = 222;
    static constexpr uint32_t kServerGetDestinyClientData = 528;
    static constexpr uint32_t kServerGetDestinyTrackMilestoneRewards = 529;
    static constexpr uint32_t kServerSetQuestBlacklisted = 901;

    static bool handles(uint32_t field) {
        return field == kServerGetDestinyClientData || field == kServerGetDestinyTrackMilestoneRewards ||
               field == kServerSetQuestBlacklisted;
    }

    // Every reader takes the parameters from bit `pos` to bit `end` and returns nullopt for a short read, a count that does not fit,
    // an item the codec does not model or bits left over; none throws. A parameter whose sent bit is clear is its default (empty).

    /// 528.
    static std::optional<std::vector<DestinyTrackData>> read_client_data_request(const uint8_t* data, size_t end, size_t pos);
    static aoc::protocol::emit::BunchWriter client_data_request(const std::vector<DestinyTrackData>& tracks);

    /// 529.
    static std::optional<DestinyTrackData> read_milestone_request(const uint8_t* data, size_t end, size_t pos);
    static aoc::protocol::emit::BunchWriter milestone_request(const DestinyTrackData& track);

    /// 901.
    static std::optional<QuestBlacklistRequest> read_set_blacklisted(const uint8_t* data, size_t end, size_t pos);
    static aoc::protocol::emit::BunchWriter set_blacklisted(const QuestBlacklistRequest& request);

    /// 215: a quest of a blacklisted track that completed (the quest itself is not in the quest cache). Throws std::invalid_argument for a count that
    /// does not fit its field.
    static aoc::protocol::emit::BunchWriter blacklisted_completion(const aoc::protocol::emit::QuestInstanceWire& quest);
    static std::optional<aoc::protocol::emit::QuestInstanceWire> read_blacklisted_completion(const uint8_t* data, size_t end, size_t pos);

    /// 221. Throws std::invalid_argument for more than 65535 tracks.
    static aoc::protocol::emit::BunchWriter client_data(const std::vector<DestinyTrackClientData>& tracks);
    static std::optional<std::vector<DestinyTrackClientData>> read_client_data(const uint8_t* data, size_t end, size_t pos);

    /// 222. Throws std::invalid_argument for a count that does not fit its field or an item ItemInstanceCodec::encode_plain refuses.
    static aoc::protocol::emit::BunchWriter milestone_rewards(const DestinyMilestoneRewards& rewards);
    static std::optional<DestinyMilestoneRewards> read_milestone_rewards(const uint8_t* data, size_t end, size_t pos);
};

}  // namespace aoc::destinies
