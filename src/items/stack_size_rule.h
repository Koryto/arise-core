#pragma once
#include "items/item_definition_catalog.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::items {
// How large a stack of an item may grow (docs/resource-bag-wire.md):
// FItemRecordBase.MaxStackSize, and for items with
// bMaxStackSizeAffectedByStats the character's Artisan_*_MaxStack stats,
// each of which applies to items carrying the gameplay tag the game stat
// profile maps it to (Artisan_Gathering_Add_MaxStack -> Artisanship.Gathering,
// Artisan_Gathering_Herbalism_Add_MaxStack -> Artisanship.Gathering.Herbalism,
// ...). Add stats add to the base, Mult stats multiply it:
// limit = floor(base * (1 + sum(mult)) + sum(add)).
struct StackStat { uint64_t stat_id; std::string tag; bool multiply; };
const std::vector<StackStat>& stack_stats();
// Gameplay tag hierarchy: "A.B.C" matches "A.B.C" and its parents "A.B", "A".
inline bool tag_matches(std::string_view item_tag, std::string_view stat_tag) {
    return item_tag==stat_tag || (item_tag.size()>stat_tag.size() && item_tag.substr(0,stat_tag.size())==stat_tag && item_tag[stat_tag.size()]=='.');
}
// A stat the character currently has, from any source (worn items, profession).
struct StatValue { uint64_t stat_id; double value; };
// Item stat blocks mix stats of the item itself with stats the wearer gains.
// MaxDurability belongs to the item; everything else recorded so far
// (mitigation ratings, MaxStack bonuses) is a character stat.
constexpr uint64_t kMaxDurabilityStat = 0x5429e45906750000ULL;
inline bool is_character_stat(uint64_t stat_id) { return stat_id!=kMaxDurabilityStat; }
// Stat definitions that set bReplicatesBaseAndEquipmentBuckets (docs/stat-system.md
// "Flagged stats") are 24-byte items in the stat array, with their base and
// equipment buckets beside the value; a plain 16-byte item for one corrupts the
// whole array. The four of them, all Artisan_Gathering_Fishing_Sport_*, read
// from design/stat-definitions.json: "stat_id" at lines 3940 Hook_Rate, 3967
// Keep_Lure, 3994 Power, 4021 Rare_Fish_Chance, each with
// "replicates_base_and_equipment_buckets": true 24 lines below (3964, 3991,
// 4018, 4045). test_stack_size_rule compares this list with the design data,
// so a fifth flagged stat there fails it.
constexpr uint64_t kFishingSportHookRateStat = 0x5429e8c0390d0001ULL;
constexpr uint64_t kFishingSportKeepLureStat = 0x5429e8c03ac70002ULL;
constexpr uint64_t kFishingSportPowerStat = 0x5429e8c037770000ULL;
constexpr uint64_t kFishingSportRareFishChanceStat = 0x5429e8c40e4e0000ULL;
inline constexpr std::array<uint64_t, 4> kBaseAndEquipmentStats{
    kFishingSportHookRateStat, kFishingSportKeepLureStat, kFishingSportPowerStat, kFishingSportRareFishChanceStat};
inline bool replicates_base_and_equipment(uint64_t stat_id) {
    return std::find(kBaseAndEquipmentStats.begin(), kBaseAndEquipmentStats.end(), stat_id) != kBaseAndEquipmentStats.end();
}
// One FStorageMaxStackSizeModifier: the tag it applies to, Add (false) or
// Mult (true), and the value as the client reads it (a Mult value is the
// factor itself, 1.5 for +50%).
struct StackModifier {
    std::string tag; bool multiply=false; float value=0;
    bool operator==(const StackModifier&) const=default;
};
// The modifiers a character's stats produce, one per tag and action in the
// order of stack_stats(): Add values summed, Mult as 1 + the summed stats.
// Stats that are zero produce nothing.
std::vector<StackModifier> stack_modifiers(const std::vector<StatValue>& stats);
// The limit as the client computes it from the modifiers (see above).
uint32_t stack_limit(const ItemDefinition& item, const std::vector<StackModifier>& modifiers);
uint32_t stack_limit(const ItemDefinition& item, const std::vector<StatValue>& stats);
}
