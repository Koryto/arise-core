#pragma once
// What a crate broken open with a crowbar holds (docs/trading.md, "Breaking a crate open with a crowbar"). Header-only.
//
// design/crate-loot.json (design generator, from CacheDB t161 and t255): each crate item's
// CargoLootTableId (FItemRecordBase +0xA10, client type layout) and the tables
// those name, Stolen_Commodity_T1..T5 -- one All container of Resource_PlayerCommodity_Stolen x8 / 40 / 77 / 115 / 152 --
// in items::RewardTableCatalog's schema, so items::LootRoller rolls them as it rolls every other table.
//
// The crowbar's share: the roll times the worn crowbar's Crowbar_CrateLootPercent, rounded down. Retail broke a Market T1
// crate (Stolen_Commodity_T1, 8) open into Stolen Commodity x2 in both captures (Lance pkt834, CoA pkt852), and 8 x 0.25,
// the Novice Crowbar's percent, is the one product of a table and a crowbar that gives 2. INFERRED: that both crates were
// Market T1 and the crowbars Novice (the captures name neither), and the rounding (no capture has a fraction).
#include "items/item_definition_catalog.h"
#include "items/loot_tables.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::commodity_crates {

/// Crowbar_CrateLootPercent (design/stat-definitions.json:19827, a float shown as a percentage): 0.25 on Gear_Crowbar_T1
/// (design/item-definitions.json:497726), 0.5 on T2 and 0.75 on T3, flat across the rarities.
inline constexpr uint64_t kCrowbarCrateLootPercent = 0x5429e578c6210004ULL;

/// A crowbar's share of `quantity`: `quantity x percent`, rounded down (INFERRED, the header says why). A percent that is
/// not above 0 takes nothing.
inline uint32_t crowbar_share(uint32_t quantity, double percent) {
    if (!(percent > 0)) return 0;
    // The epsilon keeps 0.1-style percents from losing a unit to the double's representation.
    const double share = std::floor(static_cast<double>(quantity) * percent + 1e-9);
    return share >= static_cast<double>(std::numeric_limits<uint32_t>::max()) ? std::numeric_limits<uint32_t>::max()
                                                                                 : static_cast<uint32_t>(share);
}

class CrateLootCatalog {
public:
    static CrateLootCatalog from_json(const nlohmann::json& document) {
        CrateLootCatalog catalog;
        catalog.tables_ = items::RewardTableCatalog::from_json(document);
        for (const auto& [item, row] : document.at("crates").items())
            catalog.crates_[std::stoull(item, nullptr, 16)] = std::stoull(row.at("table").get<std::string>(), nullptr, 16);
        return catalog;
    }

    /// The CargoLootTableId of `crate_item`; nothing for an item that names none.
    std::optional<uint64_t> table_of(uint64_t crate_item) const {
        const auto it = crates_.find(crate_item);
        if (it == crates_.end()) return std::nullopt;
        return it->second;
    }
    const items::RewardTableCatalog& tables() const { return tables_; }
    size_t crate_count() const { return crates_.size(); }

    /// What breaking `crate_item` open with a crowbar of `percent` leaves in the crate: its table rolled
    /// (`definitions` for an item's DefaultQuality, as every roll here), each stack cut to the crowbar's share
    /// (`crowbar_share`), a stack that comes to nothing left out. Empty for a crate with no table.
    std::vector<items::RolledItem> loot(uint64_t crate_item, double percent, const items::ItemDefinitionCatalog* definitions,
                                        std::mt19937_64& dice) const {
        std::vector<items::RolledItem> out;
        const auto table = table_of(crate_item);
        if (!table) return out;
        items::LootRoller roller(tables_, definitions, dice);
        for (auto item : roller.roll(*table).items) {
            item.quantity = crowbar_share(item.quantity, percent);
            if (item.quantity) out.push_back(item);
        }
        return out;
    }

private:
    items::RewardTableCatalog tables_;
    std::map<uint64_t, uint64_t> crates_;
};

}  // namespace aoc::commodity_crates
