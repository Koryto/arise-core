#pragma once
// What the drop log is told (docs/drop-log.md): one DropRoll for every time something in the world created items for a character --
// a kill, a gathered plant, a crafted piece, a quest reward, a vendor's sale. Plain values, no database, no design data: the game
// thread builds one, stamps the time and hands it over, and everything that needs the item catalog (a stack's rarity, an item's
// name) happens later, on the writer's thread (net/drop_log.h).
//
// A roll is one row of item.drop_rolls and each of its stacks one row of item.drop_items (migration 127). A stack here is what the
// source created as one entry -- a creature's loot merged by item and quality (items::roll_creature_loot), a recipe output, a
// node's rolled item -- before the bags split it at the item's stack limit.
#include "storage/postgres/item_reason.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace aoc::items {
struct RolledItem;
struct ItemInstance;
}  // namespace aoc::items
namespace aoc::world {
struct RolledItem;
struct StoryRewardItem;
}  // namespace aoc::world

namespace aoc::drop_log {

/// What created the items. The name is the `kind` column of item.drop_rolls and drop_items, which migration 127 limits to a-z and
/// '_' (at most 24): `kind_name` is the only spelling.
enum class Kind : uint8_t {
    Creature,         // a kill's roll (mob_loot.inl drop_mob_loot): the corpse's contents
    PartyQuestLoot,   // a party member's share of the quest items a creature's tables drop
    CorpseTake,       // a stack leaving a corpse for a character's bags (the roll above, seen again from the bags)
    QuestDrop,        // a quest's item drop rolled at a kill, an object, a gather (story_quests.inl)
    Quest,            // a quest step's or completion's reward
    QuestAction,      // a dialogue action's reward, paid ahead of the completion
    QuestObject,      // a quest object that gives something
    Destiny,          // a destiny task or milestone reward
    Commission,       // a commission's reward
    Gather,           // foliage, a resource node, a freehold plant
    Hunt,             // a carcass harvested
    Fish,             // a fishing cast
    PileTake,         // an item taken from a loot pile
    SportFish,        // a sport-fishing catch
    Craft,            // a starting place's craft, and its crate pack
    StationCraft,     // a plot station's craft
    StationProcess,   // a plot station's processing
    Process,          // a starting place's processing job claimed
    Box,              // a loot box opened
    RewardChoice,     // a reward the player chose from a list
    ItemUse,          // an item whose use gives items
    Pickup,           // an item picked up from the ground
    Giver,            // a custom item copy: an item giver's claim or !givecustom
    Vendor,           // a vendor's sale
    Outpost,          // an outpost's trade
    Gm,               // a game master's grant (!giveitem, !givecrate, !givecert and their kin; the dev API's give_item)
    Deconstruct,      // a deconstruction's yield
    Harbour,          // a harbour's crate pack
    Caravan,          // the deploy item a caravan master hands over
};

/// The kind as the `kind` column spells it ("party_quest_loot").
const char* kind_name(Kind kind);

/// The item ledger's reason (storage/postgres/item_reason.h) for the items a roll of this kind put in a bag: the same name, Gm as gm_give. The creature's roll
/// is no arrival in a bag (its stacks reach one as CorpseTake), so it has none: asking for it is a mistake and throws std::invalid_argument.
aoc::storage::pg::ItemReason arrival_reason(Kind kind);

/// Every kind, for the test that checks them all against the column's check constraint.
const std::vector<Kind>& all_kinds();

/// Whether the kind is a *take*: the items already appeared elsewhere (a corpse's roll, a harvest's overflow pile) and the roll only moves them
/// into a character's bags. Counting origins and takes together counts an item twice, so the dashboard's totals leave the takes out
/// (docs/drop-log.md "Origins and takes"); deploy/metrics/grafana/dashboards/drops.json names the same two kinds and test_drop_log_queue holds them together.
inline bool is_take(Kind kind) { return kind == Kind::CorpseTake || kind == Kind::PileTake; }

/// Where a reward came from, for the places that hand a reward over item by item and so know only afterwards what landed (give_story_reward):
/// they are given this and tell the drop log what was given.
struct DropSource {
    Kind kind = Kind::Gm;
    std::string id;     // DropRoll::source_id
    std::string name;   // DropRoll::source_name
};

/// One stack. `rarity` is filled by the writer's thread from the item catalog (-1 where the item is not in it).
struct DropItem {
    uint64_t item_id = 0;
    uint32_t quantity = 0;
    uint32_t quality = 0;
    int8_t rarity = -1;
};

/// One roll, as the game thread saw it.
struct DropRoll {
    std::chrono::system_clock::time_point at{};
    Kind kind = Kind::Gm;
    std::string source_id;          // what the roll was for, by a stable name: a creature's class, a node's record, a recipe, a vendor
    std::string source_name;        // how the player saw it; empty where there is none
    std::string character_id;       // who got it; "gm" or "world" where no character did
    int64_t zone_id = 0;            // the zone of influence the source stood in; 0 for none
    std::optional<int32_t> creature_level;
    std::optional<int32_t> looter_level;
    std::optional<int64_t> signature;   // roll_signature (data/expected_drops.h), set on a creature's kill
    std::vector<DropItem> items;        // empty for a roll that gave nothing
};

/// One row of item.drop_expected: what a signature's tables promise for one item.
struct DropExpected {
    int64_t signature = 0;
    uint64_t item_id = 0;
    double per_roll = 0;            // stacks of the item per roll, a mean over `samples` rolls
    uint32_t samples = 0;
    std::string source_id;
    int32_t creature_level = 0;
    int32_t looter_level = 0;
};

/// The longest source id, source name and character id item.drop_rolls takes (migration 127's check constraints). They count characters; `clamp_text`
/// counts bytes, which is never more.
inline constexpr size_t kMaxSourceId = 200, kMaxSourceName = 200, kMaxCharacterId = 64;

/// Makes `text` something the database takes: NUL bytes (which jsonb refuses) removed, and cut to at most `most` bytes on a UTF-8 character boundary.
void clamp_text(std::string& text, size_t most);

/// Makes a roll something item.note_drops takes whole, because one row it refuses costs the batch it is in: an empty source or character becomes
/// "unknown", the texts are clamped (`clamp_text`), a stack of none is dropped (the braced call sites bypass `items_of`'s filter), a quality is held
/// to the database's integer and a level to its smallint. Done on the game thread's push, so a bad row is mended where it is made.
void sanitise(DropRoll& roll);

/// The stacks of the places that create items, as DropItems. A zero quantity is no stack and is left out.
std::vector<DropItem> items_of(const std::vector<items::RolledItem>& rolled);
std::vector<DropItem> items_of(const std::vector<world::RolledItem>& rolled);
std::vector<DropItem> items_of(const std::vector<world::StoryRewardItem>& rewarded);
std::vector<DropItem> items_of(const std::vector<items::ItemInstance>& instances);
std::vector<DropItem> items_of(const items::ItemInstance& instance);
/// (item, quantity, quality) as a claim into a warehouse reports what it placed.
std::vector<DropItem> items_of(const std::vector<std::tuple<uint64_t, uint32_t, uint32_t>>& placed);

}  // namespace aoc::drop_log
