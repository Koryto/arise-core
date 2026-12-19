// Holds the bodies moved out of stack_size_rule.h.
// The header's own file comment explains the thing.
#include "items/stack_size_rule.h"

#include <algorithm>

namespace aoc::items {

const std::vector<StackStat>& stack_stats() {
    static const std::vector<StackStat> stats{
        {0x5429e48af6420000ULL, "Artisanship.Gathering", false},
        {0x5429e48c949c0001ULL, "Artisanship.Gathering", true},
        {0x5429e50c754601caULL, "Artisanship.Gathering.Herbalism", false},
        {0x5429e50c778701ceULL, "Artisanship.Gathering.Herbalism", true},
        {0x5429e50c754701cbULL, "Artisanship.Gathering.Mining", false},
        {0x5429e50c778801d0ULL, "Artisanship.Gathering.Mining", true},
        {0x5429e50c754801ccULL, "Artisanship.Gathering.Fishing", false},
        {0x5429e50c778901d1ULL, "Artisanship.Gathering.Fishing", true},
        {0x5429e50c754801cdULL, "Artisanship.Gathering.Hunting", false},
        {0x5429e50c778801cfULL, "Artisanship.Gathering.Hunting", true},
        {0x5429e48af6da0001ULL, "Artisanship.Gathering.Lumberjacking", false},
        {0x5429e48c948b0000ULL, "Artisanship.Gathering.Lumberjacking", true},
        {0x5429e6ccc46a0000ULL, "Artisanship.Processing", false},
        {0x5429e6ccc46d0001ULL, "Artisanship.Processing", true},
    };
    return stats;
}

std::vector<StackModifier> stack_modifiers(const std::vector<StatValue>& stats) {
    std::vector<StackModifier> modifiers;
    for(const auto& rule:stack_stats()) {
        double sum=0;
        for(const auto& stat:stats) if(stat.stat_id==rule.stat_id) sum+=stat.value;
        if(sum==0) continue;
        auto existing=std::find_if(modifiers.begin(),modifiers.end(),[&](const StackModifier& m){ return m.tag==rule.tag && m.multiply==rule.multiply; });
        if(existing==modifiers.end()) modifiers.push_back({rule.tag,rule.multiply,static_cast<float>(rule.multiply?1.0+sum:sum)});
        else existing->value+=static_cast<float>(sum);
    }
    return modifiers;
}

uint32_t stack_limit(const ItemDefinition& item, const std::vector<StackModifier>& modifiers) {
    if(!item.max_stack_size_affected_by_stats || modifiers.empty()) return item.max_stack_size;
    const auto base=static_cast<int32_t>(item.max_stack_size);
    int32_t bonus=0;
    for(const auto& modifier:modifiers) {
        bool applies=false;
        for(const auto& tag:item.item_type_tags) if(tag_matches(tag,modifier.tag)) applies=true;
        if(!applies) continue;
        const float step=modifier.multiply ? static_cast<float>(base)*modifier.value-static_cast<float>(base)+static_cast<float>(bonus)
                                           : static_cast<float>(bonus)+modifier.value;
        bonus=static_cast<int32_t>(step);
    }
    const int32_t limit=base+bonus;
    return limit<1 ? 1u : static_cast<uint32_t>(limit);
}

uint32_t stack_limit(const ItemDefinition& item, const std::vector<StatValue>& stats) {
    return stack_limit(item, stack_modifiers(stats));
}

}  // namespace aoc::items
