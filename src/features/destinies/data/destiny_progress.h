#pragma once
// A character's progress in the six Destiny tracks (docs/destinies.md "Stage 2"), as a pure model: no network, no database, no clock of its own.
//
// A destiny is a quest tree (docs/destinies.md 1.3): per track 8 task quests, each completed by its leaf objectives; every completed task adds 1 to the
// track quest's variable Destiny_Reward, and the milestones activate at its thresholds. This holds what a server needs to run that and show it:
// per task the count of each leaf and which are met, per track Destiny_Reward and when each milestone was reached. `apply` feeds it one event and
// returns what changed, for the caller to store and to show on the panel. It does NOT pay anything: a completed task and a reached milestone are recorded, and
// DestinyService pays them (docs/destinies.md "Stage 3") and sets TaskState::paid / TrackState::milestones_paid with the grant.
//
// An event is what the server saw -- a kill, an item gathered, an ability used. Whether it counts for a leaf is the leaf's rule
// (data/destiny_catalog.h DestinyRule, from the objective's type data). A Level, Certification or Variable event with `absolute` is a state, not an
// increment (the level reached, the tier held, the total so far): it only ever raises what is counted, so it can be repeated (on login, to count what
// was already true).
#include "features/destinies/data/destiny_catalog.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::destinies {

using DestinyGuid = std::array<uint32_t, 4>;

struct DestinyEvent {
    enum class Kind { Kill, Gather, Collect, Ability, CompleteQuest, TurnInCrate, SkillTree, Interact, Notify, Level, Certification, Variable };
    Kind kind = Kind::Kill;
    int32_t amount = 1;        // how many, or with `absolute` the total so far
    bool absolute = false;
    // Kill
    bool elite = false;
    // Gather and Collect
    std::string mode;          // Collect: Sell, Equip, Process, Craft or Purchase
    uint64_t profession = 0;   // Gather: the gathering profession (a design id)
    std::vector<std::string> tags;  // the item's GameplayTags, lowercase (an item that has "item.resource.raw.fish" also has its parents)
    std::string rarity;        // the item's EItemRarity name; empty when not known
    // Ability
    bool in_combat = false;
    // Gather and Collect: the item; Ability: the ability (tags above are its ability tags); TurnInCrate: the crate type;
    // SkillTree: the leveling type; Interact: the interactable component definition
    uint64_t id = 0;
    // CompleteQuest: the quest flavor (Quest, Commission); Notify: the EPlayerEventNotifyType; Certification: the profession name; Variable: its name
    std::string name;
    int32_t value = 0;         // Level: the level; Certification: the tier
};

/// The events the server raises, one constructor each (the sites that raise them say what they saw and nothing about quests).
namespace event {
inline DestinyEvent kill(bool elite) {
    DestinyEvent e;
    e.kind = DestinyEvent::Kind::Kill;
    e.elite = elite;
    return e;
}
inline DestinyEvent notify(const std::string& type, int32_t amount = 1) {
    DestinyEvent e;
    e.kind = DestinyEvent::Kind::Notify;
    e.name = type;
    e.amount = amount;
    return e;
}
inline DestinyEvent ability(uint64_t ability, std::vector<std::string> tags, bool in_combat) {
    DestinyEvent e;
    e.kind = DestinyEvent::Kind::Ability;
    e.id = ability;
    e.tags = std::move(tags);
    e.in_combat = in_combat;
    return e;
}
/// A quest of `flavor` completed; with `total` the number completed so far instead (the retroactive count).
inline DestinyEvent quest_completed(const std::string& flavor, int32_t amount = 1, bool total = false) {
    DestinyEvent e;
    e.kind = DestinyEvent::Kind::CompleteQuest;
    e.name = flavor;
    e.amount = amount;
    e.absolute = total;
    return e;
}
inline DestinyEvent with_id(DestinyEvent::Kind kind, uint64_t id, int32_t amount = 1) {
    DestinyEvent e;
    e.kind = kind;
    e.id = id;
    e.amount = amount;
    return e;
}
inline DestinyEvent level(int32_t level) {
    DestinyEvent e;
    e.kind = DestinyEvent::Kind::Level;
    e.value = level;
    return e;
}
inline DestinyEvent certification(const std::string& profession, int32_t tier) {
    DestinyEvent e;
    e.kind = DestinyEvent::Kind::Certification;
    e.name = profession;
    e.value = tier;
    return e;
}
/// A player variable: added to, or with `total` set to at least `amount` (a state such as HasBecomeCitizen).
inline DestinyEvent variable(const std::string& name, int32_t amount = 1, bool total = false) {
    DestinyEvent e;
    e.kind = DestinyEvent::Kind::Variable;
    e.name = name;
    e.amount = amount;
    e.absolute = total;
    return e;
}
}  // namespace event

struct TaskState {
    DestinyGuid instance{};               // the task quest's InstanceGuid on the wire
    std::vector<int32_t> counts;          // per leaf, in the catalog's order
    uint32_t done_mask = 0;               // bit i: leaf i is met
    bool completed = false;
    double completed_at = -1;
    bool paid = false;                    // its reward table was given (stage 3: the model never sets it, the service does with the grant)
    bool done(size_t leaf) const { return (done_mask >> leaf) & 1u; }
};

struct TrackState {
    DestinyGuid instance{};               // the track quest's InstanceGuid: 221's DestinyTrackInstanceGuid
    bool blacklisted = true;              // not shown on the panel (901); UNVERIFIED default (docs/destinies.md "Stage 1b")
    double started_at = 0;
    int32_t reward = 0;                   // Destiny_Reward: the tasks completed
    std::vector<double> milestone_at;     // per milestone, in the catalog's order: when it was reached, -1 not yet
    int32_t milestones_paid = 0;          // a bit per milestone, set when its reward was paid (stage 3; the model never sets it, the service does with the grant)
    std::vector<TaskState> tasks;
    bool complete() const { return reward >= static_cast<int32_t>(tasks.size()); }
};

struct CharacterDestinies {
    std::vector<TrackState> tracks;       // in the catalog's order
};

struct DestinyChange {
    struct Task {
        size_t track = 0, task = 0;
    };
    std::vector<Task> touched;            // tasks whose counts or flags changed, the completed ones among them
    std::vector<Task> completed;          // tasks completed by this event
    std::vector<Task> milestones;         // milestones reached by this event (`task` is the milestone's index)
    bool any() const { return !touched.empty(); }
};

class DestinyProgress {
public:
    /// Every track at zero with GUIDs from `new_guid`, shown on no panel.
    static CharacterDestinies fresh(const DestinyCatalog& catalog, const std::function<DestinyGuid()>& new_guid, double now);

    /// Whether a loaded state has the catalog's shape (tracks, tasks, leaves, milestones), so the model can index it by the catalog.
    static bool fits(const DestinyCatalog& catalog, const CharacterDestinies& state);

    /// Counts `event` for every leaf it counts for, completes the tasks whose required leaves are met, adds them to Destiny_Reward and marks the
    /// milestones whose threshold that reached (at `now`).
    static DestinyChange apply(const DestinyCatalog& catalog, CharacterDestinies& state, const DestinyEvent& event, double now);

    /// What a leaf counts to: its CompletionCount; 1 for a state (level, tier, fed); a variable's `min`.
    static int32_t target(const TaskLeaf& leaf);

    /// Whether `names` (an item's or ability's lowercase tags) satisfy the query: any or all of the query's tags, each matched by an equal tag or one
    /// below it (GameplayTag matching is by parent). An empty query matches everything.
    static bool tags_match(const TagQuery& query, const std::vector<std::string>& names);

    /// Whether `event` is one the leaf's rule counts.
    static bool counts_for(const TaskLeaf& leaf, const DestinyEvent& event);
};

}  // namespace aoc::destinies
