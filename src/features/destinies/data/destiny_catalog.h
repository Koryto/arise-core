#pragma once
// The Destiny tracks as design data (docs/destinies.md; design/destinies.json, written by design generator from
// CacheDB t93 FDestinySystem and the quests, objectives and reward tables it names): per track in the DestinySystem record's
// order -- the order the client sends them -- its root quest, skill tree and track quest, the 8 task quests with their leaf
// objectives, and the milestones with their threshold, quest, reward table and the items the table pays. Ids are the file's
// hex strings.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace aoc::destinies {

struct DesignRef {
    uint64_t id = 0;
    std::string name;
};

/// An FGameplayTagQuery as the objectives use it: any or all of the (lowercase) tags, each matching a tag of its own or below it.
struct TagQuery {
    bool all = false;
    std::vector<std::string> names;
    bool empty() const { return names.empty(); }
};

/// What counts a leaf objective (design generator `leaf_rule`; docs/destinies.md "Stage 2"). One struct for all kinds; each kind reads
/// the members the exporter fills for it.
struct DestinyRule {
    enum class Type { Kill, Gather, Collect, Ability, CompleteQuest, TurnInCrate, SkillTree, Interact, Notify, Level, Certification, Variable, Fed };
    Type type = Type::Fed;
    bool elite = false;                  // Kill: only an elite creature counts
    bool in_combat = false;              // Ability: only while in combat
    bool retroactive = false;            // CompleteQuest: counts what was completed before
    std::string mode;                    // Collect: Sell, Equip, Process, Craft or Purchase
    std::vector<uint64_t> ids;           // Gather: professions; Collect: items; Ability: abilities; TurnInCrate: crates; SkillTree: leveling types; Interact: components
    TagQuery tags;                       // Gather and Collect: the item's tags
    std::vector<std::string> strings;    // Gather and Collect: rarities; Ability: the ability's required tags (all of them, lowercase); CompleteQuest: quest flavors
    std::string name;                    // Notify: the EPlayerEventNotifyType; Certification: the profession; Variable: the player variable
    int32_t min = 0;                     // Level, Certification, Variable: the value that completes it
};

/// The counter a task quest completes on (a *_03 objective); the progress stage reads its kind and count.
struct TaskLeaf {
    uint64_t id = 0;
    std::string name;
    std::string kind;      // ENarrativeObjectiveType without the prefix: Kill, Collect, Custom, ...
    int32_t count = 0;     // CompletionCount
    std::string text;
    bool hidden = false;   // bDefaultHidden: the objective's Hidden variable
    bool awake = false;    // bDefaultAwake: its Awake variable
    bool optional = false; // bOptionalObjective: the task does not wait for it
    uint64_t feeds = 0;    // the leaf its success succeeds (the apprentice rules feed the visible one); 0 none
    DestinyRule rule;
};

/// One of a track's 8 task sub-quests; its tree node is the Destiny_Novice_* node that shows it (empty when none does).
struct DestinyTask {
    DesignRef objective;   // the track quest's *_01 SubQuest objective: succeeding it adds 1 to Destiny_Reward
    DesignRef quest;       // the task quest (*_02)
    std::string title;
    std::string node;
    DesignRef reward_table;  // id 0: the quest names none
    std::vector<TaskLeaf> leaves;
};

struct MilestoneItem {
    uint64_t item = 0;
    std::string name;
    uint32_t quantity = 1;
    uint32_t quality = 0;
};

/// One objective of a quest: the track quest's own, in the record's order (its variables go out in it), or a milestone quest's.
struct TrackObjective {
    uint64_t id = 0;
    bool hidden = false;
    bool awake = false;
};

struct DestinyMilestone {
    DesignRef objective;       // the hidden SubQuest objective MilestoneRewardObjectives names
    int32_t threshold = 0;     // it activates at LocalVariable(Destiny_Reward) >= threshold
    DesignRef quest;           // the milestone quest a 222 preview names
    std::vector<TrackObjective> leaves;  // the quest's own objectives (one, the *_03 its OnStart succeeds at once)
    std::optional<std::string> quest_fname;  // the FName text that preview's QuestId carries; none = NAME_None
    DesignRef reward_table;
    std::vector<MilestoneItem> items;
};

struct DestinyTrack {
    std::string name;          // FirstStep, InitiateAdventuring, Gathering, Processing, Crafting, Combat
    std::string title;
    DesignRef root_quest;      // FDestinyTrackData::DestinyTrackQuest: what 528, 529, 221 and 222 name a track by
    DesignRef skill_tree;
    DesignRef track_quest;     // the quest the root grants; its instance GUID is 221's DestinyTrackInstanceGuid
    int32_t total = 0;         // 221's TotalTrackQuests: the task count
    std::vector<TrackObjective> objectives;  // the track quest's objectives: the tasks' *_01 and the milestones', in the record's order
    std::vector<DestinyTask> tasks;
    std::vector<DestinyMilestone> milestones;
};

class DestinyCatalog {
public:
    /// Throws std::runtime_error when the file cannot be read or is malformed.
    static DestinyCatalog load(const std::filesystem::path& path);

    const std::vector<DestinyTrack>& tracks() const { return tracks_; }
    /// The track a root quest id names; null for any other id.
    const DestinyTrack* by_root(uint64_t root_quest) const;

    uint64_t quest_type() const { return quest_type_; }
    uint64_t skill_tree_type() const { return skill_tree_type_; }
    uint64_t objective_type() const { return objective_type_; }
    uint64_t reward_table_type() const { return reward_table_type_; }
    /// WBP_Destinies' one category and its trees in display order.
    const std::string& category_label() const { return category_label_; }
    const std::vector<uint64_t>& category_trees() const { return category_trees_; }

private:
    std::vector<DestinyTrack> tracks_;
    uint64_t quest_type_ = 0, skill_tree_type_ = 0, objective_type_ = 0, reward_table_type_ = 0;
    std::string category_label_;
    std::vector<uint64_t> category_trees_;
};

}  // namespace aoc::destinies
