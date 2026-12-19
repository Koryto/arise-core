#pragma once
// A destiny track as the QuestConsumerComponent carries it (docs/destinies.md "Stage 1b"; protocol/emit/quest_codec.h): the objective panel of the
// Destinies window is drawn from these quests, not from 221. Retail's blocks (src/protocol/tools/captured_destiny_questcomp_f*, reference trace
// frames 46813, 47065, 47347, 47506) show their shape:
//
//   * the TRACK quest (Destiny_Novice_*_02, Destiny_Novice_Combat): InstanceGuid = 221's DestinyTrackInstanceGuid, ParentQuestInstanceGuid the root
//     quest's instance (never replicated), one objective per entry of the quest record in the record's order -- the eight tasks' *_01 objectives
//     (start = the quest's start) and the milestones' (start = when Destiny_Reward reached the threshold, -1 until then) -- no active or all-time
//     sub-quests listed, an empty reward, record = the track quest;
//   * one TASK quest per task still running (a completed task's instance is deleted): parent = the track instance, one objective per leaf, the
//     reward as the table names it (source table only);
//   * their variables: quest Completed/Active/Failed/Paused, then 7 per objective (Completed, Active, Failed, Succeeded, Hidden, Count, Awake),
//     and on the track quest the plain-named variable Destiny_Reward (CityHash64("Destiny_Reward"), no quest in its name) last.
//
// A MILESTONE quest (Destiny_Novice_*_Milestone<n>_02; docs/destinies.md "Claim", reference trace frames 324-326) is a child of
// the track quest like a task quest, with one hidden objective (*_03) that is succeeded at once; it is completed the moment its track's Destiny_Reward
// reaches the threshold and then WAITS in the quest list for the Claim button: quest Completed 1 and Active 1, the objective Completed 1, Active 0,
// Succeeded 1, Hidden 1, Count 0, Awake 1 (11 variables, frame 326), its start the time the milestone was reached (also the start of the track quest's
// *_01 objective), the reward its table pays (the item), the track's *_01 objective instance as ObjectiveInstigator.
//
// What the capture does not fix and this derives (docs/destinies.md): the GUIDs of the root parent, of every objective and the quest's
// ObjectiveInstigator (random in retail; here a hash of the quest instance, so a re-send names the same ones), bRewardAggregated (retail: 1 for
// some succeeded objectives and not for others; here: succeeded), a task quest's start (the track's + 1 s, as in frame 47065), and the task quests'
// rolled reward (retail: a Glint and Adventuring XP out of the DestinyBoard_*_Objective_* table). The tables are exported now (design/reward-tables.json),
// so a caller that can roll them hands the roll in (`RewardFor`) and the quest shows what completing it pays; without one only the source table travels.
#include "features/destinies/data/destiny_progress.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/quest_codec.h"

#include <functional>
#include <vector>

namespace aoc::destinies {

/// One replicated quest: its InstanceGuid (the key of both array items), the FNarrativeQuestInstance and its variables.
struct DestinyQuestItem {
    aoc::protocol::emit::QuestGuid instance{};
    aoc::protocol::emit::QuestInstanceWire quest;
    aoc::protocol::emit::QuestVariablesWire variables;
};

/// The reward a task quest shows (FRewardInstance, source tables included); empty: the source table alone.
using RewardFor = std::function<aoc::protocol::emit::RewardInstanceWire(const DestinyTask&, const TaskState&)>;

class DestinyQuestWire {
public:
    /// FNCSItemContextWrapper's TypeId when no item instigates the quest: the item table's (frame 46813, quest 0x5429e8ed2ff3004a).
    static constexpr uint64_t kItemDesignType = 0x244fc238c1d3a8b5ULL;

    /// A GUID derived from `base` and a salt: four words of CityHash64 over "destiny-guid.<base>.<salt>.<half>".
    static aoc::protocol::emit::QuestGuid derived(const aoc::protocol::emit::QuestGuid& base, uint64_t salt);

    /// The InstanceGuid of a track's milestone quest: derived from the track's, so it is the same after every reconnect and nothing is stored for it.
    static aoc::protocol::emit::QuestGuid milestone_instance(const aoc::protocol::emit::QuestGuid& track_instance, size_t milestone);

    /// The key of the plain-named variable the track quest keeps its task count in.
    static uint64_t reward_variable();

    static DestinyQuestItem track_quest(const DestinyCatalog& catalog, const DestinyTrack& track, const TrackState& state);
    static DestinyQuestItem task_quest(const DestinyCatalog& catalog, const DestinyTask& task, const TrackState& track_state, const TaskState& state,
                                       const RewardFor& reward = {});

    /// A reached milestone's quest (completed, waiting for the Claim): `created` is the creation time (FDateTime ticks) of the item it shows.
    static DestinyQuestItem milestone_quest(const DestinyCatalog& catalog, const DestinyTrack& track, size_t milestone, const TrackState& track_state,
                                            uint64_t created = 0);

    /// `quest` as ClientReceiveBlacklistedQuestCompletion (215) carries it for a quest of a track the player has blacklisted (docs/destinies.md "Claim"):
    /// bIsReplicationBlacklisted set, ObjectiveInstigator the track's objective instance (`track_objective`) that started the quest, as frames 263 and 324.
    static aoc::protocol::emit::QuestInstanceWire blacklisted_completion(aoc::protocol::emit::QuestInstanceWire quest,
                                                                       const aoc::protocol::emit::QuestGuid& track_instance, uint64_t track_objective);

    /// The toast of a completed task objective, "Destiny Objective Complete" (the OnSuccess Toast of a task's leaf objective, docs/destinies.md): the callout
    /// retail queues with the task's completion (src/protocol/tools/captured_destiny_callout_115_f264, reference trace frame 264).
    /// The creation time and the queue key are the sender's (a clock and a random FGuid), as in every callout.
    static aoc::protocol::emit::Callout objective_toast();

    /// Whether the milestone was reached and not claimed: the quest that waits for the Claim button.
    static bool unclaimed(const TrackState& state, size_t milestone) { return state.milestone_at[milestone] >= 0 && !((state.milestones_paid >> milestone) & 1); }

    /// What a panel holds for a track: its quest, then the task quests not yet completed, in the catalog's order, then the milestone quests waiting for
    /// their Claim.
    static std::vector<DestinyQuestItem> track_items(const DestinyCatalog& catalog, size_t track_index, const CharacterDestinies& state,
                                                     const RewardFor& reward = {}, uint64_t created = 0);
};

}  // namespace aoc::destinies
