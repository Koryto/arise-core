#pragma once
// Which of a creature's loot tables a party member's open Collect objectives want (#452, docs/mob-drops.md
// "Party quest loot"). Our rule, not retail's: the party's quest credit is not captured (docs/starter-quests.md "The
// party is not modelled"), and the corpse's loot is rolled once, for the loot owner alone. A member who is not the
// owner would otherwise never see an item the creature's own table drops for a Collect objective (Ode to Lenya's
// Crude Ring, CSQ_RWD_Lionhold_ZombieMoorling_Ring).
#include "items/loot_tables.h"

#include <cstdint>
#include <functional>
#include <set>
#include <vector>

namespace aoc::world {

namespace party_quest_loot_detail {
/// Every item `table` can grant, its sub-tables' included. `seen` guards a table that names itself.
inline void collect_items(const items::RewardTableCatalog& catalog, uint64_t table, std::set<uint64_t>& seen,
                          std::set<uint64_t>& out) {
    if (!table || !seen.insert(table).second) return;
    const auto* record = catalog.find(table);
    if (!record) return;
    for (const auto& container : record->containers)
        for (const auto& reward : container.rewards)
            for (const auto& item : reward.items)
                if (item.item_id) out.insert(item.item_id);
    for (const auto sub : record->subtables) collect_items(catalog, sub, seen, out);
}
}  // namespace party_quest_loot_detail

/// The tables among `tables` (a creature's, in order) that grant at least one item and nothing but items `wanted`
/// answers true for. A table with a non-quest item among its entries is left out whole: it is the loot owner's to
/// roll, and a member's share is quest items only. Currency or experience entries do not count against a table;
/// the caller keeps only the rolled items.
inline std::vector<uint64_t> party_quest_loot_tables(const items::RewardTableCatalog& catalog,
                                                     const std::vector<uint64_t>& tables,
                                                     const std::function<bool(uint64_t)>& wanted) {
    std::vector<uint64_t> out;
    for (const auto table : tables) {
        std::set<uint64_t> seen, granted;
        party_quest_loot_detail::collect_items(catalog, table, seen, granted);
        if (granted.empty()) continue;
        bool all = true;
        for (const auto item : granted) all = all && wanted(item);
        if (all) out.push_back(table);
    }
    return out;
}

}  // namespace aoc::world
