// Out-of-line bodies for world/gathering/gatherable_spawn_index.h -- see
// that header for the architecture comment. Split out so a change to the
// load/build/query logic recompiles this one translation unit (built into
// the aoc_gathering static library, CMakeLists.txt) rather than every TU
// that includes this header.
#include "world/gathering/gatherable_spawn_index.h"

#include "world/gathering/foliage_cells.h"
#include "world/gathering/gathering.h"
#include "world/gathering/ground_lean.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>
#include <unordered_map>

#include <spdlog/spdlog.h>

namespace aoc::world {

// ── GatherableSpawnIndex ──────────────────────────────────────────────

GatherableSpawnIndex GatherableSpawnIndex::load(const std::filesystem::path& spawners_path,
                                                 const std::filesystem::path& spawn_tags_path,
                                                 const GatheringCatalog& gathering_catalog,
                                                 const FoliageCellCatalog& cells,
                                                 const FoliageInstancePositionCatalog& instances,
                                                 const PaintedZoi& painted_zoi) {
    try {
        return load_impl(spawners_path, spawn_tags_path, gathering_catalog, cells, instances, painted_zoi);
    } catch (const std::exception& ex) {
        spdlog::warn("[GatherableSpawnIndex] load failed: {} -- empty index", ex.what());
        return GatherableSpawnIndex{};
    }
}

GatherableSpawnIndex GatherableSpawnIndex::build(std::vector<GatherableComponentRef> components,
                                                  std::vector<GatherableInstance> instances,
                                                  std::vector<GatherableSpawnerDef> spawners,
                                                  GatherableSpawnIndexStats stats) {
    GatherableSpawnIndex index;
    index.components_ = std::move(components);
    index.instances_ = std::move(instances);
    index.spawners_ = std::move(spawners);

    // Group instances by exact world X/Y (stored 0.1 cm values). Keep lowest
    // instance id. OR every sibling's tags_mask onto kept instance. Exclude
    // sibling ids from every candidate list and from nearby() grid. Do not remove
    // sibling ids from instance array (ids must not move). Record sibling
    // (component_ref, instance_key) on kept id.
    std::vector<bool> is_sibling(index.instances_.size(), false);
    std::map<std::pair<double, double>, uint32_t> first_seen;
    for (uint32_t id = 0; id < index.instances_.size(); ++id) {
        const auto& inst = index.instances_[id];
        const auto key = std::make_pair(inst.x_cm, inst.y_cm);
        const auto [it, inserted] = first_seen.emplace(key, id);
        if (!inserted) {
            is_sibling[id] = true;
            auto& kept = index.instances_[it->second];
            kept.tags_mask |= inst.tags_mask;
            GatherableComponentRef comp_ref;
            if (inst.ref.component_index < index.components_.size())
                comp_ref = index.components_[inst.ref.component_index];
            kept.siblings.push_back({std::move(comp_ref), inst.ref.instance_key});
        }
    }

    // One candidate list per distinct (tags_mask, exclusion_tags_mask)
    // pair, shared across every spawner entry that asks for it.
    std::map<std::pair<uint32_t, uint32_t>, size_t> dedup;
    for (auto& spawner : index.spawners_) {
        for (auto& entry : spawner.weighted_location_tags) {
            const auto key = std::make_pair(entry.tags_mask, entry.exclusion_tags_mask);
            const auto found = dedup.find(key);
            if (found != dedup.end()) {
                entry.candidate_list_index = found->second;
                continue;
            }
            const size_t list_index = index.candidate_lists_.size();
            std::vector<uint32_t> list;
            for (uint32_t id = 0; id < index.instances_.size(); ++id) {
                if (is_sibling[id]) continue;
                if (entry.matches(index.instances_[id].tags_mask)) list.push_back(id);
            }
            index.candidate_lists_.push_back(std::move(list));
            dedup.emplace(key, list_index);
            entry.candidate_list_index = list_index;
        }
    }

    assign_pool_shares(index);

    // A 25 600 cm grid (`aoc::world::kFoliageCellSizeCm`, the same cell
    // size design/foliage-cells.json places by) for `nearby`'s radius
    // queries.
    for (uint32_t id = 0; id < index.instances_.size(); ++id) {
        if (is_sibling[id]) continue;
        const auto& inst = index.instances_[id];
        const auto bx = static_cast<int32_t>(std::floor(inst.x_cm / kFoliageCellSizeCm));
        const auto by = static_cast<int32_t>(std::floor(inst.y_cm / kFoliageCellSizeCm));
        index.grid_[{bx, by}].push_back(id);
    }

    index.stats_ = std::move(stats);
    return index;
}

namespace {
// The pools a row may draw its whole quota from: every entry pick_entry can
// land on (weight > 0, or every weight 0) -- one pool running dry sends the
// row to the others (evaluate_row).
std::set<size_t> pickable_lists(const GatherableSpawnerDef& spawner) {
    bool any_weight = false;
    for (const auto& e : spawner.weighted_location_tags) any_weight = any_weight || e.weight > 0.0;
    std::set<size_t> lists;
    for (const auto& entry : spawner.weighted_location_tags)
        if (!any_weight || entry.weight > 0.0) lists.insert(entry.candidate_list_index);
    return lists;
}
}  // namespace

size_t GatherableSpawnIndex::pool_share(const GatherableSpawnerDef& spawner, const GatherableRarityRow& row,
                                        double quota_scale) const {
    if (spawner.gatherable_actor_def_ids.empty()) return 0;
    // A row asks each pool it can pick for its qty_max, and a pool its rows
    // together ask more of is split between them by what they ask, rounded
    // down so the shares never add up to more than the pool. Every ask is
    // scaled alike, so a split share does not move with the scale; a pool
    // the scaled asks still fit gives the row its scaled ask, rounded as
    // evaluate_row rounds a rolled quota.
    const double scale = std::max(0.0, quota_scale);
    const double asks = std::round(std::max(0, row.qty_max) * scale);
    double share = 0.0;
    for (const auto list : pickable_lists(spawner)) {
        if (list >= pool_demand_.size() || list >= candidate_lists_.size()) return static_cast<size_t>(-1);
        const auto pool = static_cast<double>(candidate_lists_[list].size());
        const double demand = pool_demand_[list] * scale;
        share += demand <= pool ? asks : std::floor(pool * asks / demand);
    }
    return static_cast<size_t>(std::min(share, asks));
}

void GatherableSpawnIndex::assign_pool_shares(GatherableSpawnIndex& index) {
    index.pool_demand_.assign(index.candidate_lists_.size(), 0.0);
    auto& demand = index.pool_demand_;
    for (const auto& spawner : index.spawners_) {
        if (spawner.gatherable_actor_def_ids.empty()) continue;
        for (const auto& row : spawner.rarity_rows)
            for (const auto list : pickable_lists(spawner)) demand[list] += std::max(0, row.qty_max);
    }
    for (auto& spawner : index.spawners_)
        for (auto& row : spawner.rarity_rows) row.pool_share = index.pool_share(spawner, row, 1.0);
}

void GatherableSpawnIndex::log_oversubscribed_pools() const {
    const auto& demand = pool_demand_;
    std::string over;
    size_t oversubscribed = 0;
    for (size_t list = 0; list < demand.size(); ++list) {
        const auto pool = candidate_lists_[list].size();
        if (demand[list] <= static_cast<double>(pool)) continue;
        if (++oversubscribed > 8) continue;
        std::string users;
        for (const auto& spawner : spawners_) {
            if (spawner.gatherable_actor_def_ids.empty()) continue;
            for (const auto& entry : spawner.weighted_location_tags)
                if (entry.candidate_list_index == list && users.find(spawner.name) == std::string::npos)
                    users += (users.empty() ? "" : "+") + spawner.name;
        }
        over += fmt::format("{}pool #{} {} spots, asked {:.0f} by {}", over.empty() ? "" : "; ", list, pool,
                            demand[list], users);
    }
    if (oversubscribed)
        spdlog::info("[GatherableSpawnIndex] {} of {} pool(s) oversubscribed, each row capped at its fair share: {}{}",
                     oversubscribed, demand.size(), over, oversubscribed > 8 ? "; ..." : "");
}

const GatherableSpawnerDef* GatherableSpawnIndex::find_spawner(std::string_view name) const {
    for (const auto& s : spawners_)
        if (s.name == name) return &s;
    return nullptr;
}

bool GatherableSpawnIndex::hosts(uint32_t instance_id, uint64_t interaction_id) const {
    if (instance_id >= instances_.size()) return false;
    const auto component = instances_[instance_id].ref.component_index;
    if (component >= component_interactions_.size()) return false;
    const auto& pays = component_interactions_[component];
    return std::binary_search(pays.begin(), pays.end(), interaction_id);
}

bool GatherableSpawnIndex::leans_with_ground(uint32_t instance_id) const {
    if (instance_id >= instances_.size()) return false;
    const auto component = instances_[instance_id].ref.component_index;
    return component < component_leans_.size() && component_leans_[component] != 0;
}

GatherableSpawnIndex::HostedSpawners GatherableSpawnIndex::drop_hosted_spawners(
    const std::function<bool(uint64_t)>& has_pid, const std::function<uint64_t(uint64_t)>& interaction_of) {
    HostedSpawners out;
    // A pool hosts a kind when at least kHostedShare of its candidates are that kind's own foliage. A few strays where
    // a region borders another do not: the Anvils' Stone pool holds 33 basalt rocks among 12 017 stones (0.3 %), where
    // the Riverlands' holds 5 592 of 22 509 (24.8 %). Over the shipped data every pool is either under 0.7 % (basalt and
    // Banyan and ElephantEar at a border, DeadCoral) or over 4.4 %; the cut between is ours (INFERRED, kHostedShare).
    const auto hosted = [&](const std::vector<uint64_t>& interactions, const GatherableWeightedEntry& entry) {
        if (interactions.empty()) return false;
        const auto& pool = candidates(entry.candidate_list_index);
        if (pool.empty()) return false;
        const double threshold = kHostedShare * static_cast<double>(pool.size());
        size_t hosting = 0;
        const size_t total = pool.size();
        for (size_t i = 0; i < total; ++i) {
            const auto id = pool[i];
            for (const auto interaction : interactions) {
                if (hosts(id, interaction)) {
                    ++hosting;
                    if (static_cast<double>(hosting) >= threshold) return true;
                    break;
                }
            }
            if (static_cast<double>(hosting + (total - 1 - i)) < threshold) return false;
        }
        return hosting > 0 && static_cast<double>(hosting) >= threshold;
    };
    const auto last = std::remove_if(spawners_.begin(), spawners_.end(), [&](GatherableSpawnerDef& spawner) {
        if (find_row(spawner, 0)) return false;  // a spawner-only kind keeps its actor
        std::vector<uint64_t> interactions;
        interactions.reserve(spawner.gatherable_actor_def_ids.size());
        for (const auto& def : spawner.gatherable_actor_def_ids)
            if (has_pid(def.id)) interactions.push_back(interaction_of(def.id));
        std::sort(interactions.begin(), interactions.end());
        interactions.erase(std::unique(interactions.begin(), interactions.end()), interactions.end());
        auto& entries = spawner.weighted_location_tags;
        double weight_all = 0.0, weight_kept = 0.0;
        for (const auto& entry : entries) weight_all += std::max(0.0, entry.weight);
        // Partitioned, not removed: the hosted entries are kept apart (GatherableSpawnerDef::hosted_entries).
        const auto kept_end = std::stable_partition(entries.begin(), entries.end(),
                                                    [&](const GatherableWeightedEntry& entry) { return !hosted(interactions, entry); });
        if (kept_end == entries.begin()) {   // a host in every pool: the foliage is the node, nothing to spawn
            ++out.dropped;
            return true;
        }
        if (kept_end == entries.end()) {
            out.hostless.push_back(spawner.name);  // no instance in its own pools hosts it: it keeps the actor path
            return false;
        }
        // Some pools host it, some do not: the hostless pools keep the share of the quota they had, which the
        // placement gave them by weight (equal weights when none is set).
        for (auto it = entries.begin(); it != kept_end; ++it) weight_kept += std::max(0.0, it->weight);
        const double kept = weight_all > 0.0 ? weight_kept / weight_all
                                             : static_cast<double>(kept_end - entries.begin()) / entries.size();
        spawner.hosted_entries.assign(kept_end, entries.end());
        entries.erase(kept_end, entries.end());
        for (auto& row : spawner.rarity_rows) {
            row.qty_min = static_cast<int32_t>(std::lround(row.qty_min * kept));
            row.qty_max = static_cast<int32_t>(std::lround(row.qty_max * kept));
        }
        out.trimmed.push_back(spawner.name);
        return false;
    });
    spawners_.erase(last, spawners_.end());
    if (out.dropped || !out.trimmed.empty()) assign_pool_shares(*this);
    return out;
}

const GatherableRarityRow* find_row(const GatherableSpawnerDef& def, uint8_t rarity) {
    for (const auto& r : def.rarity_rows)
        if (r.rarity == rarity) return &r;
    return nullptr;
}

const std::vector<uint32_t>& GatherableSpawnIndex::candidates(size_t candidate_list_index) const {
    static const std::vector<uint32_t> kEmpty;
    return candidate_list_index < candidate_lists_.size() ? candidate_lists_[candidate_list_index] : kEmpty;
}

std::vector<uint32_t> GatherableSpawnIndex::nearby(double x_cm, double y_cm, double radius_cm) const {
    std::vector<uint32_t> out;
    if (radius_cm < 0) return out;
    const auto bx0 = static_cast<int32_t>(std::floor((x_cm - radius_cm) / kFoliageCellSizeCm));
    const auto bx1 = static_cast<int32_t>(std::floor((x_cm + radius_cm) / kFoliageCellSizeCm));
    const auto by0 = static_cast<int32_t>(std::floor((y_cm - radius_cm) / kFoliageCellSizeCm));
    const auto by1 = static_cast<int32_t>(std::floor((y_cm + radius_cm) / kFoliageCellSizeCm));
    const double r2 = radius_cm * radius_cm;
    for (int32_t bx = bx0; bx <= bx1; ++bx) {
        for (int32_t by = by0; by <= by1; ++by) {
            const auto it = grid_.find({bx, by});
            if (it == grid_.end()) continue;
            for (const auto id : it->second) {
                const auto& inst = instances_[id];
                const double dx = inst.x_cm - x_cm, dy = inst.y_cm - y_cm;
                if (dx * dx + dy * dy <= r2) out.push_back(id);
            }
        }
    }
    return out;
}

nlohmann::json GatherableSpawnIndex::read_json(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return nlohmann::json::object();
    nlohmann::json document;
    input >> document;
    return document;
}

GatherableSpawnIndex GatherableSpawnIndex::load_impl(const std::filesystem::path& spawners_path,
                                                      const std::filesystem::path& spawn_tags_path,
                                                      const GatheringCatalog& gathering_catalog,
                                                      const FoliageCellCatalog& cells,
                                                      const FoliageInstancePositionCatalog& instances_catalog,
                                                      const PaintedZoi& painted_zoi) {
    GatherableSpawnIndexStats stats;

    // ---- gatherable-spawners.json: records + the tag vocabulary ----
    const auto spawners_doc = read_json(spawners_path);
    const auto spawners_section = spawners_doc.value("spawners", nlohmann::json::object());
    stats.spawner_record_count = spawners_section.size();

    // The vocabulary is the union of every tag any spawner references,
    // in either its weighted entries or its (unused for matching)
    // record-level location_tags -- 17 in the live export
    // (docs/gathering-wire.md "Spawner records, exported": "17 distinct
    // location tags in use (LocationTags and WeightedLocationTags
    // combined)"). Any tag never referenced this way never gets a bit,
    // so it is dropped from every instance's own mask automatically.
    std::set<std::string> vocabulary;
    for (const auto& [key, entry] : spawners_section.items()) {
        (void)key;
        for (const auto& e : entry.value("weighted_location_tags", nlohmann::json::array())) {
            for (const auto& t : e.value("tags", nlohmann::json::array()))
                if (t.is_string()) vocabulary.insert(t.get<std::string>());
            for (const auto& t : e.value("exclusion_tags", nlohmann::json::array()))
                if (t.is_string()) vocabulary.insert(t.get<std::string>());
        }
        for (const auto& t : entry.value("location_tags", nlohmann::json::array()))
            if (t.is_string()) vocabulary.insert(t.get<std::string>());
    }
    // Every instance/entry mask below is a uint32_t -- refuse rather than
    // shift past its width (UB) if a future export ever grows past this (17
    // distinct tags today, docs/gathering-wire.md "Spawner records,
    // exported": "17 distinct location tags in use"); caught by `load`'s own
    // try/catch, same as any other malformed input here.
    if (vocabulary.size() > 32)
        throw std::runtime_error("gatherable-spawners.json/gatherable-spawn-tags.json reference " +
                                  std::to_string(vocabulary.size()) +
                                  " distinct location tags, more than the 32-bit tag mask supports");
    std::unordered_map<std::string, uint32_t> bit_of;
    {
        uint32_t bit = 0;
        for (const auto& tag : vocabulary) bit_of[tag] = bit++;
    }
    const auto mask_of = [&bit_of](const std::vector<std::string>& tags) {
        uint32_t mask = 0;
        for (const auto& t : tags) {
            const auto it = bit_of.find(t);
            if (it != bit_of.end()) mask |= (1u << it->second);
        }
        return mask;
    };
    const auto mask_of_json = [&bit_of](const nlohmann::json& array) {
        uint32_t mask = 0;
        for (const auto& t : array)
            if (t.is_string()) {
                const auto it = bit_of.find(t.get_ref<const std::string&>());
                if (it != bit_of.end()) mask |= (1u << it->second);
            }
        return mask;
    };

    std::vector<GatherableSpawnerDef> spawners;
    for (const auto& [key, entry] : spawners_section.items()) {
        // level_name is JSON null for the 28 records that never spawn
        // (no level to run in) -- `.value()` would throw reading a null
        // as a string, so this checks type before reading it, the same
        // guard GatheringCatalog::id_field uses.
        std::string level_name;
        if (entry.contains("level_name") && entry.at("level_name").is_string())
            level_name = entry.at("level_name").get<std::string>();
        if (level_name.empty()) continue;  // no level to run in -- never placed

        GatherableSpawnerDef def;
        def.id = GatheringCatalog::parse_id(key).value_or(0);
        def.name = entry.value("name", std::string{});
        for (const auto& d : entry.value("gatherable_actor_def_ids", nlohmann::json::array())) {
            const auto id = GatheringCatalog::parse_id(d.value("id", std::string{}));
            if (!id) continue;
            def.gatherable_actor_def_ids.push_back({*id, d.value("name", std::string{})});
        }
        const auto rarity_section = entry.value("rarity", nlohmann::json::object());
        for (const auto& [rarity_key, row] : rarity_section.items()) {
            GatherableRarityRow r;
            try {
                r.rarity = static_cast<uint8_t>(std::stoul(rarity_key));
            } catch (const std::exception&) {
                continue;
            }
            r.qty_min = row.value("qty_min", 0);
            r.qty_max = row.value("qty_max", 0);
            r.freq_min_s = row.value("freq_min_s", 0.0);
            r.freq_max_s = row.value("freq_max_s", 0.0);
            r.cluster_min = row.value("cluster_min", 0.0);
            r.cluster_max = row.value("cluster_max", 0.0);
            r.radius_min_cm = row.value("radius_min_cm", 0.0);
            r.radius_max_cm = row.value("radius_max_cm", 0.0);
            def.rarity_rows.push_back(r);
        }
        std::sort(def.rarity_rows.begin(), def.rarity_rows.end(),
                  [](const auto& a, const auto& b) { return a.rarity < b.rarity; });
        for (const auto& e : entry.value("weighted_location_tags", nlohmann::json::array())) {
            GatherableWeightedEntry we;
            we.weight = e.value("weight", 0.0);
            we.tags_mask = mask_of_json(e.value("tags", nlohmann::json::array()));
            we.exclusion_tags_mask = mask_of_json(e.value("exclusion_tags", nlohmann::json::array()));
            def.weighted_location_tags.push_back(we);
        }
        spawners.push_back(std::move(def));
    }

    // ---- gatherable-spawn-tags.json: ZOI region boxes + species SpawnTags ----
    const auto spawn_tags_doc = read_json(spawn_tags_path);
    std::unordered_map<std::string, uint32_t> biome_ids;
    const auto biome_id_of = [&](const std::string& biome) -> uint32_t {
        if (biome.empty() || biome == "Default") return 0;
        const auto it = biome_ids.emplace(biome, static_cast<uint32_t>(biome_ids.size() + 1)).first;
        return it->second;
    };
    struct RegionBox {
        double min_x, max_x, min_y, max_y;
        uint32_t tags_mask;
        uint32_t biome_id;  // 0 for empty/Default, 1+ per distinct EBiomeType
    };
    std::vector<RegionBox> region_boxes;
    std::unordered_map<uint64_t, uint32_t> zoi_biome;  // every ZOI record's biome id, by guid: what the painted ZOI is judged by
    if (const auto zois_it = spawn_tags_doc.find("zois"); zois_it != spawn_tags_doc.end() && zois_it->is_array()) {
        stats.zoi_count = zois_it->size();
        zoi_biome.reserve(zois_it->size());
        for (const auto& z : *zois_it) {
            const bool has_box = z.contains("origin") && !z.at("origin").is_null();
            if (has_box) ++stats.zoi_box_count;
            const uint32_t bid = biome_id_of(z.value("biome", std::string{}));
            if (const auto guid = GatheringCatalog::parse_id(z.value("guid", std::string{}))) zoi_biome[*guid] = bid;
            const auto tags_it = z.find("biome_gatherable_tags");
            const bool tagged = tags_it != z.end() && tags_it->is_array() && !tags_it->empty();
            if (tagged) ++stats.zoi_tagged_count;
            if (!has_box || !tagged) continue;
            const auto ext_it = z.find("extents");
            if (ext_it == z.end() || !ext_it->is_object()) continue;
            const auto mn_it = ext_it->find("min"), mx_it = ext_it->find("max");
            if (mn_it == ext_it->end() || mx_it == ext_it->end() || !mn_it->is_array() || !mx_it->is_array()) continue;
            if (mn_it->size() < 2 || mx_it->size() < 2) continue;
            if (!(*mn_it)[0].is_number() || !(*mn_it)[1].is_number() || !(*mx_it)[0].is_number() || !(*mx_it)[1].is_number()) continue;
            region_boxes.push_back({(*mn_it)[0].get<double>(), (*mx_it)[0].get<double>(), (*mn_it)[1].get<double>(),
                                     (*mx_it)[1].get<double>(), mask_of_json(*tags_it), bid});
        }
    }
    std::unordered_map<uint64_t, uint32_t> state_tag_masks;
    if (const auto fs_it = spawn_tags_doc.find("foliage_state_spawn_tags"); fs_it != spawn_tags_doc.end() && fs_it->is_object()) {
        stats.foliage_state_tag_count = fs_it->size();
        state_tag_masks.reserve(fs_it->size());
        for (const auto& [key, array] : fs_it->items()) {
            const auto id = GatheringCatalog::parse_id(key);
            if (!id || !array.is_array()) continue;
            state_tag_masks[*id] = mask_of_json(array);
        }
    }

    // ---- gathering-records.json: species (foliage_data) -> states -> SpawnTags, unioned ----
    // (`gathering_catalog` is this call's own parameter -- DesignLibrary's
    // already-loaded catalog, not re-read here.)
    std::unordered_map<uint64_t, uint32_t> species_mask_cache;
    const auto species_mask = [&](uint64_t dde_record_id) -> uint32_t {
        const auto cached = species_mask_cache.find(dde_record_id);
        if (cached != species_mask_cache.end()) return cached->second;
        uint32_t mask = 0;
        if (const auto* fd = gathering_catalog.foliage_data(dde_record_id)) {
            std::set<uint32_t> per_state_masks;
            for (const auto& [state_index, state_guid] : fd->states) {
                (void)state_index;
                const auto it = state_tag_masks.find(state_guid);
                const uint32_t m = it != state_tag_masks.end() ? it->second : 0u;
                per_state_masks.insert(m);
                mask |= m;
            }
            // A species whose growth states do not all resolve the same
            // SpawnTags -- the union above still folds them together;
            // this only counts how often that happens, scoped to species
            // actually placed somewhere (only those ever reach this
            // lambda at all, called from the component walk below). 0 in
            // the live export: every disagreeing entry in the full 402-
            // species foliage_data catalog is a "_Corrupt" or
            // "_Freehold" instanced-content variant, never placed as
            // ordinary world foliage (verified against every
            // dde_record_name in design/foliage-cells.json). The two
            // real (non-Freehold) `Tree_Banyan_Large` species that carry
            // Jundark (docs/gathering-wire.md "Where the location tags
            // live": "Jundark on 6 banyan states") do so on *all* of
            // their own states, consistently -- not an example of this.
            if (per_state_masks.size() >= 2) ++stats.species_tag_disagreement_count;
        }
        species_mask_cache[dde_record_id] = mask;
        return mask;
    };

    // ---- foliage-cells.json: component identity -> dde_record_id ----
    // (`cells` is this call's own parameter.)
    std::map<GatherableComponentRef, uint64_t> dde_of;
    std::set<GatherableComponentRef> leaning;  // the components a rare leans with the landscape on (ground_lean.h)
    for (const auto& cell : cells.cells()) {
        for (const auto& comp : cell.components) {
            const GatherableComponentRef ref{cell.foliage_name, cell.foliage_name_number, comp.uuid_name, comp.uuid_number};
            if (host_leans_with_ground(comp.dde_record_name)) leaning.insert(ref);
            if (!comp.dde_record_id) continue;
            dde_of[ref] = *comp.dde_record_id;
        }
    }

    // ---- foliage-instances.json: the flat instance array ----
    // (`instances_catalog` is this call's own parameter.) `for_each_component`
    // already walks a map keyed uniquely by this same identity, so every
    // call here is a component this loop has not seen before -- no dedup
    // lookup needed, just append.
    std::vector<GatherableComponentRef> components;
    std::vector<std::vector<uint64_t>> component_interactions;  // per component: what its species pays
    std::vector<uint8_t> component_leans;                        // per component: 1 when a rare on it leans
    std::vector<GatherableInstance> instances;

    instances_catalog.for_each_component([&](const std::string& foliage_name, int32_t foliage_name_number,
                                               const std::string& uuid_name, int32_t uuid_number,
                                               const std::vector<std::array<double, 3>>& positions,
                                               const std::map<int32_t, std::vector<std::string>>& tags) {
        const GatherableComponentRef key{foliage_name, foliage_name_number, uuid_name, uuid_number};
        const auto component_index = static_cast<uint32_t>(components.size());
        components.push_back(key);
        const auto dde_it = dde_of.find(key);
        const uint32_t comp_species_mask = dde_it != dde_of.end() ? species_mask(dde_it->second) : 0u;
        // What an untouched instance of the species pays: the painted state's interaction only. The server changes an instance only by
        // depleting it and a 945 must name the painted state (GatheringCatalog::painted_state), so a rare whose def interaction is another
        // growth state's -- a Medium rare on a Large oak -- could never be harvested and would sit on its quota for good.
        std::vector<uint64_t> pays;
        if (dde_it != dde_of.end())
            if (const auto painted = gathering_catalog.painted_interaction(dde_it->second)) pays.push_back(*painted);
        component_interactions.push_back(std::move(pays));
        component_leans.push_back(leaning.contains(key) ? 1 : 0);

        // `tags` may carry keys at or past `positions.size()` (a map
        // authored against a longer instance list than this export's
        // own positions) -- only positions 0..n-1 are ever walked, so an
        // out-of-range key is never looked up and never creates an
        // instance. A NaN position (an instance harvested at export
        // time, FoliageInstancePositionCatalog's own `position()`
        // fallback) is skipped the same way: nothing stands there to
        // matter to a spawner.
        for (int32_t idx = 0; idx < static_cast<int32_t>(positions.size()); ++idx) {
            const auto& p = positions[static_cast<size_t>(idx)];
            if (std::isnan(p[0])) continue;
            // The boxes are only bounding boxes and overlap; the biome of the ZOI the area map paints here decides
            // which of them lend their region tags (a box of another biome lends none). Painted in no ZOI, in one
            // this file has no biome for, or in a Default one (the oceans), every box lends its tags, as before.
            uint32_t region_mask = 0, boxes = 0;
            const uint64_t painted = painted_zoi ? painted_zoi(p[0], p[1], p[2]) : 0;
            uint32_t painted_bid = 0;
            if (painted) {
                if (const auto it = zoi_biome.find(painted); it != zoi_biome.end()) painted_bid = it->second;
            }
            for (const auto& box : region_boxes) {
                if (!(p[0] >= box.min_x && p[0] <= box.max_x && p[1] >= box.min_y && p[1] <= box.max_y)) continue;
                ++boxes;
                if (painted_bid && box.biome_id != painted_bid) {
                    ++stats.foreign_box_count;
                    continue;
                }
                region_mask |= box.tags_mask;
            }
            if (boxes >= 2) ++stats.overlap_instance_count;
            uint32_t location_mask = 0;
            if (const auto tag_it = tags.find(idx); tag_it != tags.end()) {
                location_mask = mask_of(tag_it->second);
                ++stats.tagged_instance_count;
            }
            GatherableInstance inst;
            inst.ref = {component_index, idx};
            inst.x_cm = p[0];
            inst.y_cm = p[1];
            inst.z_cm = p[2];
            inst.tags_mask = comp_species_mask | region_mask | location_mask;
            instances.push_back(inst);
        }
    });

    auto index = build(std::move(components), std::move(instances), std::move(spawners), stats);
    index.set_component_interactions(std::move(component_interactions));
    index.set_component_leans(std::move(component_leans));
    return index;
}

}  // namespace aoc::world
