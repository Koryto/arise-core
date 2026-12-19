#pragma once
// What a creature's death drops (docs/mob-drops.md; design/creature-loot.json,
// written by design generator).
//
// Every creature rolls its own tables, never a generic one. Where they come
// from is the client's own ANPCCharacter::ApplyPopulationRecordData
// (protocol-ref): the Blueprint class default `Rewards` (a Slate Wolf's
// Base_Kill_Reward_XP+Glint, Wolf_Base and BaseLoot_Ranged), then -- unless
// the creature carries quest.interactable.prop -- its population instance's
// LootTablesIds and then its population asset's, appended with duplicates
// kept. And when it spawns (ANPCCharacter protocol-ref, from
// UPopulationServiceHandler::SpawnAssets), the one zone of influence its
// spawn point is painted in on the client's area map, and the point of
// interest if one is painted there, add their reward tables whose inclusion
// expression holds for it: the enchanting runes, the Lawless trophy, the
// treasure maps, Carphin Tower's gear (design/creature-zones.json,
// `CreatureZoneMap`). Where it dies does not matter.
//
// The tables are the same t255 records a loot box rolls (items/loot_tables.h)
// and roll by the same rules; what they ask of the world is a creature's:
// `GetCharacterLevel(GetOwner())` is the creature's level, `DoesNPCContainTag`
// its gameplay tags, `GetNodeBiome` the biome of where it stood,
// `GetPlayerLootMaxLevel` the level of the player it drops for -- nearly
// every chance falls off to nothing ten levels apart (Loot_Falloff) -- and
// `EvalFormula`/`EvalCurve` the stat design data (MobLootContext).
//
// Glint is a tiered currency (Certificate_Glint_CurrencyTier): the tables roll
// Dull Glint units and the corpse pays them out coin-style, ten of a tier
// making one of the next, highest tier first and each at its own default
// quality -- 71 is 7 Dim Glint and 1 Dull Glint (`split_glint`). No table
// grants currency: a creature drops no copper.
#include "items/biome.h"
#include "items/item_definition_catalog.h"
#include "items/items_tuning.h"
#include "items/loot_objective_state.h"
#include "items/loot_tables.h"
#include "items/stat_design_loot_context.h"
#include "stats/stat_design_data.h"
#include "stats/stat_expression.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <fmt/format.h>
#include <nlohmann/json.hpp>

namespace aoc::items {

// biome_value (items/biome.h): EBiomeType, what GetNodeBiome answers and
// `EBiomeType::Riverlands` reads as -- shared with the gathering roll.

/// A gameplay tag query, the way `DoesNPCContainTag` asks it: a tag matches
/// itself and its children ("character.humanoid" is in
/// "character.humanoid.goblin"), case-blind -- the data spells
/// "npc.stature.rareSpawn" where the Blueprints carry lower case.
inline bool gameplay_tag_matches(std::string_view carried, std::string_view asked) {
    if (asked.empty() || carried.size() < asked.size()) return false;
    for (size_t i = 0; i < asked.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(carried[i])) != std::tolower(static_cast<unsigned char>(asked[i])))
            return false;
    return carried.size() == asked.size() || carried[asked.size()] == '.';
}

struct CreatureClassLoot {
    std::vector<uint64_t> rewards;          // the Blueprint's own Rewards, inherited
    std::vector<std::string> tags;          // its GameplayTags, inherited
    bool population_loot_skipped = false;   // quest.interactable.prop: no population lists
};

/// A zone of influence (t363 FZOIRecord: a node, a starting area, a harbor,
/// the Lawless ocean) or a point of interest (t226 FPOIRecord: Carphin Tower,
/// Citadel Steel Bloom, Befallen Forge) whose creatures roll more.
struct ZoneLoot {
    uint64_t id = 0;
    std::string name;
    std::optional<uint8_t> biome;           // a ZOI's Biome (EBiomeType); a POI has none
    struct Reward {
        std::string inclusion;              // InclusionExpression, evaluated for the creature
        uint64_t table = 0;
        std::string table_name;
    };
    std::vector<Reward> rewards;            // ZOIRewardTables (+0x198) or POIRewardTables (+0x138)
};

/// One of the client's area maps (design/creature-zones.json, written by
/// design generator from Verra_World_Master_ZOIs and
/// _POIs): which record a point is painted in, or none. Retail's lookup
/// (UAreaMap protocol-ref) takes the 512 cm cell of each coordinate, the
/// 64-cell chunk it is in and the chunk's palette byte for the cell; the
/// export keeps the same cells as full-height columns under each chunk's
/// 64 rows, voxel for voxel.
class CreatureZoneMap {
public:
    static CreatureZoneMap from_json(const nlohmann::json& map, double cell_cm, int32_t chunk_cells) {
        CreatureZoneMap out;
        out.cell_cm_ = cell_cm;
        out.edge_ = chunk_cells;
        if (cell_cm <= 0 || chunk_cells <= 0) throw std::invalid_argument("zone map: bad cell or chunk size");
        for (const auto& id : map.at("ids")) out.ids_.push_back(parse_id(id.get<std::string>()));
        out.z0_ = map.at("z_cells").at(0).get<int32_t>();
        out.z1_ = map.at("z_cells").at(1).get<int32_t>();
        for (const auto& runs : map.at("columns")) {
            Column column;
            int32_t height = 0;
            for (size_t k = 0; k + 1 < runs.size(); k += 2) {
                height += runs[k].get<int32_t>();
                const auto index = runs[k + 1].get<size_t>();
                if (index >= out.ids_.size()) throw std::invalid_argument("zone map: a column names no id");
                column.push_back({height, static_cast<uint8_t>(index)});
            }
            if (height != out.z1_ - out.z0_) throw std::invalid_argument("zone map: a column is not full height");
            out.columns_.push_back(std::move(column));
        }
        for (const auto& [key, value] : map.at("chunks").items()) {
            const auto comma = key.find(',');
            if (comma == std::string::npos) throw std::invalid_argument("zone map: bad chunk key " + key);
            const auto at = chunk_key(std::stoi(key.substr(0, comma)), std::stoi(key.substr(comma + 1)));
            Chunk chunk;
            if (value.is_number()) {
                chunk.column = value.get<uint32_t>();
                if (chunk.column >= out.columns_.size()) throw std::invalid_argument("zone map: chunk " + key);
            } else {
                // 64 rows along x, each [count, column, ...] or a lone 0 for
                // the row before; kept as where each row starts.
                chunk.column = kRows;
                size_t k = 0;
                for (int32_t row = 0; row < out.edge_; ++row) {
                    if (k >= value.size()) throw std::invalid_argument("zone map: chunk " + key + " is short");
                    if (value[k].get<int32_t>() == 0) {
                        if (!row) throw std::invalid_argument("zone map: chunk " + key + " repeats no row");
                        chunk.rows.push_back(chunk.rows.back());
                        ++k;
                        continue;
                    }
                    chunk.rows.push_back(static_cast<uint32_t>(out.runs_.size()));
                    for (int32_t x = 0; x < out.edge_; k += 2) {
                        if (k + 1 >= value.size()) throw std::invalid_argument("zone map: chunk " + key + " is short");
                        const auto count = value[k].get<int32_t>();
                        const auto column = value[k + 1].get<uint32_t>();
                        if (count <= 0 || column >= out.columns_.size())
                            throw std::invalid_argument("zone map: chunk " + key + " has a bad run");
                        x += count;
                        out.runs_.push_back({x, column});
                    }
                    if (out.runs_.back().end != out.edge_)
                        throw std::invalid_argument("zone map: chunk " + key + " has a row past its edge");
                }
                if (k != value.size()) throw std::invalid_argument("zone map: chunk " + key + " is long");
            }
            out.chunks_.emplace(at, std::move(chunk));
        }
        return out;
    }

    bool empty() const { return chunks_.empty(); }
    size_t chunk_count() const { return chunks_.size(); }
    /// The record painted at a point, 0 for none (outside every chunk, above
    /// or below them, or painted nothing).
    uint64_t at(double x, double y, double z) const {
        if (chunks_.empty()) return 0;
        const auto cell = [&](double v) { return static_cast<int64_t>(std::floor(v / cell_cm_)); };
        const int64_t cx = cell(x), cy = cell(y), cz = cell(z);
        if (cz < z0_ || cz >= z1_) return 0;
        const auto chunk_of = [&](int64_t c) { return c >= 0 ? c / edge_ : -((-c + edge_ - 1) / edge_); };
        const int64_t kx = chunk_of(cx), ky = chunk_of(cy);
        const auto it = chunks_.find(chunk_key(static_cast<int32_t>(kx), static_cast<int32_t>(ky)));
        if (it == chunks_.end()) return 0;
        uint32_t column = it->second.column;
        if (column == kRows) {
            const auto lx = static_cast<int32_t>(cx - kx * edge_), ly = static_cast<int32_t>(cy - ky * edge_);
            for (auto k = it->second.rows[static_cast<size_t>(ly)];; ++k)
                if (lx < runs_[k].end) { column = runs_[k].column; break; }
        }
        const auto height = static_cast<int32_t>(cz - z0_);
        for (const auto& run : columns_[column])
            if (height < run.end) return ids_[run.index];
        return 0;
    }

private:
    static constexpr uint32_t kRows = 0xffffffffu;
    struct Run { int32_t end; uint8_t index; };            // up a column: cells below `end` are ids_[index]
    using Column = std::vector<Run>;
    struct RowRun { int32_t end; uint32_t column; };       // along a row: x below `end` is `column`
    struct Chunk {
        uint32_t column = 0;                               // the column under all of it, or kRows
        std::vector<uint32_t> rows;                        // else where each row starts in runs_
    };
    static int64_t chunk_key(int32_t x, int32_t y) {
        return (static_cast<int64_t>(x) << 32) | static_cast<uint32_t>(y);
    }
    static uint64_t parse_id(const std::string& text) {
        if (text.size() < 3 || text.compare(0, 2, "0x") != 0) throw std::invalid_argument("Invalid design ID " + text);
        return std::stoull(text.substr(2), nullptr, 16);
    }
    double cell_cm_ = 512;
    int32_t edge_ = 64, z0_ = 0, z1_ = 0;
    std::vector<uint64_t> ids_;
    std::vector<Column> columns_;
    std::vector<RowRun> runs_;
    std::map<int64_t, Chunk> chunks_;
};

/// What a creature settled on when it spawned: the zone of influence and the
/// point of interest its spawn point is painted in, and whether it rolls
/// their tables at all.
struct CreatureZone {
    uint64_t zoi_id = 0, poi_id = 0;        // what the maps paint there; 0 none
    const ZoneLoot* zoi = nullptr;          // their records, when the export has them
    const ZoneLoot* poi = nullptr;
    /// quest.interactable.prop: retail returns before the lookup, so none of
    /// the zone's tables.
    bool quest_prop = false;
    /// What it rolls besides its own tables: the ZOI's, then the POI's.
    std::vector<const ZoneLoot*> rolled() const {
        std::vector<const ZoneLoot*> out;
        if (quest_prop) return out;
        if (zoi) out.push_back(zoi);
        if (poi) out.push_back(poi);
        return out;
    }
    std::optional<uint8_t> biome() const { return zoi ? zoi->biome : std::nullopt; }
    /// "ZOI Verra_RVR_StartingArea_RuinsOfAela, no POI", for the log.
    std::string said() const {
        const auto one = [](const char* kind, uint64_t id, const ZoneLoot* record) {
            if (!id) return fmt::format("no {}", kind);
            return record ? fmt::format("{} {}", kind, record->name) : fmt::format("{} {:#x} (no record)", kind, id);
        };
        return one("ZOI", zoi_id, zoi) + ", " + one("POI", poi_id, poi) + (quest_prop ? ", a quest prop: none rolled" : "");
    }
};

/// One tier of Certificate_Glint_CurrencyTier: T1 Dull Glint, T2 Dim Glint,
/// T3..T6, each worth `rate` of the tier below.
struct GlintTier {
    uint64_t item_id = 0;
    std::string name;
    uint32_t default_quality = 1;
    uint32_t rate = 10;
};

class CreatureLootCatalog {
public:
    static CreatureLootCatalog from_json(const nlohmann::json& document) {
        CreatureLootCatalog catalog;
        catalog.tables_ = RewardTableCatalog::from_json(document);
        for (const auto& [name, row] : document.at("classes").items()) {
            CreatureClassLoot loot;
            for (const auto& id : row.value("rewards", nlohmann::json::array())) loot.rewards.push_back(hex(id));
            for (const auto& tag : row.value("gameplay_tags", nlohmann::json::array())) loot.tags.push_back(tag);
            loot.population_loot_skipped = row.value("population_loot_skipped", false);
            catalog.classes_.emplace(name, std::move(loot));
        }
        const auto lists = [](const nlohmann::json& rows, std::map<uint64_t, std::vector<uint64_t>>& out) {
            for (const auto& [key, row] : rows.items()) {
                auto& tables = out[hex(key)];
                for (const auto& id : row.value("loot_tables", nlohmann::json::array())) tables.push_back(hex(id));
            }
        };
        lists(document.value("population_instances", nlohmann::json::object()), catalog.instances_);
        lists(document.value("population_assets", nlohmann::json::object()), catalog.assets_);
        if (catalog.tables_.find(0x5429e6ed7b150010ULL)) {
            static constexpr uint64_t kAelaGoblinSpawns[] = {
                0x5429e6b7a5e9090fULL, 0x5429e6b7aca9098bULL, 0x5429e6b7ad17098cULL, 0x5429e6ffc5870001ULL,
                0x5429e6d872f80013ULL, 0x5429e6d878e50200ULL, 0x5429e6d879580201ULL, 0x5429e6d879860202ULL,
                0x5429e6d87a790203ULL, 0x5429e6d87aa70204ULL, 0x5429e6d87ae90205ULL, 0x5429e6d87b320206ULL,
                0x5429e6d87b640207ULL, 0x5429e6d87b9a0208ULL, 0x5429e6d87bd50209ULL, 0x5429e6d87c0c020aULL,
                0x5429e6d87c3d020bULL, 0x5429e6d87e1f0210ULL, 0x5429e6d87f090220ULL, 0x5429e6d87f600224ULL,
                0x5429e6d8975a0001ULL, 0x5429e90e2b53015dULL, 0x5429e6e80ee506ceULL, 0x5429e5d73447000dULL,
                0x5429e5d7347e000fULL, 0x5429e6bf47510005ULL,
            };
            for (const uint64_t spawn : kAelaGoblinSpawns) {
                auto& tables = catalog.instances_[spawn];
                if (std::find(tables.begin(), tables.end(), 0x5429e6ed7b150010ULL) == tables.end())
                    tables.push_back(0x5429e6ed7b150010ULL);
            }
        }
        const auto zones = [](const nlohmann::json& rows, std::map<uint64_t, ZoneLoot>& out) {
            for (const auto& [name, row] : rows.items()) {
                ZoneLoot zone;
                zone.id = hex(row.at("id"));
                zone.name = name;
                if (row.contains("biome")) zone.biome = biome_value(row.at("biome").get<std::string>());
                for (const auto& reward : row.at("rewards")) {
                    if (reward.at("table").is_null()) continue;
                    zone.rewards.push_back({reward.value("inclusion", std::string{}), hex(reward.at("table")),
                                            reward.value("table_name", std::string{})});
                }
                out.emplace(zone.id, std::move(zone));
            }
        };
        zones(document.value("zois", nlohmann::json::object()), catalog.zois_);
        zones(document.value("pois", nlohmann::json::object()), catalog.pois_);
        if (document.contains("glint_tiers"))
            for (const auto& tier : document.at("glint_tiers").at("tiers"))
                catalog.glint_.push_back({hex(tier.at("item_id")), tier.value("item_name", std::string{}),
                                          tier.at("default_quality").get<uint32_t>(),
                                          tier.at("tiered_conversion_rate").get<uint32_t>()});
        const auto regions = document.value("regions", nlohmann::json::object());
        for (const auto& [name, row] : regions.items())
            if (const auto biome = biome_value(row.value("biome", std::string{}))) catalog.regions_[name] = *biome;
        return catalog;
    }

    /// design/creature-zones.json: the two area maps a spawn point is looked
    /// up in. Without them every creature is in no zone and rolls only its own.
    void read_zone_maps(const nlohmann::json& document) {
        const auto cell = document.at("cell_cm").get<double>();
        const auto edge = document.at("chunk_cells").get<int32_t>();
        zoi_map_ = CreatureZoneMap::from_json(document.at("maps").at("zoi"), cell, edge);
        poi_map_ = CreatureZoneMap::from_json(document.at("maps").at("poi"), cell, edge);
    }

    bool empty() const { return classes_.empty(); }
    size_t class_count() const { return classes_.size(); }
    size_t zoi_count() const { return zois_.size(); }
    size_t poi_count() const { return pois_.size(); }
    bool has_zone_maps() const { return !zoi_map_.empty(); }
    const RewardTableCatalog& tables() const { return tables_; }
    /// The tables the operator's design overrides patch, on the copy a kill rolls (DesignLibrary::apply_design_overrides).
    RewardTableCatalog& mutable_tables() { return tables_; }
    const std::vector<GlintTier>& glint_tiers() const { return glint_; }

    /// Reward tables this server does not roll (config/items-tuning.json `disabled_creature_loot_tables`, a
    /// deliberate deviation from retail): roll_creature_loot skips them wherever they are listed -- a class's
    /// Rewards, a population list or a zone. Returns how many of `ids` the catalog knows.
    size_t disable_tables(const std::set<uint64_t>& ids) {
        disabled_ = ids;
        return static_cast<size_t>(std::count_if(ids.begin(), ids.end(), [&](uint64_t id) { return tables_.find(id) != nullptr; }));
    }
    bool table_disabled(uint64_t id) const { return disabled_.count(id) != 0; }

    /// Reward tables this server rolls although no retail record links them (config/items-tuning.json
    /// `linked_creature_loot_tables`, a deliberate deviation from retail): each is appended to its population
    /// instance's, asset's, or Blueprint class's list, once, after the ones retail names -- what tables_for appends
    /// for that record -- and its `item_variations` are set on the table's rewards that name none. A link takes when
    /// the catalog holds the table (and target class, when `class_name` is used) and every variation found a reward to
    /// set; one that does not take is not linked. Returns how many links took.
    size_t link_tables(const std::vector<LinkedLootTable>& links) {
        size_t linked = 0;
        for (const auto& link : links) {
            if (!tables_.find(link.table_id)) continue;
            std::vector<uint64_t>* target = nullptr;
            if (!link.class_name.empty()) {
                std::string_view cls = link.class_name;
                if (const auto dot = cls.rfind('.'); dot != std::string_view::npos) cls = cls.substr(dot + 1);
                const auto it = classes_.find(std::string(cls));
                if (it == classes_.end()) continue;
                target = &it->second.rewards;
            } else if (link.population) {
                target = &(link.instance ? instances_ : assets_)[link.population];
            } else {
                continue;
            }
            bool varied = true;
            for (const auto& [item, variation] : link.item_variations)
                varied = tables_.set_item_variation(link.table_id, item, variation) && varied;
            if (!varied) continue;
            if (std::find(target->begin(), target->end(), link.table_id) == target->end())
                target->push_back(link.table_id);
            ++linked;
        }
        return linked;
    }

    /// Server-owned custom reward tables (config/items-tuning.json `custom_creature_loot_tables`, a deliberate
    /// deviation from retail): inserted into `tables_` without overwriting existing retail IDs. Returns how many
    /// tables were added.
    size_t add_custom_tables(const std::vector<CustomLootTable>& custom_tables) {
        size_t added = 0;
        for (const auto& entry : custom_tables) {
            if (!entry.table_id || entry.table_json.empty()) continue;
            try {
                if (tables_.add_table(entry.table_id, nlohmann::json::parse(entry.table_json))) ++added;
            } catch (const std::exception&) {
            }
        }
        return added;
    }

    /// Subtable link repairs (config/items-tuning.json `replaced_creature_loot_subtables`, a deliberate deviation
    /// from retail): replaces broken retail subtable pointers once custom tables have been added. Returns how many
    /// replacements took.
    size_t replace_subtables(const std::vector<ReplacedLootSubtable>& replacements) {
        size_t applied = 0;
        for (const auto& rep : replacements)
            if (tables_.replace_subtable(rep.table_id, rep.from_subtable_id, rep.to_subtable_id)) ++applied;
        return applied;
    }

    /// Appends omitted retail items onto existing reward tables (config/items-tuning.json
    /// `appended_creature_loot_items`, a deliberate deviation from retail). Idempotent. Returns how many took.
    size_t append_items(const std::vector<AppendedLootItem>& items) {
        size_t applied = 0;
        for (const auto& item : items)
            if (tables_.append_item(item.table_id, item.container_index, item.item_id, item.name, item.quantity,
                                    item.weight, item.variation))
                ++applied;
        return applied;
    }

    /// Removes stray empty reward entries from broken retail `PerElementWeightedRandom` tables whose
    /// `weights.size() < rewards.size()` (config/items-tuning.json `pruned_empty_reward_tables`). Returns how many took.
    size_t prune_empty_rewards(const std::vector<PrunedEmptyRewardTable>& pruned) {
        size_t applied = 0;
        for (const auto& entry : pruned)
            if (tables_.prune_empty_rewards(entry.table_id)) ++applied;
        return applied;
    }

    /// A Blueprint class by its name ("Wolf_C") or its path
    /// ("/Game/.../Wolf.Wolf_C").
    const CreatureClassLoot* creature(std::string_view class_name) const {
        if (const auto dot = class_name.rfind('.'); dot != std::string_view::npos) class_name = class_name.substr(dot + 1);
        const auto it = classes_.find(std::string(class_name));
        return it == classes_.end() ? nullptr : &it->second;
    }
    /// What `ApplyPopulationRecordData` leaves in Rewards: the class's own
    /// tables, then the population instance's, then the asset's -- the two
    /// population lists skipped for a quest prop. Empty for a class the
    /// export does not know.
    std::vector<uint64_t> tables_for(std::string_view class_name, uint64_t population_instance,
                                     uint64_t population_asset) const {
        std::vector<uint64_t> out;
        const auto* loot = creature(class_name);
        if (!loot) return out;
        out = loot->rewards;
        if (loot->population_loot_skipped) return out;
        for (const auto* list : {&instances_, &assets_}) {
            const auto id = list == &instances_ ? population_instance : population_asset;
            if (const auto it = list->find(id); id && it != list->end())
                out.insert(out.end(), it->second.begin(), it->second.end());
        }
        return out;
    }
    /// The zone of influence and the point of interest painted at a point:
    /// exactly one ZOI (or none, off the maps) and at most one POI -- no box
    /// test and no choice between zones. A record's Extents box is only the
    /// bounding box of its voxels; Breezewater Bay's reaches 620 m south of
    /// the harbor, over the Batyard, for one stray voxel.
    CreatureZone zone_at(double x, double y, double z) const {
        CreatureZone out;
        out.zoi_id = zoi_map_.at(x, y, z);
        out.poi_id = poi_map_.at(x, y, z);
        if (const auto it = zois_.find(out.zoi_id); out.zoi_id && it != zois_.end()) out.zoi = &it->second;
        if (const auto it = pois_.find(out.poi_id); out.poi_id && it != pois_.end()) out.poi = &it->second;
        return out;
    }
    /// What a creature of this class settles on when it spawns at the point
    /// (ANPCCharacter protocol-ref, once, from SpawnAssets): its zone, and none
    /// of the zone's tables for a quest.interactable.prop.
    CreatureZone spawn_zone(std::string_view class_name, double x, double y, double z) const {
        auto out = zone_at(x, y, z);
        if (const auto* loot = creature(class_name)) out.quest_prop = loot->population_loot_skipped;
        return out;
    }
    const ZoneLoot* zoi(uint64_t id) const {
        const auto it = zois_.find(id);
        return it == zois_.end() ? nullptr : &it->second;
    }
    const ZoneLoot* poi(uint64_t id) const {
        const auto it = pois_.find(id);
        return it == pois_.end() ? nullptr : &it->second;
    }
    /// The biome GetNodeBiome answers for a world.json region.
    std::optional<uint8_t> biome_of(std::string_view region) const {
        const auto it = regions_.find(std::string(region));
        return it == regions_.end() ? std::nullopt : std::optional<uint8_t>(it->second);
    }
    /// For a creature with no population region (a GM's spawn): the Biome of
    /// the zone of influence painted at the point, the same lookup its zone
    /// tables come from.
    std::optional<uint8_t> biome_near(double x, double y, double z) const { return zone_at(x, y, z).biome(); }
    /// Which glint tier an item is, 0 for Dull Glint; nothing for any other item.
    std::optional<size_t> glint_tier_of(uint64_t item_id) const {
        for (size_t i = 0; i < glint_.size(); ++i) if (glint_[i].item_id == item_id) return i;
        return std::nullopt;
    }

private:
    static uint64_t hex(const nlohmann::json& value) { return hex(value.get<std::string>()); }
    static uint64_t hex(const std::string& text) {
        if (text.size() < 3 || text.compare(0, 2, "0x") != 0) throw std::invalid_argument("Invalid design ID " + text);
        return std::stoull(text.substr(2), nullptr, 16);
    }
    RewardTableCatalog tables_;
    std::set<uint64_t> disabled_;
    std::map<std::string, CreatureClassLoot> classes_;
    std::map<uint64_t, std::vector<uint64_t>> instances_, assets_;
    std::map<uint64_t, ZoneLoot> zois_, pois_;
    CreatureZoneMap zoi_map_, poi_map_;
    std::vector<GlintTier> glint_;
    std::map<std::string, uint8_t> regions_;
};

/// The creature that died, as its tables see it.
struct CreatureLootSubject {
    int32_t level = 1;
    int32_t elite_rank = 0;
    std::vector<std::string> tags;
    std::optional<uint8_t> biome;           // EBiomeType of where it stood
    float max_health = 0;
    /// Its stats by id, for `GetStat(GetOwner(), ...)` -- the same sheet its
    /// health comes from (world/npc_stats.h). Unset or silent, MaxHealth is
    /// `max_health` and NPC_RewardMod its default 1.
    std::function<std::optional<float>(uint64_t)> stat;
    /// Health fraction `[0.0, 1.0]` of the character attached to this creature at death
    /// (e.g. Tumok's totem tree for `Cyclops_Tumok_WorldBoss` container #3:
    /// `GetHealthPercentage(GetAttachedCharacter()) > 0.0` -> 15x Tumok's Tree Bark).
    double attached_health_fraction = 0.0;
};
/// Whom the loot is for. Retail evaluates for the players the loot goes to:
/// GetPlayerLootMaxLevel is the highest of their levels, GetPlayerLootAvgLuck
/// their average Luck. Solo, that is the killer.
struct CreatureLooter {
    int32_t level = 1;
    float average_luck = 0;
    /// `Player_HasItem(GetPlayer(), "<item record name>")`, for the quest
    /// drops that are only for a player who has not got one yet. Unset: no.
    std::function<bool(std::string_view)> has_item;
    /// `Player_ObjectiveStateEquals(GetPlayer(), "<objective>", EObjectiveState::<state>)` (items/
    /// loot_objective_state.h), for the drops that are only for a player whose quest is at that objective. Unset: no
    /// objective is in any state.
    ObjectiveStateAsk objective_state_equals;
    /// `HasItemEquipped(GetPlayerGuid(), $#2616523457551378613:<item_guid>$)`, for relic-key drops gated on an
    /// equipped tool or item (e.g. Voidbreak Mining Pickaxe `0x5429e846f4036433` for `Golgora_Heart_Key_Relic_Roll`).
    std::function<bool(uint64_t)> has_item_equipped;
    /// `Relic_GetRelicInstancesAvailable($#2973815626812803864:<relic_guid>$)`, how many world instances of a relic
    /// are free to spawn. Unset: 1 when `has_item_equipped` is bound, 0 otherwise.
    std::function<int32_t(uint64_t)> relic_instances_available;
};

/// The expressions of a creature's tables: dice and arithmetic as any table,
/// and what the dying creature and its looter are.
class MobLootContext : public StatDesignLootContext {
public:
    static constexpr float kOwner = 0, kPlayer = 1, kAttached = 2;
    static constexpr uint64_t kMaxHealthStat = 0x631f5d125679ULL;
    static constexpr uint64_t kRewardModStat = 0x5429e56f4e09001cULL;   // NPC_RewardMod, 1 by default

    MobLootContext(std::mt19937_64& random, const stats::StatDesignData* design, CreatureLootSubject subject,
                   CreatureLooter looter)
        : StatDesignLootContext(random, design), subject_(std::move(subject)), looter_(std::move(looter)) {}

    const CreatureLootSubject& subject() const { return subject_; }
    const CreatureLooter& looter() const { return looter_; }

    float call(std::string_view function, const std::vector<stats::Argument>& arguments) override {
        if (function == "GetOwner" || function == "GetSelf" || function == "GetInstigator" ||
            function == "GetTarget" || function == "GetCreatureOwner")
            return kOwner;
        if (function == "GetAttachedCharacter") return kAttached;
        if (function == "GetPlayer" || function == "GetPlayerGuid") return kPlayer;
        if (function == "GetCharacterLevel")
            return !arguments.empty() && !arguments[0].record && !arguments[0].text && arguments[0].number == kPlayer
                       ? static_cast<float>(looter_.level) : static_cast<float>(subject_.level);
        if (function == "GetNPCLevel" || function == "GetNarrativeContentLevel") return static_cast<float>(subject_.level);
        if (function == "GetNpcEliteRank" || function == "GetNPCEliteRank") return static_cast<float>(subject_.elite_rank);
        if (function == "GetPlayerLootMaxLevel") return static_cast<float>(looter_.level);
        if (function == "GetPlayerLootAvgLuck") return looter_.average_luck;
        if (function == "DoesNPCContainTag") {
            const auto asked = text_of(arguments);
            if (!asked) throw stats::ExpressionError("DoesNPCContainTag without a tag");
            for (const auto& tag : subject_.tags) if (gameplay_tag_matches(tag, *asked)) return 1;
            return 0;
        }
        if (function == "GetNodeBiome") return static_cast<float>(subject_.biome.value_or(0));
        // A corpse: the one table that asks (Tumok's) asks whether the thing
        // attached to it still lives (`GetHealthPercentage(GetAttachedCharacter()) > 0.0`).
        if (function == "GetHealthPercentage") {
            if (!arguments.empty() && !arguments[0].record && !arguments[0].text
                && arguments[0].number == kAttached)
                return static_cast<float>(subject_.attached_health_fraction);
            return 0.0f;
        }
        if (function == "GetStat") return stat_of(arguments);
        if (function == "Player_HasItem") {
            const auto name = text_of(arguments);
            return name && looter_.has_item && looter_.has_item(*name) ? 1.0f : 0.0f;
        }
        // A quest's objective, from the looter's story quests (the CreatureLooter's callback).
        if (function == "Player_ObjectiveStateEquals")
            return player_objective_state_equals(looter_.objective_state_equals, arguments);
        if (function == "HasItemEquipped") {
            const auto item = record(arguments, 1, function).guid;
            return looter_.has_item_equipped && looter_.has_item_equipped(item) ? 1.0f : 0.0f;
        }
        if (function == "Relic_GetRelicInstancesAvailable") {
            const auto relic = record(arguments, 0, function).guid;
            if (looter_.relic_instances_available) return static_cast<float>(looter_.relic_instances_available(relic));
            return looter_.has_item_equipped ? 1.0f : 0.0f;
        }
        // Commissions are not followed for loot yet: these answer no, and the
        // quest drops gated on them go to a player who has none of them.
        if (function == "Player_HasCommission" || function == "Player_HasCompletedCommission")
            return 0;
        if (function == "EvalFormula" || function == "EvalF") return formula_of(record(arguments, 0, function));
        if (function == "EvalE" || function == "EvalEquation") return equation_of(record(arguments, 0, function));
        if (function == "EvalCurve" || function == "EvalC") {
            const auto& curve = curve_of(record(arguments, 0, function));
            if (arguments.size() < 2 || arguments[1].record || arguments[1].text)
                throw stats::ExpressionError("EvalCurve wants a number");
            return curve.evaluate(arguments[1].number);
        }
        if (function == "GetTerm") return term_of(record(arguments, 0, function));
        if (const auto value = dice_and_math(function, arguments)) return *value;
        throw stats::ExpressionError("a creature's loot cannot ask " + std::string(function));
    }
    std::optional<float> literal(std::string_view text) override {
        if (text.rfind("EBiomeType::", 0) == 0)
            if (const auto biome = biome_value(text)) return static_cast<float>(*biome);
        return std::nullopt;
    }

private:
    static std::optional<std::string> text_of(const std::vector<stats::Argument>& arguments) {
        for (auto it = arguments.rbegin(); it != arguments.rend(); ++it)
            if (it->text) return *it->text;
        return std::nullopt;
    }
    static const stats::RecordRef& record(const std::vector<stats::Argument>& arguments, size_t index,
                                          std::string_view function) {
        if (index >= arguments.size() || !arguments[index].record)
            throw stats::ExpressionError(std::string(function) + " wants a record");
        return *arguments[index].record;
    }
    float stat_of(const std::vector<stats::Argument>& arguments) {
        const stats::RecordRef* stat = nullptr;
        for (const auto& argument : arguments) if (argument.record) stat = &*argument.record;
        if (!stat) throw stats::ExpressionError("GetStat without a stat");
        if (subject_.stat)
            if (const auto value = subject_.stat(stat->guid)) return *value;
        if (stat->guid == kMaxHealthStat) return subject_.max_health;
        if (stat->guid == kRewardModStat) return 1.0f;
        return 0.0f;
    }

    CreatureLootSubject subject_;
    CreatureLooter looter_;
};

/// Glint as the corpse holds it: `units` Dull Glint paid out coin-style,
/// ten of a tier making one of the next, the highest tier first and each at
/// its own default quality -- 71 is 7 Dim Glint then 1 Dull Glint, 130 is 1
/// Certificate_T3_Glint then 3 Dim Glint. All 37 retail glint windows split
/// this way (design generator). The top
/// tier takes whatever is left above it.
inline std::vector<RolledItem> split_glint(uint64_t units, const std::vector<GlintTier>& tiers) {
    std::vector<RolledItem> out;
    if (!units || tiers.empty()) return out;
    std::vector<uint64_t> worth(tiers.size(), 1);
    for (size_t i = 1; i < tiers.size(); ++i) worth[i] = worth[i - 1] * std::max<uint32_t>(1, tiers[i].rate);
    for (size_t i = tiers.size(); i-- > 0;) {
        const uint64_t count = i + 1 == tiers.size() ? units / worth[i]
                                                     : (units / worth[i]) % std::max<uint32_t>(1, tiers[i + 1].rate);
        if (!count) continue;
        out.push_back({tiers[i].item_id, static_cast<uint32_t>(std::min<uint64_t>(count, 0xffffffffu)),
                       std::max<uint32_t>(1, tiers[i].default_quality)});
    }
    return out;
}

/// ULootComponent.CosmeticData.TopRarity, the colour of the corpse's loot:
/// CL439850 ULootComponent::UpdateCosmeticData (protocol-ref): when any gear item
/// (`definitions.is_gear`) is present, TopRarity is the best rarity among gear only
/// (ribbon colour); otherwise the best rarity among all remaining items (spark colour),
/// or 7 (EItemRarity::cCount, "nothing") when empty.
inline uint8_t top_rarity(const std::vector<RolledItem>& items, const ItemDefinitionCatalog& definitions) {
    if (items.empty()) return 7;
    uint8_t best_any = 0;
    uint8_t best_gear = 0;
    bool has_gear = false;
    for (const auto& item : items) {
        try {
            const uint8_t r = definitions.rarity(item.item_id, item.quality);
            best_any = std::max(best_any, r);
            if (definitions.is_gear(item.item_id)) {
                best_gear = has_gear ? std::max(best_gear, r) : r;
                has_gear = true;
            }
        } catch (const std::exception&) {}
    }
    return has_gear ? best_gear : best_any;
}

/// One creature's roll: what its corpse holds, in slot order.
struct CreatureLoot {
    std::vector<RolledItem> items;          // glint tiers first, then the rest in the order rolled
    uint64_t glint_units = 0;               // the rolled glint in Dull Glint
    std::vector<std::string> tables;        // what was rolled, by name, in order
    std::vector<std::string> notes;         // what the roll could not do
    bool empty() const { return items.empty(); }
};

/// Rolls a creature's own tables, then those of the zones it settled on when
/// it spawned (`CreatureZone::rolled`: its ZOI's, then its POI's) whose
/// inclusion holds for it, in that order and nothing de-duplicated -- retail
/// appends them to Rewards as they come. Retail tests the inclusion at the
/// spawn; every one in the data asks only the creature's own tags (or is
/// `true`), which are the same at its death. Glint is summed and paid out in
/// tiers (`split_glint`); everything else is merged by item and quality, in
/// the order it was rolled -- the Giant Scorpion's three Sand Runes at
/// qualities 5, 6 and 23 stay three stacks.
inline CreatureLoot roll_creature_loot(const CreatureLootCatalog& catalog, const ItemDefinitionCatalog* definitions,
                                       const std::vector<uint64_t>& tables, const std::vector<const ZoneLoot*>& zones,
                                       MobLootContext& context, const LootRoller::TableSkip& skip_table = {}) {
    CreatureLoot out;
    LootRoller roller(catalog.tables(), definitions, context, false, skip_table);
    std::vector<RolledItem> rolled;
    const auto roll = [&](uint64_t table, const std::string& name) {
        const auto result = roller.roll(table);
        out.tables.push_back(name);
        for (const auto& note : result.notes) out.notes.push_back(note);
        rolled.insert(rolled.end(), result.items.begin(), result.items.end());
    };
    for (const auto table : tables) {
        if (catalog.table_disabled(table)) continue;
        const auto* record = catalog.tables().find(table);
        if (skip_table && record && skip_table(*record)) continue;
        roll(table, record ? record->name : fmt::format("{:#x}", table));
    }
    for (const auto* zone : zones) {
        if (!zone) continue;
        for (const auto& reward : zone->rewards) {
            if (!reward.inclusion.empty()) {
                try {
                    if (stats::evaluate(reward.inclusion, context) == 0) continue;
                } catch (const std::exception& ex) {
                    out.notes.push_back(fmt::format("{}'s inclusion of {} ({}) cannot be evaluated: {}", zone->name,
                                                    reward.table_name, reward.inclusion, ex.what()));
                    continue;
                }
            }
            if (catalog.table_disabled(reward.table)) continue;
            if (skip_table) {
                if (const auto* record = catalog.tables().find(reward.table); record && skip_table(*record)) continue;
            }
            roll(reward.table, fmt::format("{} ({})", reward.table_name, zone->name));
        }
    }
    const auto& tiers = catalog.glint_tiers();
    std::vector<RolledItem> merged;
    for (const auto& item : rolled) {
        if (const auto tier = catalog.glint_tier_of(item.item_id)) {
            uint64_t worth = 1;
            for (size_t i = 1; i <= *tier; ++i) worth *= std::max<uint32_t>(1, tiers[i].rate);
            out.glint_units += worth * item.quantity;
            continue;
        }
        const auto same = std::find_if(merged.begin(), merged.end(), [&](const RolledItem& held) {
            return held.item_id == item.item_id && held.quality == item.quality;
        });
        if (same != merged.end()) same->quantity += item.quantity;
        else merged.push_back(item);
    }
    out.items = split_glint(out.glint_units, tiers);
    out.items.insert(out.items.end(), merged.begin(), merged.end());
    return out;
}

/// The operator's live loot_glint factor (features/live_rates) on a rolled corpse: its glint times `factor`, paid out in tiers
/// again. The fraction is paid with its own probability (`draw`, uniform in [0, 1)), as retail's glint quantity rounds its
/// roll, so the mean is exactly units x factor: at 0.5 a single Dull Glint drops half the time. 1 leaves the roll as it is.
inline void scale_glint(CreatureLoot& loot, const std::vector<GlintTier>& tiers, double factor, double draw) {
    if (factor == 1.0 || !loot.glint_units) return;
    const double product = static_cast<double>(loot.glint_units) * std::max(0.0, factor);
    auto units = static_cast<uint64_t>(product);
    if (draw < product - static_cast<double>(units)) ++units;
    // The tier stacks lead the items (roll_creature_loot), exactly as many as the old units split into.
    loot.items.erase(loot.items.begin(), loot.items.begin() + static_cast<std::ptrdiff_t>(split_glint(loot.glint_units, tiers).size()));
    const auto scaled = split_glint(units, tiers);
    loot.items.insert(loot.items.begin(), scaled.begin(), scaled.end());
    loot.glint_units = units;
}

/// The corpse's slots: each rolled stack split at its item's MaxStackSize,
/// so no slot holds more than a bag would.
inline std::vector<RolledItem> corpse_stacks(const std::vector<RolledItem>& items, const ItemDefinitionCatalog& definitions) {
    std::vector<RolledItem> out;
    for (const auto& item : items) {
        uint32_t limit = 0;
        try { limit = definitions.at(item.item_id).max_stack_size; }
        catch (const std::exception&) {}
        limit = std::max<uint32_t>(1, limit);
        for (uint32_t left = item.quantity; left;) {
            const auto n = std::min(left, limit);
            out.push_back({item.item_id, n, item.quality});
            left -= n;
        }
    }
    return out;
}

}  // namespace aoc::items
