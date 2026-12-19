#include "features/drop_log/data/drop_event.h"

#include "items/inventory.h"
#include "items/loot_tables.h"
#include "world/gathering/gathering.h"
#include "world/story_quest_state.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>


namespace aoc::drop_log {

const std::vector<Kind>& all_kinds() {
    static const std::vector<Kind> kinds{
        Kind::Creature, Kind::PartyQuestLoot, Kind::CorpseTake, Kind::QuestDrop, Kind::Quest, Kind::QuestAction, Kind::QuestObject,
        Kind::Destiny, Kind::Commission, Kind::Gather, Kind::Hunt, Kind::Fish, Kind::PileTake, Kind::SportFish, Kind::Craft,
        Kind::StationCraft, Kind::StationProcess, Kind::Process, Kind::Box, Kind::RewardChoice, Kind::ItemUse, Kind::Pickup,
        Kind::Giver, Kind::Vendor, Kind::Outpost, Kind::Gm, Kind::Deconstruct, Kind::Harbour, Kind::Caravan};
    return kinds;
}

const char* kind_name(Kind kind) {
    switch (kind) {
        case Kind::Creature: return "creature";
        case Kind::PartyQuestLoot: return "party_quest_loot";
        case Kind::CorpseTake: return "corpse_take";
        case Kind::QuestDrop: return "quest_drop";
        case Kind::Quest: return "quest";
        case Kind::QuestAction: return "quest_action";
        case Kind::QuestObject: return "quest_object";
        case Kind::Destiny: return "destiny";
        case Kind::Commission: return "commission";
        case Kind::Gather: return "gather";
        case Kind::Hunt: return "hunt";
        case Kind::Fish: return "fish";
        case Kind::PileTake: return "pile_take";
        case Kind::SportFish: return "sport_fish";
        case Kind::Craft: return "craft";
        case Kind::StationCraft: return "station_craft";
        case Kind::StationProcess: return "station_process";
        case Kind::Process: return "process";
        case Kind::Box: return "box";
        case Kind::RewardChoice: return "reward_choice";
        case Kind::ItemUse: return "item_use";
        case Kind::Pickup: return "pickup";
        case Kind::Giver: return "giver";
        case Kind::Vendor: return "vendor";
        case Kind::Outpost: return "outpost";
        case Kind::Gm: return "gm";
        case Kind::Deconstruct: return "deconstruct";
        case Kind::Harbour: return "harbour";
        case Kind::Caravan: return "caravan";
    }
    return "unknown";
}

aoc::storage::pg::ItemReason arrival_reason(Kind kind) {
    using aoc::storage::pg::ItemReason;
    switch (kind) {
        case Kind::Creature: break;
        case Kind::PartyQuestLoot: return ItemReason::PartyQuestLoot;
        case Kind::CorpseTake: return ItemReason::CorpseTake;
        case Kind::QuestDrop: return ItemReason::QuestDrop;
        case Kind::Quest: return ItemReason::Quest;
        case Kind::QuestAction: return ItemReason::QuestAction;
        case Kind::QuestObject: return ItemReason::QuestObject;
        case Kind::Destiny: return ItemReason::Destiny;
        case Kind::Commission: return ItemReason::Commission;
        case Kind::Gather: return ItemReason::Gather;
        case Kind::Hunt: return ItemReason::Hunt;
        case Kind::Fish: return ItemReason::Fish;
        case Kind::PileTake: return ItemReason::PileTake;
        case Kind::SportFish: return ItemReason::SportFish;
        case Kind::Craft: return ItemReason::Craft;
        case Kind::StationCraft: return ItemReason::StationCraft;
        case Kind::StationProcess: return ItemReason::StationProcess;
        case Kind::Process: return ItemReason::Process;
        case Kind::Box: return ItemReason::Box;
        case Kind::RewardChoice: return ItemReason::RewardChoice;
        case Kind::ItemUse: return ItemReason::ItemUse;
        case Kind::Pickup: return ItemReason::Pickup;
        case Kind::Giver: return ItemReason::Giver;
        case Kind::Vendor: return ItemReason::Vendor;
        case Kind::Outpost: return ItemReason::Outpost;
        case Kind::Gm: return ItemReason::GmGive;
        case Kind::Deconstruct: return ItemReason::Deconstruct;
        case Kind::Harbour: return ItemReason::Harbour;
        case Kind::Caravan: return ItemReason::Caravan;
    }
    throw std::invalid_argument(std::string("the drop log kind ") + kind_name(kind) + " is no arrival in a bag");
}

void clamp_text(std::string& text, size_t most) {
    text.erase(std::remove(text.begin(), text.end(), '\0'), text.end());
    if (text.size() <= most) return;
    // Back off while the byte at the cut is a continuation byte (10xxxxxx): the cut then falls between two characters.
    size_t cut = most;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
    text.resize(cut);
}

void sanitise(DropRoll& roll) {
    clamp_text(roll.source_id, kMaxSourceId);
    if (roll.source_id.empty()) roll.source_id = "unknown";
    clamp_text(roll.source_name, kMaxSourceName);
    clamp_text(roll.character_id, kMaxCharacterId);
    if (roll.character_id.empty()) roll.character_id = "unknown";
    const auto small = [](std::optional<int32_t>& level) {
        if (level) level = std::clamp<int32_t>(*level, INT16_MIN, INT16_MAX);
    };
    small(roll.creature_level);
    small(roll.looter_level);
    roll.items.erase(std::remove_if(roll.items.begin(), roll.items.end(), [](const DropItem& item) { return item.quantity == 0; }), roll.items.end());
    for (auto& item : roll.items) item.quality = std::min<uint32_t>(item.quality, INT32_MAX);
}

namespace {
void add(std::vector<DropItem>& out, uint64_t item, uint32_t quantity, uint32_t quality) {
    if (quantity) out.push_back({item, quantity, quality, -1});
}
}  // namespace

std::vector<DropItem> items_of(const std::vector<items::RolledItem>& rolled) {
    std::vector<DropItem> out;
    out.reserve(rolled.size());
    for (const auto& item : rolled) add(out, item.item_id, item.quantity, item.quality);
    return out;
}

std::vector<DropItem> items_of(const std::vector<world::RolledItem>& rolled) {
    std::vector<DropItem> out;
    out.reserve(rolled.size());
    for (const auto& item : rolled) add(out, item.item_id, item.quantity, item.quality);
    return out;
}

std::vector<DropItem> items_of(const std::vector<world::StoryRewardItem>& rewarded) {
    std::vector<DropItem> out;
    out.reserve(rewarded.size());
    for (const auto& item : rewarded) add(out, item.item, item.quantity, item.quality);
    return out;
}

std::vector<DropItem> items_of(const std::vector<items::ItemInstance>& instances) {
    std::vector<DropItem> out;
    out.reserve(instances.size());
    for (const auto& instance : instances) add(out, instance.variant.item_id, instance.quantity, instance.creation ? instance.creation->quality : 0);
    return out;
}

std::vector<DropItem> items_of(const items::ItemInstance& instance) {
    return items_of(std::vector<items::ItemInstance>{instance});
}

std::vector<DropItem> items_of(const std::vector<std::tuple<uint64_t, uint32_t, uint32_t>>& placed) {
    std::vector<DropItem> out;
    out.reserve(placed.size());
    for (const auto& [item, quantity, quality] : placed) add(out, item, quantity, quality);
    return out;
}

}  // namespace aoc::drop_log
