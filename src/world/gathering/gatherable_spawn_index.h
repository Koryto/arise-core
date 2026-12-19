#pragma once
// Stage 2 of rare gatherable spawns, layer L2: a static index over every
// placed foliage instance in the world, plus the spawner records that pick
// among them. Every placement rule here -- what a tag mask is, which
// instances match a spawner's weighted entry, the 25 600 cm grid -- is OUR
// rule on retail data: no client code reads placement, tags, weights or
// quantities (docs/gathering-wire.md "What the client knows about
// spawning" -- the state chain `FGatherableSpawnerFrequencyData`/
// `FRandomGatherableInstanceData` is reflection only, no client function
// places a node; `GetGatherableSpawnMinQuantity`/`GetGatherableSpawnMaxQuantity`
// are the client's only two readers of this data and neither is a placement
// decision). What *is* retail-derived: the spawner records themselves
// (design/gatherable-spawners.json), the tag layers
// (design/gatherable-spawn-tags.json) and the instance placement
// (design/foliage-instances.json) -- how a spawn actually matches an
// instance against a spawner's tags is inference
// (docs/gathering-wire.md "The model stage 2 builds on"), confirmed against
// the 3 captured rare-node takeovers test_gatherable_spawn_index.cpp pins.
//
// An instance's own tag mask is the union of three layers (docs/gathering-
// wire.md "Where the location tags live"):
//   - species: every SpawnTags-bearing growth state its species
//     (design/gathering-records.json foliage_data) has, unioned;
//   - region: every tagged ZOI box (design/gatherable-spawn-tags.json
//     zois) whose XY contains the instance, z ignored;
//   - instance: its own sparse location tags
//     (design/foliage-instances.json, FoliageInstancePositionCatalog).
// Any tag no spawner ever references (weighted_location_tags or the
// record-level location_tags) is dropped -- never given a bit.
//
// Declarations only below: every non-trivial body lives in
// gatherable_spawn_index.cpp, so a change to the load/build/query logic
// recompiles that one translation unit, not every TU that includes this
// header. Plain-data nested types and single-expression accessors stay
// inline.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world {

// Forward-declared, not included: `load` below only ever takes these three
// by const reference and forwards them straight into `load_impl` (the .cpp,
// which does include their real headers) -- GameServer's own DesignLibrary
// already owns one of each (design_library.h), and this header staying
// light is the same "declarations only" reason the file's own header
// comment already gives for everything else here.
class GatheringCatalog;
class FoliageCellCatalog;
class FoliageInstancePositionCatalog;

// Enough to find a placed FISMC instance again: a component-table index
// plus the OriginalInstanceIndex within it ("a compact ref... e.g. a
// component table index + key" -- the stage 2 plan). Not itself the
// species, position or tags -- `GatherableSpawnIndex::instance`/`component`
// resolve those.
struct GatherableInstanceRef {
    uint32_t component_index = 0;
    int32_t instance_key = 0;
};

// The (FoliageName#number, UUID name#number) identity
// `GatherableInstanceRef::component_index` points into -- enough for a
// caller to re-open the real `FoliageCellCatalog` component
// (`find_component`) once it decides to place or replace a node there.
struct GatherableComponentRef {
    std::string foliage_name;
    int32_t foliage_name_number = 0;
    std::string uuid_name;
    int32_t uuid_number = 0;

    // The one ordering/equality this ref needs -- a `std::map` key (this
    // index's own component-identity lookups below, replacing the private
    // `IdentityKey` that used to duplicate exactly this) and, once this
    // exists, the net layer's own foliage-component index
    // (net/game_server/foliage_cells.inl), which today keeps its own
    // identical-by-hand key for the same four fields.
    auto operator<=>(const GatherableComponentRef&) const = default;
    bool operator==(const GatherableComponentRef&) const = default;
};

// Sibling co-located foliage instance sharing exact (x, y) with a kept instance.
struct GatherableSibling {
    GatherableComponentRef component_ref;
    int32_t instance_key = 0;
};

// One of the world's placed foliage instances (568 534 in the whole-world
// export), flattened for fast candidate scans: its own ref, world position,
// and a bitmask over the tags any live spawner actually uses.
struct GatherableInstance {
    GatherableInstanceRef ref;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    uint32_t tags_mask = 0;
    std::vector<GatherableSibling> siblings;
};

// One `FRarityGatherableSpawnerDef` row (design/gatherable-spawners.json,
// docs/gathering-wire.md "Spawner records, exported"). `rarity` is the
// row's own EItemRarity key (0 Common..5 Legendary) -- patch 0.15.6 removed
// pre-determined node rarity and this server's own gathering-quality
// formula never reads a node's rarity through this path
// (docs/gathering-wire.md "The evaluator"), so `rarity` is kept only as a
// label for the tuning layer's `GatheringTuning::raise_quality`, never
// rolled against the loot table itself.
struct GatherableRarityRow {
    uint8_t rarity = 0;
    int32_t qty_min = 0, qty_max = 0;
    double freq_min_s = 0, freq_max_s = 0;
    double cluster_min = 0, cluster_max = 0;
    double radius_min_cm = 0, radius_max_cm = 0;
    // The most this row may place: its fair share of every candidate pool
    // it draws on, set by `GatherableSpawnIndex::build`. Several rows share
    // one pool (docs/gathering-wire.md "Fair share of a pool"), and a pool
    // smaller than their quotas together used to fill first-come, starving
    // whichever row was evaluated last; each row's share of a pool its rows
    // together overrun is the pool's size times the row's qty_max over every
    // row's qty_max on it, rounded down. At quota scale 1
    // (`GatherableSpawnIndex::pool_share`). Unset (the max) for a row
    // build() never saw.
    size_t pool_share = static_cast<size_t>(-1);
};

// One `FWeightedLocationTags` entry (docs/gathering-wire.md "Spawner
// records, exported": "Weight is 1.0 on 115 rows, 0.0 on 38 and 1000.0 on
// 4"). `candidate_list_index` is shared with every other entry across
// every spawner whose (tags_mask, exclusion_tags_mask) pair is identical
// (`GatherableSpawnIndex::candidates`) -- of the 104 raw entries across the
// 69 live spawners, only 33 distinct pairs exist, so each pool is computed
// once, not once per spawner.
struct GatherableWeightedEntry {
    double weight = 0.0;
    uint32_t tags_mask = 0;
    uint32_t exclusion_tags_mask = 0;
    size_t candidate_list_index = 0;

    // Every required tag present, every excluded tag absent -- the one test
    // an instance's own tags_mask must pass to belong to this entry, shared
    // by the candidate-pool build below and a cluster's own member filter
    // (world/gatherable_spawner.cpp place_cluster), which used to each
    // spell this bitmask test out by hand.
    bool matches(uint32_t mask) const { return (mask & tags_mask) == tags_mask && (mask & exclusion_tags_mask) == 0; }
};

struct GatherableActorDefRef {
    uint64_t id = 0;
    std::string name;
};

// One `FRandomGatherableSpawnersDefRecordBase` (docs/gathering-wire.md
// "Spawner records, exported") -- only the fields stage 2's placement rule
// reads. `location_tags` (the record-level field) is deliberately not
// modelled: only the date palm spawner has one, and matching only ever
// reads `weighted_location_tags` (the stage 2 plan, "Ignore location_tags").
struct GatherableSpawnerDef {
    // The design record's own guid -- the JSON map key in
    // design/gatherable-spawners.json (e.g. "0x5429e633abb9002f" for
    // Stone_Slate_Large), parsed the same way this file's own loader already
    // parses every other hex id (gatherable_spawn_index.cpp). Layer L7's own
    // persistence (storage/postgres/gatherable_spawn_store.h) is the only
    // reader: a saved row's own `spawner_id` matches back against this on a
    // restart, since `name` is unique among the 69 live spawners today
    // (checked against the live export) but is not itself a stable identity
    // retail ever promises.
    uint64_t id = 0;
    std::string name;
    std::vector<GatherableActorDefRef> gatherable_actor_def_ids;
    std::vector<GatherableRarityRow> rarity_rows;    // sorted by rarity, ascending
    std::vector<GatherableWeightedEntry> weighted_location_tags;
    // The entries `drop_hosted_spawners` took out because the kind's own foliage hosts their pools. Where a kept
    // pool overlaps one of them (an instance in two regions' boxes), the spawner places nothing: that instance may be
    // the kind's own foliage.
    std::vector<GatherableWeightedEntry> hosted_entries;
};

// `def`'s own row for `rarity`, or null when it has none -- the one lookup
// both `GatherableSpawner` (its own row-scoped evaluation) and
// `GatherableSpawnService` (its own row timers, net/gathering/
// gatherable_spawns.cpp) used to each walk `rarity_rows` by hand for.
const GatherableRarityRow* find_row(const GatherableSpawnerDef& def, uint8_t rarity);

// Stats from one `GatherableSpawnIndex::load` call -- a plain, namespace-
// scope struct (not nested in the class) so `build`'s own `GatherableSpawnIndexStats stats
// = {}` default argument stays a complete type at the point the class
// declares it; GCC otherwise rejects an aggregate default argument of a
// still-incomplete enclosing class's own nested type.
struct GatherableSpawnIndexStats {
    size_t spawner_record_count = 0;           // 97, live and dead (design/gatherable-spawners.json)
    size_t zoi_count = 0;                       // 78
    size_t zoi_box_count = 0;                   // 63
    size_t zoi_tagged_count = 0;                 // 56
    size_t foliage_state_tag_count = 0;          // 273
    size_t species_tag_disagreement_count = 0;   // a species whose growth states resolve different SpawnTags
    size_t tagged_instance_count = 0;             // instances with their own location tag(s)
    size_t overlap_instance_count = 0;            // instances inside two or more ZOI boxes
    size_t foreign_box_count = 0;                 // boxes an instance stands in whose biome is not the painted ZOI's
};

class GatherableSpawnIndex {
public:
    // The real pipeline: spawners_path/spawn_tags_path are this index's own
    // files (design/gatherable-spawners.json, design/gatherable-spawn-
    // tags.json -- nothing else reads them), each read once; the other
    // three design-data files -- gathering-records.json, foliage-cells.json,
    // foliage-instances.json -- are handed in already loaded, since
    // DesignLibrary (net/design_library.h) already owns one copy of each
    // and re-parsing its own ~31.5 MB here every time this index rebuilds
    // was the whole cost `load` used to carry
    // (docs/gathering-wire.md "Stage 2: the spawn worker"). The caller
    // (net::GatherableSpawnService::load) keeps `gathering_catalog`/`cells`/
    // `instances` alive for as long as the index itself: only this call's
    // own read of them, not a copy, survives past `load`.
    //
    // `painted_zoi` is the ZOI the area map paints at a point (CreatureLootCatalog::zone_at's zoi_id, 0 none). A ZOI's
    // box is only the bounding box of its voxels, so neighbouring boxes overlap: an instance takes the region tags of
    // the boxes whose biome is the painted ZOI's, none of another biome's -- Halcyon's western edge lies in
    // Windansea's box too, and took TurquoiseSea with it, which spawned the tropics' Elephant Ear and Dracaena in the
    // Riverlands (player bug report 2026-10-12); the Eastern Anvils Harbor, a ZOI with no box of its own, took
    // TurquoiseSea trees the same way. Without it, or painted in no ZOI or a Default one (the oceans), every box lends
    // its tags as before.
    using PaintedZoi = std::function<uint64_t(double x, double y, double z)>;
    static GatherableSpawnIndex load(const std::filesystem::path& spawners_path,
                                      const std::filesystem::path& spawn_tags_path,
                                      const GatheringCatalog& gathering_catalog, const FoliageCellCatalog& cells,
                                      const FoliageInstancePositionCatalog& instances,
                                      const PaintedZoi& painted_zoi = {});

    // Direct construction from already-resolved data (tags already reduced
    // to bitmasks of the caller's own choosing) -- what a synthetic-index
    // test builds its own small worlds with, bypassing the JSON pipeline
    // and its tag vocabulary entirely. `load` itself ends by calling this.
    static GatherableSpawnIndex build(std::vector<GatherableComponentRef> components,
                                       std::vector<GatherableInstance> instances,
                                       std::vector<GatherableSpawnerDef> spawners, GatherableSpawnIndexStats stats = {});

    const std::vector<GatherableSpawnerDef>& spawners() const { return spawners_; }
    const GatherableSpawnerDef* find_spawner(std::string_view name) const;

    const std::vector<GatherableInstance>& instances() const { return instances_; }
    const GatherableInstance& instance(uint32_t id) const { return instances_.at(id); }
    const GatherableComponentRef& component(uint32_t component_index) const { return components_.at(component_index); }

    // Every instance matching one distinct (tags, exclusion_tags) pair --
    // `GatherableWeightedEntry::candidate_list_index` indexes this.
    const std::vector<uint32_t>& candidates(size_t candidate_list_index) const;
    size_t candidate_list_count() const { return candidate_lists_.size(); }

    // Every instance within radius_cm of (x_cm, y_cm), 2D only -- z is
    // ignored, matching the ZOI region-box test below -- via the 25 600 cm
    // grid, exact-distance-filtered rather than just the covering cells.
    std::vector<uint32_t> nearby(double x_cm, double y_cm, double radius_cm) const;

    const GatherableSpawnIndexStats& stats() const { return stats_; }

    // Which interactions the species standing on each component can pay -- the interaction of its painted state alone
    // (GatheringCatalog::painted_interaction), the one state a harvest of an untouched instance names. `load` fills it; a
    // synthetic index leaves it empty and then no instance hosts anything.
    void set_component_interactions(std::vector<std::vector<uint64_t>> by_component) {
        component_interactions_ = std::move(by_component);
    }
    // Whether the species of instance `instance_id` pays `interaction_id`.
    bool hosts(uint32_t instance_id, uint64_t interaction_id) const;

    // Whether a rare standing on each component's instances leans with the landscape (world/gathering/ground_lean.h
    // host_leans_with_ground of the component's species). `load` fills it; a synthetic index leaves it empty and then
    // every rare stands upright.
    void set_component_leans(std::vector<uint8_t> by_component) { component_leans_ = std::move(by_component); }
    // Whether the rare standing on instance `instance_id` leans with the landscape under it.
    bool leans_with_ground(uint32_t instance_id) const;

    // Static rarity is dead since retail 0.18 (docs/gathering-wire.md "Rares as foliage"): a spawner with no rarity-0 row
    // whose kind stands as foliage in its own pools -- some instance there hosts a def of it (`hosts`) -- is a marker with no
    // loot effect, so it leaves the index. A foliage kind with no host in its pools stays (it adds real nodes where no
    // foliage of its species stands), and so does a spawner-only kind. `interaction_of(def_id)` is the def's interaction,
    // `has_pid(def_id)` the defs the spawner may place at all. Pool shares are assigned again over what is left, so a
    // dropped spawner no longer takes a share. Returns how many were dropped and the names of the hostless foliage kinds.
    // A spawner with a host in some of its location entries' pools and none in others keeps the hostless ones alone,
    // its quotas scaled by the weight they kept (`trimmed`): the basalt spawners name Stone+Riverlands, where basalt
    // foliage stands, and Stone+Anvils, where none does, and dropping them whole left the Anvils without basalt.
    // The share of a pool's candidates that must be a kind's own foliage for the pool to host it (drop_hosted_spawners).
    static constexpr double kHostedShare = 0.01;
    struct HostedSpawners {
        size_t dropped = 0;
        std::vector<std::string> hostless;
        std::vector<std::string> trimmed;
    };
    HostedSpawners drop_hosted_spawners(const std::function<bool(uint64_t)>& has_pid,
                                         const std::function<uint64_t(uint64_t)>& interaction_of);

    // The most `row` of `spawner` may place when every rolled quota is
    // scaled by `quota_scale` (`rare_spawn_quota_scale`): from each pool it
    // can draw on, its whole scaled ask while every row's scaled ask
    // together fits the pool, and its share of the pool, rounded down, once
    // they overrun it -- never above its scaled ask. `pool_share` on the row
    // is this at scale 1. The max for a row whose pools this index never
    // counted.
    size_t pool_share(const GatherableSpawnerDef& spawner, const GatherableRarityRow& row, double quota_scale) const;

    // Logs one line naming the pools whose rows together ask for more than the pool holds. Called once the index's
    // spawners are final (after `drop_hosted_spawners`), so the line names only spawners that run.
    void log_oversubscribed_pools() const;

private:
    // A missing file reads as an empty object -- `.value(key, default)`
    // only works on an object (it throws on JSON null, the default-
    // constructed value), so this keeps every section's own `.value()` call
    // below a graceful "not found" instead of a throw for the ordinary
    // "this file isn't deployed yet" case. A malformed-but-present file
    // still throws from `input >> document`, caught by `load`'s own
    // try/catch same as any other parse failure here.
    static nlohmann::json read_json(const std::filesystem::path& path);

    // Sets every row's `pool_share` (GatherableRarityRow) once the candidate
    // lists exist.
    static void assign_pool_shares(GatherableSpawnIndex& index);

    static GatherableSpawnIndex load_impl(const std::filesystem::path& spawners_path,
                                           const std::filesystem::path& spawn_tags_path,
                                           const GatheringCatalog& gathering_catalog, const FoliageCellCatalog& cells,
                                           const FoliageInstancePositionCatalog& instances_catalog,
                                           const PaintedZoi& painted_zoi);

    std::vector<GatherableComponentRef> components_;
    std::vector<GatherableInstance> instances_;
    std::vector<GatherableSpawnerDef> spawners_;
    std::vector<std::vector<uint32_t>> candidate_lists_;
    std::vector<std::vector<uint64_t>> component_interactions_;  // per component, ascending: `hosts`
    std::vector<uint8_t> component_leans_;                        // per component, 1 = leans: `leans_with_ground`
    std::vector<double> pool_demand_;   // every row's qty_max on each candidate list, summed (`assign_pool_shares`)
    std::map<std::pair<int32_t, int32_t>, std::vector<uint32_t>> grid_;
    GatherableSpawnIndexStats stats_;
};

}  // namespace aoc::world
