#ifdef NDEBUG
#undef NDEBUG
#endif
// OBSERVED DIAGNOSTIC RARE SERVICE: shipped data, synthetic seed/node levels.
// This is not retail RNG evidence, live observation, or a fixed-foliage census.
#include "features/live_rates/data/live_rates.h"
#include "items/creature_loot.h"
#include "net/gathering/gatherable_spawns.h"
#include "storage/postgres/gatherable_spawn_store.h"
#include "world/city_node_catalog.h"
#include "world/gathering/foliage_cells.h"
#include "world/gathering/gatherable_actor_pids.h"
#include "world/gathering/gatherable_spawn_index.h"
#include "world/gathering/gathering.h"
#include "world/gathering/gathering_tuning.h"
#include "world/gathering/node_spawn_zones.h"
#include "world/leveling_types.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

using namespace aoc::world;
using aoc::net::GatherableSpawnService;
using aoc::net::SpawnChange;
using Json = nlohmann::json;

namespace {
constexpr uint32_t kSeed = 0xE3EED713u;
constexpr double kBootTime = 1000.0;
// The quota scale of the saturation runs: the rows ask far more than any band holds, so the room is the limit.
constexpr double kHugeQuotaScale = 1000.0;
constexpr uint32_t kDefaultRetailSeeds = 3;   // seeds kSeed.. of the retail floor against retail (--retail N; 0 skips it)
// How far under retail's nodes a tier may stand under the retail floor, over the seeds: the rolls alone move a tier's quota 3 % a boot
// (T2 9 529-10 407 over four seeds, 2026-12-06); over these three seeds the floor stood T2 93 % and T3 101 % of retail, over eight 97 %
// and 103 %. The standard library's distributions differ between compilers, so another platform's three seeds are other rolls.
constexpr double kRetailTolerance = 0.12;
constexpr uint32_t kDefaultCompareSeeds = 5;  // seeds kSeed.. of the spacing-on against spacing-off comparison (--seeds N)
// What the spacing may add to a kind's shortfall (rolled quota after `fill()` less nodes placed, summed over the seeds),
// against the same seeds without it: 10 % and one node per seed. Measured with the room counted without the spacing (every
// candidate of a place, `DynamicGatheringKind::count_room`): Stone_Coveglass fell short by 16 with the spacing against 4
// without it over 10 seeds (11 against 4 over the default 5), which trips this; counted with it no kind is short by more than
// without (Stone_Obsidian, short either way: 387 against 523 over 10 seeds, Stone_DeadCoral 30 against 47), so the slack is a
// ratio plus a node a seed, not nothing.
constexpr double kShortTolerance = 0.1;
constexpr double kShortSlackPerSeed = 1.0;
constexpr const char* kMap = "Verra_World_Master";  // NodeLevelService::kMap

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

Json read_json(const std::filesystem::path& path) {
    std::ifstream input(path);
    require(input.good(), "cannot read " + path.string());
    return Json::parse(input);
}

std::string hex_id(uint64_t id) {
    std::ostringstream out;
    out << "0x" << std::hex << id;
    return out.str();
}

// Independent existential check over THIS spawner's pools, never the world-wide
// set of species. A hostless foliage kind legitimately keeps the actor path; a hosted one is not run.
// Whether `entry`'s pool hosts the spawner's kind: at least GatherableSpawnIndex::kHostedShare of its candidates are
// that kind's foliage (the rule drop_hosted_spawners runs by).
bool pool_hosts(const GatherableSpawnIndex& index, const GatherableSpawnerDef& spawner, const GatherableWeightedEntry& entry,
                const GatheringCatalog& gathering, const GatherableActorPidCatalog& pids) {
    const auto& pool = index.candidates(entry.candidate_list_index);
    size_t hosting = 0;
    for (const auto id : pool)
        for (const auto& actor : spawner.gatherable_actor_def_ids) {
            const auto* def = gathering.gatherable_actor_def(actor.id);
            if (def && pids.find(actor.id) && index.hosts(id, def->interaction_id)) {
                ++hosting;
                break;
            }
        }
    return hosting > 0 && static_cast<double>(hosting) >= GatherableSpawnIndex::kHostedShare * static_cast<double>(pool.size());
}

// The persisted rows of a boot: what each (spawner, rarity) row rolled as its quota, to count what a row falls short by.
struct RowQuotas final : aoc::storage::pg::IGatherableSpawnStore {
    std::map<std::pair<uint64_t, uint8_t>, int32_t> quotas;
    aoc::storage::pg::GatherableSpawnSnapshot load() override { return {}; }
    void apply(const aoc::storage::pg::GatherableSpawnChanges& changes) override {
        for (const auto& row : changes.rows) quotas[{row.spawner_id, row.rarity}] = row.quota;
    }
};
}  // namespace

int main(int argc, char** argv) {
    try {
        std::string scenario = "wilderness", zoi_mode = "painted";
        uint32_t compare_seeds = kDefaultCompareSeeds, saturate_seeds = 0, retail_seeds = kDefaultRetailSeeds;
        std::optional<std::filesystem::path> output;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--help") {
                std::cout << "test_gathering_spawn_coverage [--scenario wilderness|metropolis] "
                             "[--zoi painted|fallback] [--output FILE.csv] [--seeds N] [--saturate N] [--retail N]\n";
                return 0;
            }
            require(i + 1 < argc, "missing value for " + arg);
            if (arg == "--scenario") scenario = argv[++i];
            else if (arg == "--zoi") zoi_mode = argv[++i];
            else if (arg == "--output") output = argv[++i];
            else if (arg == "--saturate") saturate_seeds = static_cast<uint32_t>(std::stoul(argv[++i]));
            else if (arg == "--seeds") compare_seeds = static_cast<uint32_t>(std::stoul(argv[++i]));
            else if (arg == "--retail") retail_seeds = static_cast<uint32_t>(std::stoul(argv[++i]));
            else throw std::runtime_error("unknown option " + arg);
        }
        require(scenario == "wilderness" || scenario == "metropolis", "unknown scenario " + scenario);
        require(zoi_mode == "painted" || zoi_mode == "fallback", "unknown ZOI mode " + zoi_mode);
        const uint8_t node_level = scenario == "metropolis" ? 6 : 0;
        const std::filesystem::path root{AOC_REPO_ROOT}, design = root / "design";
        for (const auto* name : {"gathering-records.json", "foliage-cells.json", "foliage-instances.json",
                                 "gatherable-spawners.json", "gatherable-spawn-tags.json", "gatherable-actor-pids.json",
                                 "city-nodes.json", "zois.json", "leveling-types.json", "profession-certifications.json"})
            require(std::filesystem::is_regular_file(design / name), "missing shipped input " + (design / name).string());
        const auto records = read_json(design / "gathering-records.json");
        const auto tuning_document = read_json(root / "config/gathering-tuning.json");
        const auto tuning = GatheringTuning::load(root / "config/gathering-tuning.json");
        const auto gathering = GatheringCatalog::load(design / "gathering-records.json");
        const auto cells = FoliageCellCatalog::load(design / "foliage-cells.json");
        const auto positions = FoliageInstancePositionCatalog::load(design / "foliage-instances.json");
        const auto pids = GatherableActorPidCatalog::load(design / "gatherable-actor-pids.json");
        auto leveling = LevelingCatalog::load(design / "leveling-types.json");
        leveling.load_certifications(design / "profession-certifications.json");
        require(pids.size() > 0 && !leveling.certifications().empty(), "empty PID/certification catalog");
        const auto nodes = CityNodeCatalog::load(design / "city-nodes.json");
        const auto listed = nodes.settlements_on_map(kMap);
        const std::set<int64_t> settlements(listed.begin(), listed.end());
        require(!settlements.empty(), "no settlements on the diagnostic map");
        std::map<int64_t, uint8_t> levels;
        for (const auto id : settlements) levels[id] = node_level;
        const auto zones = load_node_spawn_zones(design / "gatherable-spawn-tags.json", design / "zois.json", settlements);
        require(!zones.empty(), "no settlement spawn zones");
        aoc::items::CreatureLootCatalog loot;
        GatherableSpawnIndex::PaintedZoi painted;
        if (zoi_mode == "painted") {
            loot.read_zone_maps(read_json(design / "creature-zones.json"));
            require(loot.has_zone_maps(), "painted scenario requires shipped creature-zones.json; no silent fallback");
            painted = [&loot](double x, double y, double z) { return loot.zone_at(x, y, z).zoi_id; };
        }
        const auto index = GatherableSpawnIndex::load(design / "gatherable-spawners.json",
            design / "gatherable-spawn-tags.json", gathering, cells, positions, painted);
        require(!index.instances().empty() && !index.spawners().empty(), "empty shipped spawn index");
        for (size_t i = 0; i < index.candidate_list_count(); ++i)
            require(std::is_sorted(index.candidates(i).begin(), index.candidates(i).end()), "candidate ids not sorted");

        // The same callbacks and shipped knobs as GatherableSpawnRuntime's real
        // constructor. No env overrides, database URL, start(), or threads; an in-memory store (RowQuotas) takes the rows a
        // boot persists, to read each row's rolled quota.
        const double scale = tuning.rare_spawn_quota_scale.enabled ? tuning.rare_spawn_quota_scale.scale : 1.0;
        struct Booted {
            std::vector<SpawnChange> changes;
            double boot_wall_ms = 0.0;
            std::map<std::pair<uint64_t, uint8_t>, int32_t> quotas;  // (spawner id, rarity) -> the quota its row rolled
        };
        const auto boot_world = [&](uint32_t seed, const DynamicGathering& dynamic, bool floor_spread = true) {
            RowQuotas store;
            GatherableSpawnService service(
                [&pids](uint64_t id) { return pids.find(id) != nullptr; },
                [&gathering](uint64_t id) { return gatherable_def_timing(gathering, id); },
                seed, scale, std::nullopt, std::nullopt, &store);
            service.set_node_level_rule(tuning.node_level_spawn_bonus, [&gathering, &leveling](uint64_t id) {
                return gatherable_def_resource_tier(gathering, id,
                    [&leveling](uint64_t certification) { return leveling.tier_of(certification); });
            });
            service.set_dynamic_gathering(dynamic);
            service.set_floor_spread(floor_spread);
            service.follow_settlements(listed);
            service.seed_node_levels(levels);
            service.use_node_zones(zones);
            // A copy: the service leaves the foliage-hosted spawners out of its own, and `index` stays whole for independent
            // validation. The lookup is the one GatherableSpawnService::load passes.
            service.use_index(index, [&gathering](uint64_t id) {
                const auto* def = gathering.gatherable_actor_def(id);
                return def ? def->interaction_id : uint64_t{0};
            });
            const auto boot_began = std::chrono::steady_clock::now();
            service.boot(kBootTime);
            Booted out;
            out.boot_wall_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - boot_began).count();
            out.changes = service.drain_changes();
            require(service.drain_changes().empty(), "boot queue did not drain completely");
            out.quotas = std::move(store.quotas);
            return out;
        };
        // The main run checks the rules themselves (no place past its band, no two nodes inside the spacing), so it runs them hard:
        // under the retail floor (gather_retail_floor, on by default) a node may break them rather than stand short ("The retail floor"
        // below checks the counts).
        aoc::live_rates::load({{"gather_retail_floor", 0.0}});
        const auto booted = boot_world(kSeed, tuning.dynamic_gathering);
        const auto& changes = booted.changes;
        const double boot_wall_ms = booted.boot_wall_ms;
        require(!changes.empty(), "shipped diagnostic boot produced no Add evidence");

        // The runtime catalog deliberately does not carry resource_type_id. Join
        // only the shipped design link, not actor names or guessed species/tier.
        std::map<uint64_t, std::string> resource_by_foliage;
        std::set<std::string> inventory;
        for (const auto& [id, fd] : records.at("foliage_data").items()) {
            if (!fd.contains("resource_type_id") || fd.at("resource_type_id").is_null()) continue;
            const auto resource = fd.at("resource_type_id").get<std::string>();
            if (resource.empty()) continue;
            resource_by_foliage.emplace(std::stoull(id, nullptr, 16), resource);
            inventory.insert(resource);
        }
        std::set<std::string> unresolved_foliage_links;
        for (const auto& [id, def] : records.at("gatherable_actor_defs").items()) {
            if (!def.contains("foliage_data_id") || def.at("foliage_data_id").is_null()) continue;
            const auto fd = def.at("foliage_data_id").get<std::string>();
            if (!records.at("foliage_data").contains(fd)) unresolved_foliage_links.insert(fd);
        }
        std::ofstream placements;
        if (output) {
            placements.open(output->string() + ".placements.jsonl");
            require(placements.good(), "cannot open placement evidence sidecar");
        }
        std::map<std::string, size_t> counts, unresolved_observed_defs;
        std::map<std::tuple<std::string, int64_t, int64_t>, size_t> per_place;  // (kind, place) -> placements
        std::map<std::string, std::vector<std::array<double, 2>>> points_of_kind;  // kind -> where its placements stand
        std::map<uint8_t, size_t> nodes_per_tier;  // resource tier of the placed def -> placements
        size_t rarity5_nodes = 0;
        std::set<uint64_t> placement_ids;
        std::set<uint32_t> occupied;
        std::map<std::pair<uint64_t, size_t>, bool> hosted_cache;
        for (const auto& c : changes) {
            require(c.kind == SpawnChange::Kind::Add, "non-Add change from synchronous fresh boot");
            require(c.placement_id != 0 && placement_ids.insert(c.placement_id).second, "duplicate/zero placement id");
            const auto* spawner = index.find_spawner(c.spawner_name);
            require(spawner && find_row(*spawner, c.rarity), "unknown spawner/rarity row");
            require(std::any_of(spawner->gatherable_actor_def_ids.begin(), spawner->gatherable_actor_def_ids.end(),
                [&](const auto& d) { return d.id == c.def_id; }), "actor def does not belong to this spawner");
            const auto* actor = gathering.gatherable_actor_def(c.def_id);
            const auto* pid = pids.find(c.def_id);
            require(actor && actor->interaction_id != 0 && pid && *pid != 0, "unresolved actor/interaction/PID");
            const auto& ref = c.component_ref;
            require(cells.find_component(ref.foliage_name, ref.foliage_name_number, ref.uuid_name, ref.uuid_number) != nullptr,
                "placement refers to a missing foliage component");
            const auto position = positions.position(ref.foliage_name, ref.foliage_name_number, ref.uuid_name, ref.uuid_number, c.instance_key);
            require(position && (*position)[0] == c.x_cm && (*position)[1] == c.y_cm && (*position)[2] == c.z_cm,
                "placement not at its authored instance's exact coordinates");
            std::optional<uint32_t> site;
            for (const auto id : index.nearby(c.x_cm, c.y_cm, 0.0)) {
                const auto& inst = index.instance(id);
                if (inst.ref.instance_key == c.instance_key && index.component(inst.ref.component_index) == ref) {
                    require(!site, "ambiguous instance identity");
                    site = id;
                }
            }
            require(site.has_value() && occupied.insert(*site).second, "missing or multiply occupied site");
            if (tuning.dynamic_gathering.enabled) {
                const double size = tuning.dynamic_gathering.place_cm;
                ++per_place[{DynamicGathering::kind_of(c.spawner_name), static_cast<int64_t>(std::floor(c.x_cm / size)),
                             static_cast<int64_t>(std::floor(c.y_cm / size))}];
            }
            points_of_kind[DynamicGathering::kind_of(c.spawner_name)].push_back({c.x_cm, c.y_cm});
            ++nodes_per_tier[gatherable_def_resource_tier(gathering, c.def_id, [&leveling](uint64_t certification) {
                return leveling.tier_of(certification);
            })];
            rarity5_nodes += c.rarity == 5;
            const auto& inst = index.instance(*site);
            Json matching_entries = Json::array();
            for (size_t e = 0; e < spawner->weighted_location_tags.size(); ++e) {
                const auto& entry = spawner->weighted_location_tags[e];
                const auto& pool = index.candidates(entry.candidate_list_index);
                if (entry.matches(inst.tags_mask) && std::binary_search(pool.begin(), pool.end(), *site)) matching_entries.push_back(e);
            }
            require(!matching_entries.empty(), "site outside every weighted entry of its OWN spawner");
            // Static rarity is dead since retail 0.18: a spawner-only kind (a rarity-0 row) places anywhere, a foliage
            // kind only in a pool that does not host it (the basalt spawners in the Anvils, docs/gathering-wire.md).
            if (!find_row(*spawner, 0))
                for (const auto& e : matching_entries) {
                    const size_t ei = e.get<size_t>();
                    auto [it, fresh] = hosted_cache.emplace(std::pair{spawner->id, ei}, false);
                    if (fresh) it->second = pool_hosts(index, *spawner, spawner->weighted_location_tags[ei], gathering, pids);
                    require(!it->second, "a foliage kind was placed in a pool that hosts it");
                }
            const auto resource = actor->foliage_data_id && resource_by_foliage.find(*actor->foliage_data_id) != resource_by_foliage.end()
                                   ? resource_by_foliage.find(*actor->foliage_data_id)
                                   : resource_by_foliage.end();
            const std::string resource_id = actor->foliage_data_id && resource != resource_by_foliage.end() ? resource->second : "";
            if (resource_id.empty()) ++unresolved_observed_defs[hex_id(c.def_id)];
            else ++counts[resource_id];
            if (output) {
                // Matching entries are validation evidence, NOT a claim about which
                // overlapping entry the RNG selected (SpawnChange does not expose it).
                placements << Json{{"placement_id", c.placement_id}, {"spawner_id", hex_id(spawner->id)},
                    {"spawner_name", c.spawner_name}, {"def_id", hex_id(c.def_id)}, {"pid", hex_id(*pid)},
                    {"interaction_id", hex_id(actor->interaction_id)}, {"resource_id", resource_id}, {"rarity", c.rarity},
                    {"foliage_name", ref.foliage_name}, {"foliage_name_number", ref.foliage_name_number},
                    {"uuid_name", ref.uuid_name}, {"uuid_number", ref.uuid_number}, {"instance_key", c.instance_key},
                    {"xyz_cm", {c.x_cm, c.y_cm, c.z_cm}},
                    {"matching_own_entry_indices", matching_entries}}.dump() << '\n';
            }
        }
        // dynamic_gathering, map-wide: no place, POI or open land, holds more of a kind than its tier's band times its
        // own node level factor -- the bonus' multiplier at the level of the zone each of the kind's candidates in that
        // place stands in, the highest of them (DynamicGatheringKind::set_scale), recomputed here from the zones. A
        // place outside every zone keeps the plain band. The kind's tier is its first spawner's that resolves one
        // (GatherableSpawnService::use_index).
        const auto level_by_instance = node_levels_by_instance(index.instances(), zones, levels);
        const double place_size = tuning.dynamic_gathering.place_cm;
        const auto place_of = [&](uint32_t id) {
            return std::pair{static_cast<int64_t>(std::floor(index.instance(id).x_cm / place_size)),
                             static_cast<int64_t>(std::floor(index.instance(id).y_cm / place_size))};
        };
        std::map<std::string, std::pair<uint8_t, std::map<std::pair<int64_t, int64_t>, double>>> kind_factors;
        for (const auto& [key, n] : per_place) {
            const auto& kind = std::get<0>(key);
            if (kind_factors.contains(kind)) continue;
            auto& [tier, factors] = kind_factors[kind];
            for (const auto& spawner : index.spawners()) {
                if (DynamicGathering::kind_of(spawner.name) != kind) continue;
                for (const auto& def : spawner.gatherable_actor_def_ids)
                    if (!tier && (tier = gatherable_def_resource_tier(gathering, def.id, [&leveling](uint64_t certification) {
                                      return leveling.tier_of(certification);
                                  })) != 0) break;
            }
            const auto multipliers = tuning.node_level_spawn_bonus.multipliers(tier);
            for (const auto& spawner : index.spawners()) {
                if (DynamicGathering::kind_of(spawner.name) != kind) continue;
                for (const auto& entry : spawner.weighted_location_tags)
                    for (const auto id : index.candidates(entry.candidate_list_index)) {
                        auto& factor = factors[place_of(id)];
                        factor = std::max(factor, multipliers[level_by_instance[id]]);
                    }
            }
        }
        size_t banded_places = 0, fullest = 0;
        for (const auto& [key, n] : per_place) {
            const auto& [tier, factors] = kind_factors.at(std::get<0>(key));
            const auto* band = tuning.dynamic_gathering.band_for(std::get<0>(key), tier);
            if (!band) continue;
            const auto factor = factors.find({std::get<1>(key), std::get<2>(key)});
            const double scale = factor == factors.end() ? 1.0 : factor->second;
            const auto max = static_cast<size_t>(std::llround(static_cast<double>(band->max) * scale));
            require(n <= max, std::get<0>(key) + " holds " + std::to_string(n) + " in one place, over its band");
            ++banded_places;
            fullest = std::max(fullest, n);
        }
        // The spacing, map-wide (issue #1500): no two placements of a kind whose band carries a `spread` stand closer than
        // spread x place / sqrt(the band's max as configured) (the same at every node level), and no two placements of
        // different such kinds closer than other_kind_spread x the larger of the two spacings, whatever place they are in.
        // Recomputed here from the tuning, independently of the service; checked on a grid of cells of the largest
        // spacing's side and the 3 x 3 around a placement, not pair by pair.
        struct SpacedPoint {
            size_t kind;
            double x, y, spacing;
        };
        std::vector<SpacedPoint> spaced_points;
        std::map<std::string, size_t> kind_number;
        double largest_spacing = 0.0;
        for (const auto& [kind, points] : points_of_kind) {
            const auto factors = kind_factors.find(kind);
            const auto* band = factors == kind_factors.end() ? nullptr : tuning.dynamic_gathering.band_for(kind, factors->second.first);
            const double spread = band ? tuning.dynamic_gathering.spread_of(kind, factors->second.first) : 0.0;
            if (!band || spread <= 0.0) continue;
            const size_t number = kind_number.emplace(kind, kind_number.size()).first->second;
            const double spacing = spread * place_size / std::sqrt(static_cast<double>(band->max));
            for (const auto& point : points) spaced_points.push_back({number, point[0], point[1], spacing});
            largest_spacing = std::max(largest_spacing, spacing);
        }
        std::optional<double> nearest_same_cm, nearest_other_cm;  // none when no pair of the kind exists
        if (!spaced_points.empty()) {
            std::map<std::pair<int64_t, int64_t>, std::vector<size_t>> cell;
            const auto cell_of = [&](const SpacedPoint& p) {
                return std::pair{static_cast<int64_t>(std::floor(p.x / largest_spacing)), static_cast<int64_t>(std::floor(p.y / largest_spacing))};
            };
            for (size_t i = 0; i < spaced_points.size(); ++i) cell[cell_of(spaced_points[i])].push_back(i);
            const double cross = tuning.dynamic_gathering.other_kind_spread;
            for (size_t i = 0; i < spaced_points.size(); ++i) {
                const auto& a = spaced_points[i];
                const auto [cx, cy] = cell_of(a);
                for (int64_t x = cx - 1; x <= cx + 1; ++x)
                    for (int64_t y = cy - 1; y <= cy + 1; ++y) {
                        const auto it = cell.find({x, y});
                        if (it == cell.end()) continue;
                        for (const auto j : it->second) {
                            if (j == i) continue;
                            const auto& b = spaced_points[j];
                            const double apart = std::hypot(a.x - b.x, a.y - b.y);
                            const bool same = a.kind == b.kind;
                            const double least = same ? a.spacing : cross * std::max(a.spacing, b.spacing);
                            require(apart >= least, std::string(same ? "two placements of one kind " : "two placements of different kinds ") +
                                                        std::to_string(apart / 100.0) + " m apart, under " + std::to_string(least / 100.0) + " m");
                            auto& nearest = same ? nearest_same_cm : nearest_other_cm;
                            nearest = nearest ? std::min(*nearest, apart) : apart;
                        }
                    }
            }
        }
        const size_t spaced_kinds = kind_number.size(), spaced_placements = spaced_points.size();
        // The retail floor (#1725, owner rule "retail or better"; live rate gather_retail_floor, on by default): with it the kinds stand what
        // retail's spawners stand -- the same boots with dynamic gathering off -- and every row its whole roll, while the rules still spread
        // them: fewer nodes than retail have a node of their own kind within 10 m. Over --retail seeds (default kDefaultRetailSeeds); one
        // boot's totals differ from another's by the rolls alone (T2 quotas +-3 % a boot), so the totals are held to kRetailTolerance.
        // Mode 2 is the floor without its spread (AOC_GATHER_FLOOR_SPREAD_OFF: the asks past the band draw uniformly, clusters follow their
        // centre past it): the spread must leave fewer T1 and T2 nodes beside one of their kind and the counts where they were.
        if (retail_seeds > 0 && tuning.dynamic_gathering.enabled) {
            aoc::live_rates::load({});  // the switch at its default, on
            constexpr size_t kModes = 3;  // retail, the floor, the floor without its spread
            using PerMode = std::array<double, kModes>;
            std::map<std::string, PerMode> per_kind, crowded_kind;  // kind -> nodes, nodes with one of their kind within 10 m
            std::map<std::string, uint8_t> tier_of_kind;
            PerMode short_rows{}, boot_ms{};
            std::map<uint64_t, std::string> name_of;
            for (const auto& spawner : index.spawners()) name_of[spawner.id] = spawner.name;
            for (size_t mode = 0; mode < kModes; ++mode)
                for (uint32_t seed = kSeed; seed < kSeed + retail_seeds; ++seed) {
                    const auto run = boot_world(seed, mode == 0 ? DynamicGathering{} : tuning.dynamic_gathering, mode != 2);
                    boot_ms[mode] += run.boot_wall_ms / retail_seeds;
                    std::map<std::string, std::vector<std::array<double, 2>>> points;
                    std::map<std::pair<std::string, uint8_t>, int64_t> placed;
                    for (const auto& c : run.changes) {
                        const auto kind = DynamicGathering::kind_of(c.spawner_name);
                        tier_of_kind[kind] = gatherable_def_resource_tier(gathering, c.def_id, [&leveling](uint64_t certification) {
                            return leveling.tier_of(certification);
                        });
                        points[kind].push_back({c.x_cm, c.y_cm});
                        per_kind[kind][mode] += 1.0;
                        ++placed[{c.spawner_name, c.rarity}];
                    }
                    for (const auto& [row, quota] : run.quotas) {
                        const auto got = placed.find({name_of.at(row.first), row.second});
                        short_rows[mode] += static_cast<double>(std::max<int64_t>(0, quota - (got == placed.end() ? 0 : got->second)));
                    }
                    for (const auto& [kind, at] : points) {
                        std::map<std::pair<int64_t, int64_t>, std::vector<size_t>> cells;  // 10 m cells
                        const auto cell = [](const std::array<double, 2>& p) {
                            return std::pair{static_cast<int64_t>(std::floor(p[0] / 1000.0)), static_cast<int64_t>(std::floor(p[1] / 1000.0))};
                        };
                        for (size_t i = 0; i < at.size(); ++i) cells[cell(at[i])].push_back(i);
                        for (size_t i = 0; i < at.size(); ++i) {
                            const auto [cx, cy] = cell(at[i]);
                            bool neighbour = false;
                            for (int64_t x = cx - 1; x <= cx + 1 && !neighbour; ++x)
                                for (int64_t y = cy - 1; y <= cy + 1 && !neighbour; ++y)
                                    if (const auto it = cells.find({x, y}); it != cells.end())
                                        for (const auto j : it->second)
                                            if (j != i && std::hypot(at[i][0] - at[j][0], at[i][1] - at[j][1]) < 1000.0) neighbour = true;
                            crowded_kind[kind][mode] += neighbour;
                        }
                    }
                }
            std::map<uint8_t, PerMode> per_tier, crowded_tier;
            for (const auto& [kind, nodes] : per_kind)
                for (size_t mode = 0; mode < kModes; ++mode) {
                    per_tier[tier_of_kind[kind]][mode] += nodes[mode] / retail_seeds;
                    crowded_tier[tier_of_kind[kind]][mode] += crowded_kind[kind][mode] / retail_seeds;
                }
            const auto share = [&](uint8_t tier, size_t mode) { return crowded_tier[tier][mode] / std::max(1.0, per_tier[tier][mode]); };
            std::cout << "retail floor over " << retail_seeds << " seeds, a boot (retail / floor / floor without spread):\n";
            for (const auto& [tier, nodes] : per_tier)
                std::cout << "  T" << int(tier) << " nodes " << nodes[0] << " / " << nodes[1] << " / " << nodes[2] << ", with one of their kind within 10 m "
                          << 100.0 * share(tier, 0) << " % / " << 100.0 * share(tier, 1) << " % / " << 100.0 * share(tier, 2) << " %\n";
            std::cout << "  nodes short of their rows' quotas " << short_rows[0] << " / " << short_rows[1] << " / " << short_rows[2]
                      << "; boot " << boot_ms[0] << " / " << boot_ms[1] << " / " << boot_ms[2] << " ms\n";
            for (const auto& [kind, crowded] : crowded_kind)
                if (crowded[2] >= 50.0 * retail_seeds)
                    std::cout << "  " << kind << ": " << crowded[0] / retail_seeds << " / " << crowded[1] / retail_seeds << " / "
                              << crowded[2] / retail_seeds << " within 10 m of their kind, of " << per_kind[kind][1] / retail_seeds << "\n";
            for (const auto& [tier, nodes] : per_tier) {
                require(nodes[1] >= (1.0 - kRetailTolerance) * nodes[0],
                        "T" + std::to_string(tier) + " stands " + std::to_string(nodes[1]) + " a boot under the retail floor, retail " + std::to_string(nodes[0]));
                require(nodes[1] >= (1.0 - kRetailTolerance) * nodes[2],
                        "T" + std::to_string(tier) + " stands " + std::to_string(nodes[1]) + " a boot with the floor's spread, " + std::to_string(nodes[2]) + " without");
            }
            double crowded_t2up[kModes]{}, nodes_t2up[kModes]{};
            for (const auto& [tier, nodes] : per_tier)
                for (size_t mode = 0; mode < kModes; ++mode)
                    if (tier >= 2) {
                        crowded_t2up[mode] += crowded_tier[tier][mode];
                        nodes_t2up[mode] += nodes[mode];
                    }
            require(crowded_t2up[1] / nodes_t2up[1] < 0.5 * crowded_t2up[0] / nodes_t2up[0], "the retail floor clusters as much as retail");
            for (const uint8_t tier : {uint8_t{1}, uint8_t{2}})
                require(share(tier, 1) < share(tier, 2), "T" + std::to_string(tier) + "'s nodes past the band clump as much with the spread as without");
            aoc::live_rates::load({{"gather_retail_floor", 0.0}});  // what follows checks the hard rules
        }
        // Spacing against none, same data and seeds, the knob changed in memory (issue #1500). One boot is one RNG stream
        // and the spacing changes it as soon as it first refuses a candidate, so a single seed differs in totals by chance
        // alone: every figure below is over --seeds seeds (default kDefaultCompareSeeds). What the spacing must not do is
        // leave a kind short: a row asked for more than the kind's room holds takes the room of the rows after it. The
        // kinds' shortfall (rolled quota, after `fill()`, less nodes placed, every row) is summed over the seeds.
        const auto has_spacing = [](const DynamicGathering& dynamic) {
            const auto spaced = [](const auto& entry) { return entry.second.spread > 0.0; };
            return std::any_of(dynamic.tiers.begin(), dynamic.tiers.end(), spaced) ||
                   std::any_of(dynamic.kinds.begin(), dynamic.kinds.end(), spaced);
        };
        if (compare_seeds > 0 && has_spacing(tuning.dynamic_gathering)) {
            auto spaced = tuning.dynamic_gathering, unspaced = tuning.dynamic_gathering;
            for (auto& entry : unspaced.tiers) entry.second.spread = 0.0;
            for (auto& entry : unspaced.kinds) entry.second.spread = 0.0;
            unspaced.other_kind_spread = 0.0;
            std::map<uint64_t, std::string> name_of;
            for (const auto& spawner : index.spawners()) name_of[spawner.id] = spawner.name;
            struct Mode {
                std::vector<double> totals, rare5, boot_ms;
                std::map<uint8_t, std::vector<double>> per_tier;
                std::map<std::string, double> short_by_kind;
            };
            std::map<bool, Mode> modes;  // spacing on -> its figures
            for (const bool on : {true, false})
                for (uint32_t seed = kSeed; seed < kSeed + compare_seeds; ++seed) {
                    const auto run = boot_world(seed, on ? spaced : unspaced);
                    auto& mode = modes[on];
                    std::map<std::pair<std::string, uint8_t>, int64_t> placed;
                    std::map<uint8_t, double> tiers;
                    size_t rare = 0;
                    for (const auto& c : run.changes) {
                        ++placed[{c.spawner_name, c.rarity}];
                        ++tiers[gatherable_def_resource_tier(gathering, c.def_id, [&leveling](uint64_t certification) {
                            return leveling.tier_of(certification);
                        })];
                        rare += c.rarity == 5;
                    }
                    mode.totals.push_back(static_cast<double>(run.changes.size()));
                    for (const auto& [tier, n] : tiers) mode.per_tier[tier].push_back(n);
                    mode.rare5.push_back(100.0 * static_cast<double>(rare) / static_cast<double>(run.changes.size()));
                    mode.boot_ms.push_back(run.boot_wall_ms);
                    for (const auto& [row, quota] : run.quotas) {
                        const auto& name = name_of.at(row.first);
                        const auto got = placed.find({name, row.second});
                        const int64_t have = got == placed.end() ? 0 : got->second;
                        mode.short_by_kind[DynamicGathering::kind_of(name)] += static_cast<double>(std::max<int64_t>(0, quota - have));
                    }
                }
            const auto mean = [](const std::vector<double>& v) {
                double sum = 0.0;
                for (const auto x : v) sum += x;
                return sum / static_cast<double>(v.size());
            };
            const auto sd = [&](const std::vector<double>& v) {
                if (v.size() < 2) return 0.0;  // one seed has no spread
                double sum = 0.0;
                for (const auto x : v) sum += (x - mean(v)) * (x - mean(v));
                return std::sqrt(sum / static_cast<double>(v.size() - 1));
            };
            const auto median = [](std::vector<double> v) {
                std::sort(v.begin(), v.end());
                return v[v.size() / 2];
            };
            for (const bool on : {true, false}) {
                const auto& mode = modes.at(on);
                std::cout << "compare spacing " << (on ? "on " : "off") << " over " << compare_seeds << " seeds: nodes "
                          << mean(mode.totals) << " +- " << sd(mode.totals);
                for (const auto& [tier, per_seed] : mode.per_tier) std::cout << ", T" << int(tier) << " " << mean(per_seed) << " +- " << sd(per_seed);
                std::cout << ", rarity 5 " << mean(mode.rare5) << " % +- " << sd(mode.rare5) << ", boot median "
                          << median(mode.boot_ms) << " ms\n";
            }
            std::vector<std::pair<double, std::string>> worst;  // shortfall with the spacing, per kind, largest first
            for (const auto& [kind, on_short] : modes.at(true).short_by_kind) worst.push_back({-on_short, kind});
            std::sort(worst.begin(), worst.end());
            std::cout << "compare short nodes over the seeds, spacing on / off, the five kinds shortest with it:";
            for (size_t i = 0; i < std::min<size_t>(5, worst.size()); ++i)
                std::cout << "  " << worst[i].second << " " << -worst[i].first << " / " << modes.at(false).short_by_kind[worst[i].second];
            std::cout << "\n";
            for (const auto& [kind, on_short] : modes.at(true).short_by_kind) {
                const double off_short = modes.at(false).short_by_kind[kind];
                require(on_short <= off_short * (1.0 + kShortTolerance) + kShortSlackPerSeed * compare_seeds,
                        kind + " falls short by " + std::to_string(on_short) + " with the spacing against " +
                            std::to_string(off_short) + " without it");
            }
        }
        // The operator's table, and how honest the room estimate is (issue #1500; `--saturate N`, not part of the default run:
        // it saturates the shipped map once per variant and seed). Every banded spawner of the map places its rows with a quota
        // far above what the bands hold (`kHugeQuotaScale`), in the server's own classes and order (kinds by name), so
        // what each kind stands is what the room lets it: the nodes the world can hold, the share of (kind, place) cells that
        // reach their band's min and max, and per kind the nodes placed over the room `share` counted for it (`capacity()`):
        // a ratio under 1 is a room the placement did not reach, over 1 cannot happen (the room bounds the band). Plain node
        // level, wilderness.
        if (saturate_seeds > 0) {
            struct KindInfo {
                uint8_t tier = 0;
                const DynamicGathering::Band* band = nullptr;
                std::vector<size_t> spawners;
                std::vector<GatherableWeightedEntry> entries;
                std::set<uint32_t> pool;
            };
            std::map<std::string, KindInfo> kinds_info;
            for (size_t i = 0; i < index.spawners().size(); ++i) {
                const auto& def = index.spawners()[i];
                if (!std::any_of(def.gatherable_actor_def_ids.begin(), def.gatherable_actor_def_ids.end(),
                                 [&](const auto& d) { return pids.find(d.id) != nullptr; }))
                    continue;
                auto& info = kinds_info[DynamicGathering::kind_of(def.name)];
                for (const auto& d : def.gatherable_actor_def_ids)
                    if (!info.tier)
                        info.tier = gatherable_def_resource_tier(gathering, d.id, [&leveling](uint64_t certification) {
                            return leveling.tier_of(certification);
                        });
                info.spawners.push_back(i);
                info.entries.insert(info.entries.end(), def.weighted_location_tags.begin(), def.weighted_location_tags.end());
            }
            for (auto it = kinds_info.begin(); it != kinds_info.end();) {
                it->second.band = tuning.dynamic_gathering.band_for(it->first, it->second.tier);
                if (!it->second.band) { it = kinds_info.erase(it); continue; }
                for (const auto& entry : it->second.entries)
                    for (const auto id : index.candidates(entry.candidate_list_index)) it->second.pool.insert(id);
                ++it;
            }
            struct Variant {
                const char* label;
                bool spaced, cross;
                double live;
                bool metropolis;  // every settlement at the highest node level: the bands x the tier's multiplier
            };
            const std::vector<Variant> variants{{"no spacing", false, false, 1.0, false}, {"spread, no cross rule", true, false, 1.0, false},
                                                {"shipped, live 0.5", true, true, 0.5, false}, {"shipped, live 1", true, true, 1.0, false},
                                                {"shipped, live 1.5", true, true, 1.5, false}, {"shipped, live 2", true, true, 2.0, false},
                                                {"no spacing, Metropolis", false, false, 1.0, true}, {"shipped, Metropolis", true, true, 1.0, true}};
            const std::vector<uint8_t> top_level(index.instances().size(), static_cast<uint8_t>(kNodeLevelCount - 1));
            const auto cell_of = [&](uint32_t id) {
                return std::pair{static_cast<int64_t>(std::floor(index.instance(id).x_cm / tuning.dynamic_gathering.place_cm)),
                                 static_cast<int64_t>(std::floor(index.instance(id).y_cm / tuning.dynamic_gathering.place_cm))};
            };
            std::map<std::string, std::vector<double>> ratio_by_kind, plain_ratio_by_kind;  // the shipped variant's and the unspaced one's, per seed
            for (const auto& variant : variants) {
                std::map<uint8_t, std::vector<double>> nodes_by_tier, at_min, at_max;
                for (uint32_t seed = kSeed; seed < kSeed + saturate_seeds; ++seed) {
                    const auto nodes = variant.cross ? std::make_shared<DynamicGatheringNodes>(tuning.dynamic_gathering.place_cm,
                                                                                               tuning.dynamic_gathering.other_kind_spread)
                                                     : nullptr;
                    std::set<uint32_t> occupied;
                    std::map<std::string, std::shared_ptr<DynamicGatheringKind>> kinds;
                    std::vector<DynamicGatheringKind*> all;
                    for (const auto& [name, info] : kinds_info) {
                        kinds[name] = std::make_shared<DynamicGatheringKind>(
                            index, DynamicGatheringKind::Rule{tuning.dynamic_gathering.place_cm, info.band->min, info.band->max,
                                                              variant.spaced ? tuning.dynamic_gathering.spread_of(name, info.tier) : 0.0},
                            info.entries, 1.0, nodes);
                        if (variant.metropolis) {
                            const GatherablePlacementBias bias{&top_level, tuning.node_level_spawn_bonus.multipliers(info.tier)};
                            kinds[name]->set_scale([bias](uint32_t id) { return bias.of(id); }, variant.live);
                        } else {
                            kinds[name]->set_scale(nullptr, variant.live);
                        }
                        all.push_back(kinds[name].get());
                    }
                    DynamicGatheringKind::share(all);
                    std::vector<std::unique_ptr<GatherableSpawner>> spawners;
                    std::map<std::string, std::vector<const GatherableSpawner*>> of_kind;
                    for (const auto& [name, info] : kinds_info)
                        for (const auto i : info.spawners) {
                            spawners.push_back(std::make_unique<GatherableSpawner>(index, index.spawners()[i], occupied));
                            spawners.back()->set_kind(kinds[name]);
                            of_kind[name].push_back(spawners.back().get());
                        }
                    std::mt19937 gen(seed);
                    for (auto& spawner : spawners)
                        for (const auto& row : spawner->def().rarity_rows)
                            spawner->evaluate_row(gen, row.rarity, kHugeQuotaScale, [&pids](uint64_t id) { return pids.find(id) != nullptr; });
                    std::map<uint8_t, double> nodes_of_tier, cells, reach_min, reach_max;
                    for (const auto& [name, info] : kinds_info) {
                        std::map<std::pair<int64_t, int64_t>, size_t> held;
                        size_t placed = 0;
                        for (const auto* spawner : of_kind[name])
                            for (const auto& node : spawner->standing()) { ++held[cell_of(node.instance_id)]; ++placed; }
                        std::set<std::pair<int64_t, int64_t>> places;
                        for (const auto id : info.pool) places.insert(cell_of(id));
                        for (const auto& place : places) {
                            const size_t n = held.contains(place) ? held.at(place) : 0;
                            // The band at the variant's level (x the tier's multiplier at a Metropolis, rounded as the kind does).
                            const double scale = variant.metropolis ? tuning.node_level_spawn_bonus.multipliers(info.tier)[kNodeLevelCount - 1] : 1.0;
                            cells[info.tier] += 1.0;
                            reach_min[info.tier] += n >= static_cast<size_t>(std::llround(static_cast<double>(info.band->min) * scale));
                            reach_max[info.tier] += n >= static_cast<size_t>(std::llround(static_cast<double>(info.band->max) * scale));
                        }
                        nodes_of_tier[info.tier] += static_cast<double>(placed);
                        if (kinds[name]->capacity() > 0) {
                            const double ratio = static_cast<double>(placed) / static_cast<double>(kinds[name]->capacity());
                            if (variant.spaced && variant.cross && variant.live == 1.0) ratio_by_kind[name].push_back(ratio);
                            if (!variant.spaced) plain_ratio_by_kind[name].push_back(ratio);
                        }
                    }
                    for (const uint8_t tier : {2, 3}) {
                        nodes_by_tier[tier].push_back(nodes_of_tier[tier]);
                        at_min[tier].push_back(100.0 * reach_min[tier] / cells[tier]);
                        at_max[tier].push_back(100.0 * reach_max[tier] / cells[tier]);
                    }
                }
                std::cout << "saturate " << variant.label << " over " << saturate_seeds << " seeds:";
                for (const uint8_t tier : {2, 3}) {
                    const auto mean = [](const std::vector<double>& v) { double sum = 0.0; for (const auto x : v) sum += x; return sum / static_cast<double>(v.size()); };
                    std::cout << "  T" << int(tier) << " nodes " << mean(nodes_by_tier[tier]) << ", cells at min " << mean(at_min[tier])
                              << " %, at max " << mean(at_max[tier]) << " %";
                }
                std::cout << "\n";
            }
            // Per spaced kind: the ratio with the spacing over the same kind's without it (the share of the room a kind's
            // rows lose to the pool other kinds take is in both; what is left is the spacing's estimate), lowest first.
            std::vector<std::pair<double, std::string>> ratios;
            std::map<std::string, std::pair<double, double>> shown;
            const auto mean_of = [](const std::vector<double>& v) { double sum = 0.0; for (const auto x : v) sum += x; return sum / static_cast<double>(v.size()); };
            for (const auto& [name, per_seed] : ratio_by_kind) {
                if (tuning.dynamic_gathering.spread_of(name, kinds_info.at(name).tier) <= 0.0 || !plain_ratio_by_kind.contains(name)) continue;
                shown[name] = {mean_of(per_seed), mean_of(plain_ratio_by_kind.at(name))};
                ratios.push_back({shown[name].first / std::max(shown[name].second, 1e-9), name});
            }
            std::sort(ratios.begin(), ratios.end());
            std::cout << "saturate spaced kinds, nodes placed over the room estimate (spaced / unspaced), lowest first:";
            for (size_t i = 0; i < std::min<size_t>(8, ratios.size()); ++i)
                std::cout << "  " << ratios[i].second << " " << shown[ratios[i].second].first << " / " << shown[ratios[i].second].second;
            std::cout << "\n";
        }
        Json tier_totals = Json::object();
        for (const auto& [tier, n] : nodes_per_tier) tier_totals["T" + std::to_string(tier)] = n;
        std::vector<std::string> not_observed;
        for (const auto& id : inventory) if (!counts.contains(id)) not_observed.push_back(id);
        const auto& stats = index.stats();
        Json metadata{{"evidence", "OBSERVED DIAGNOSTIC RARE SERVICE"}, {"synthetic_seed_not_retail", kSeed},
            {"boot_time", kBootTime}, {"scenario", scenario}, {"map", kMap}, {"all_settlements_level", node_level},
            {"settlements", listed}, {"settlement_zones", zones.size()}, {"zoi_mode", zoi_mode},
            {"painted_unknown_or_default_zoi_still_uses_box_fallback", true}, {"quota_scale", scale},
            {"tuning", tuning_document}, {"repo_root", root.generic_string()}, {"instances", index.instances().size()},
            {"spawners", index.spawners().size()}, {"overlap_instances", stats.overlap_instance_count},
            {"foreign_boxes_filtered", stats.foreign_box_count}, {"observed_adds", changes.size()},
            {"resource_csv_scope", "observed GUID rows only; omitted means NOT OBSERVED, not zero whole-world instances"},
            {"design_foliage_resource_guids", inventory}, {"design_inventory_not_observed", not_observed},
            {"unresolved_design_foliage_record_ids", unresolved_foliage_links}, {"unresolved_observed_actor_defs", unresolved_observed_defs},
            {"fixed_foliage_counted", false}, {"in_memory_row_store_attached", true}, {"database_or_threads_used", false},
            {"banded_kind_places", banded_places}, {"most_of_one_kind_in_one_place", fullest},
            {"spaced_kinds", spaced_kinds}, {"spaced_placements", spaced_placements},
            {"nearest_two_of_one_spaced_kind_cm", nearest_same_cm ? Json(*nearest_same_cm) : Json(nullptr)},
            {"nearest_two_of_different_spaced_kinds_cm", nearest_other_cm ? Json(*nearest_other_cm) : Json(nullptr)},
            {"nodes_total", changes.size()}, {"nodes_per_resource_tier", tier_totals}, {"rarity5_nodes", rarity5_nodes}
            };
#ifdef _MSC_VER
        metadata["msvc_version"] = _MSC_VER;
#else
        metadata["compiler"] = __VERSION__;
#endif
        if (output) {
            placements.close();
            require(placements.good(), "failed writing placement evidence");
            std::ofstream csv(*output), meta(output->string() + ".meta.json");
            require(csv.good() && meta.good(), "cannot open CSV/metadata output");
            csv << "resource_id,placed_instances\n";
            for (const auto& [id, n] : counts) csv << id << ',' << n << '\n';
            meta << metadata.dump(2) << '\n';
            csv.close(); meta.close();
            require(csv.good() && meta.good(), "failed writing CSV/metadata");
        }
        std::cout << "boot wall time of the main run (not in the evidence, it differs run to run): " << boot_wall_ms << " ms\n";
        std::cout << metadata.dump(2) << "\nOBSERVED DIAGNOSTIC RARE SERVICE (not fixed foliage)\nresource_id,placed_instances\n";
        for (const auto& [id, n] : counts) std::cout << id << ',' << n << '\n';
        std::cout << "test_gathering_spawn_coverage: ok\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "test_gathering_spawn_coverage: " << e.what() << '\n';
        return 1;
    }
}
