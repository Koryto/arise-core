#pragma once
// A world event's reward (M3; DESIGN.md D18, 5.3, R10; M3 SPEC 0, 3, 6 R1-R3). Pure: no server, no clock of its own.
//
//  * The roll (`roll_event_reward`): a quest's Rewards tables (t255, the catalog's `reward_tables`) rolled by the
//    client's rules (items::LootRoller) with a creature's expression context (items::MobLootContext) whose subject is
//    the quest's t365 Level: GetNarrativeContentLevel() is that level, the formulas' only input (M3 SPEC 3.2). So
//    Base_Event_Easy/Medium/Hard pay XP(L, t) = Round((50L + 50) / 19 * 60 * t * 1.3) and Round(0.25 (L + 1) / 19 * 60
//    * t * 1.3) Glint units, t = 0.5, 3 and 7 (Goblin L7 Easy: 821 XP and 4 Dull; Grem L8 Medium: 5542 and 2 Dim + 8
//    Dull; retail 824 and 5544 -- within 4, as story 1113's 1504 for 1500). Glint is paid coin-style across its tiers,
//    the highest first (items::split_glint). A NodeActivity line pays the operator file's amount for its value
//    (reward_node_xp: "-1" 135, "0" 270, "1" UNKNOWN and so not paid, said); world::story_roll reads the value as an
//    expression, which drops "0" and pays "1" as 1, so it is not used here. Currency is not given (none is kept), said.
//    The same inputs and seed give the same roll; each roll is one log line (`text`).
//  * Once per quest instance, at its start (PROVEN: the item creation time is the quest's start, pkt191 and pkt1327),
//    shared by every participant (INFERRED: rolled before anyone joins, from the quest's level alone).
//  * A player's copy (`player_reward`): the same stacks, each with a GUID derived from the quest instance, the player
//    and the stack's index -- the same on every call, so field 2 and the reward storage name the same items -- and the
//    quest's start as its creation time. Whether retail's participants share the GUIDs is UNKNOWN; each owns its copy
//    here.
//  * A player's reward store in a run (`EventRewardStore`): what each reward stage gave them, slot by slot, until they
//    take it (EventRuntime::open_chest, take_reward; event_runtime.h).
#include "features/dynamic_events/data/event_types.h"
#include "items/creature_loot.h"
#include "items/item_definition_catalog.h"
#include "items/loot_tables.h"
#include "protocol/emit/quest_codec.h"
#include "stats/stat_design_data.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

/// What a roll needs besides the tables.
struct EventRewardInputs {
    const items::RewardTableCatalog* tables = nullptr;
    const items::ItemDefinitionCatalog* items = nullptr;  // a variation's quality, a created durability; may be null
    const stats::StatDesignData* design = nullptr;        // EvalFormula, EvalCurve, GetTerm
    std::vector<items::GlintTier> glint;                  // Certificate_T1_Glint .. T6, the lowest first
    /// The operator file's reward_node_xp: a NodeActivity value's amount; null or not named pays none.
    std::map<std::string, std::optional<int32_t>> node_xp;
};

/// The design data a roll reads, loaded from a design directory: the stat formulas, the item definitions and the
/// glint tiers (design/creature-loot.json). The server has these loaded already; the tests and tools use this.
struct EventRewardDesign {
    stats::StatDesignData stats;
    items::ItemDefinitionCatalog definitions;
    std::vector<items::GlintTier> glint;
    static EventRewardDesign load(const std::filesystem::path& design_dir);
};

/// A glint tier list, as design/creature-loot.json's `glint_tiers` ({tiers: [{item_id, default_quality,
/// tiered_conversion_rate}]}) or design/story-quests.json's ([{item_id, default_quality, rate}]) hold it.
std::vector<items::GlintTier> glint_tiers_from_json(const nlohmann::json& section);

struct EventRewardItem {
    uint64_t item = 0;
    uint32_t quantity = 0, quality = 1;
    bool operator==(const EventRewardItem&) const = default;
};

struct EventRewardXp {
    std::string type;  // Adventuring, Weapon, Profession, ...
    uint64_t context = 0, profession = 0;
    int64_t amount = 0;
};

/// One quest instance's rolled reward.
struct EventRewardRoll {
    uint64_t quest = 0;
    int32_t level = 0;
    std::vector<uint64_t> tables;
    std::vector<EventRewardItem> items;  // the glint last, its highest tier first
    std::vector<EventRewardXp> experience;
    int32_t node_xp = 0;
    std::vector<std::string> notes;  // what the roll could not do or did not pay
    int64_t xp(std::string_view type) const;
    bool empty() const { return items.empty() && experience.empty() && node_xp == 0; }
    /// One line: "4 Dull Glint ... (item x4 q1), Adventuring 821 XP, node XP 135 (table ...; L7)" plus the notes.
    std::string text(const items::ItemDefinitionCatalog* definitions = nullptr) const;
};

/// Rolls `tables` for a quest of level `level`, with dice seeded by `seed`: the same inputs and seed, the same roll.
EventRewardRoll roll_event_reward(const EventRewardInputs& inputs, uint64_t quest, const std::vector<uint64_t>& tables,
                                  int32_t level, uint64_t seed);

/// .NET ticks (100 ns since 0001-01-01) of a wall instant: an item's CreationTime (commission_ticks' rule).
uint64_t event_ticks(double wall_seconds);

/// A GUID derived from a quest instance, a player and an index (splitmix64, as commission_derived_guid); never zero.
std::array<uint32_t, 4> event_derived_guid(const EventGuid& seed, std::string_view player, uint32_t index);

/// One stack of a player's reward, as the reward storage holds it.
struct EventRewardStack {
    std::array<uint32_t, 4> guid{};
    EventRewardItem item;
    uint64_t created_ticks = 0;
    std::string guid_hex() const;
};

/// One player's copy of a quest's reward.
struct EventPlayerReward {
    std::string key;
    uint64_t quest = 0;
    EventGuid quest_guid;
    std::vector<EventRewardStack> stacks;  // slot i holds stacks[i] when it is put in the reward storage
    std::vector<EventRewardXp> experience;
    int32_t node_xp = 0;
    std::vector<uint64_t> tables;
    int64_t xp(std::string_view type) const;
};

/// A player's copy of `roll`: its stacks with GUIDs derived from (`quest_guid`, `key`, index), created at
/// `created_ticks` (the quest's start).
EventPlayerReward player_reward(const EventRewardRoll& roll, const EventGuid& quest_guid, std::string_view key,
                                uint64_t created_ticks);

/// "Dull Glint x4 q1, ..." (the definitions' names; an id without them), or "nothing".
std::string stacks_text(const std::vector<EventRewardStack>& stacks,
                        const items::ItemDefinitionCatalog* definitions = nullptr);

/// One quest instance's roll in a run, made at its start.
struct EventQuestReward {
    EventRewardRoll roll;
    EventGuid quest_guid;
    uint64_t created_ticks = 0;  // event_ticks of the quest's start
    uint64_t seed = 0;
};

/// One player's reward storage in one run (retail's RewardStorageComponent; M3 SPEC 0.2, 5.4): each reward stage puts
/// its stacks in the next slots, a take empties its slot, nothing fills a slot again but a take put back.
struct EventRewardStore {
    std::string last_key;         // latest connection key for this owner (for sink_.reward_unclaimed)
    std::string granted_key;      // connection key that first received this store's grant (for relog diagnostics)
    bool character_owned = false; // true when keyed in EventRun::reward_stores by character id
    std::vector<std::optional<EventRewardStack>> slots;
    std::vector<EventPlayerReward> given;  // each reward stage's copy, in order
    /// The quest instances (index in the run) given: each once, whichever of its ContainerRewards comes first. A quest
    /// is rolled once and its stacks' GUIDs are the quest's, the player's and the index's, so a second ContainerReward
    /// of the same instance (the three legacy quests that have two, both bCompletesQuest; reachable by a GM jump) would
    /// give the same stacks again under the same GUIDs, and the XP twice (integration review F3).
    std::set<size_t> quests;
    void add(const EventPlayerReward& reward);
    size_t held() const;  // stacks still in it
    std::vector<EventRewardStack> stacks() const;  // those, slot order
    /// The slot holding the stack of this GUID (EventRewardStack::guid_hex), if it is still there.
    std::optional<size_t> slot_of(std::string_view guid_hex) const;
    /// Takes slot `slot`'s stack out: nothing when the slot is empty or past the end.
    std::optional<EventRewardStack> take(size_t slot);
    /// A take the backpack could not hold goes back where it was. False when that slot holds a stack again.
    bool put_back(size_t slot, const EventRewardStack& stack);
};

/// field 2's FRewardInstance (M3 SPEC 5.1): the stacks (GUID, item, quantity, quality, creation), node XP, the
/// Adventuring XP under the leveling ids, the tables under the reward-table TypeId. `definitions`: each item's
/// created durability (glint's is 0, as retail's).
struct EventRewardWireIds {
    uint64_t adventuring = 0x62d14d5b567aULL, leveling_type = 0x52923a2d78d37dafULL;  // pkt191, pkt471
    uint64_t reward_table_type = 0x244c80ffdffaf093ULL;                               // pkt191, pkt471
};
protocol::emit::RewardInstanceWire reward_wire(const EventPlayerReward& reward,
                                               const items::ItemDefinitionCatalog* definitions = nullptr,
                                               const EventRewardWireIds& ids = {});

}  // namespace aoc::dynamic_events
