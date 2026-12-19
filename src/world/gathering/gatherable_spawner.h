#pragma once
// Stage 2 of rare gatherable spawns, layer L3: one spawner's own runtime
// placement -- which instances stand a node right now, and the rules that
// retire, roll and cluster them. Pure world logic on top of the static
// `GatherableSpawnIndex` (L2): no wire code, no net/ include, no global
// state, and not thread-aware itself -- this class is meant to be driven
// from a dedicated worker thread (a later layer) that owns the actual
// timers and calls in.
//
// One evaluation timer per (spawner, rarity row), not one per spawner:
// retail's own persistence keeps `FGatherableSpawnerFrequencyData::
// RaritySpawnRemaining`, a `TMap<EItemRarity, FGatherableSpawnerRarityFrequencyData
// {double TimeRemaining; TMap<FGuid, FRandomGatherableInstanceData> SpawnInstances}>`
// (`client type layout,32227-32233`) -- one
// `TimeRemaining` per rarity, each with its own `SpawnInstances`. So
// `evaluate_row` below takes a rarity and only ever retires/re-places that
// row's own standing nodes; every other row's nodes are untouched. Each row
// draws its own timer from U[freq_min_s, freq_max_s] and, to avoid every
// row of every spawner firing together at boot, starts at a random point
// within its own first interval -- both the caller's job (the worker thread
// layer), not this class's.
//
// Every rule here is OUR rule on retail data, the same as L2's own header
// says -- retail's own client never decides where a node goes
// (docs/gathering-wire.md "What the client knows about spawning"); what is
// retail-derived is only the numbers each row rolls between
// (design/gatherable-spawners.json, "Spawner records, exported").
//
// The RNG is always caller-owned (`std::mt19937&`), never seeded here, so a
// test reproduces a run bit for bit.
//
// Declarations only below: every non-trivial body lives in
// gatherable_spawner.cpp, so a change to the evaluation/placement logic
// recompiles that one translation unit, not every TU that includes this
// header. Plain-data nested types and single-expression accessors stay
// inline.
#include "features/live_rates/data/live_rates.h"
#include "world/gathering/dynamic_gathering.h"
#include "world/gathering/gatherable_spawn_index.h"
#include "world/gathering/node_spawn_zones.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::world {

// Forward-declared, not included: `gatherable_def_timing` below only ever
// takes this by const reference -- GatherableActorDefTiming/harvest_timing
// themselves still take no GatheringCatalog at all, so both stay usable
// from a synthetic test with no design-data file (the reason this header
// used to give for the whole file); `gatherable_def_timing` is the one
// extra hop for a caller that already has a catalog and a def_id.
class GatheringCatalog;

// The two source numbers `harvest_timing` needs for one GatherableActorDef
// (design/gathering-records.json, docs/gathering-wire.md "The oak's own
// record"/"Spawner records, exported").
struct GatherableActorDefTiming {
    double empty_duration_s = 0.0;
    double override_respawn_duration_s = 0.0;
};

struct HarvestTiming {
    double removal_delay_s = 0.0;
    double replacement_delay_s = 0.0;
};

// Harvest-timing helper, used by both `GatherableSpawner::replace` below and
// GM-mode nodes later (a GatherableActor is not the foliage/945 path, so it
// does not go through `FoliageComponentState`'s own respawn_at -- both need
// the same two numbers turned into delays):
//   - removal delay: the def's own `empty_duration` -- how long a harvested
//     node stays gone before it can even be considered for replacement
//     (willow 300 s, flax 1800 s, slate and rividium 5700 s);
//   - replacement delay: the def's own `override_respawn_duration` when > 0
//     (14 400 s for trees), else the removal delay (the ores read 0 --
//     "no override", not "instant", docs/gathering-wire.md "Spawner
//     records, exported");
//   - when the removal delay is 0 or missing, it is raised to match the
//     (possibly overridden) replacement delay instead -- a node with no
//     empty_duration of its own still waits for its replacement rather than
//     vanishing and refilling in the same instant.
// `override_seconds`, when given, replaces BOTH computed delays outright --
// the net layer's own AOC_GATHERABLE_RESPAWN_SECONDS, read there and passed
// in (docs/gathering-wire.md "Two-phase timing": "AOC_GATHERABLE_RESPAWN_SECONDS
// overrides both delays"); this function never reads an env var itself.
inline HarvestTiming harvest_timing(const GatherableActorDefTiming& def,
                                     std::optional<double> override_seconds = std::nullopt) {
    if (override_seconds) return {*override_seconds, *override_seconds};
    HarvestTiming timing;
    timing.replacement_delay_s =
        def.override_respawn_duration_s > 0.0 ? def.override_respawn_duration_s : def.empty_duration_s;
    timing.removal_delay_s = def.empty_duration_s > 0.0 ? def.empty_duration_s : timing.replacement_delay_s;
    // The operator's live harvest_respawn factor (features/live_rates); `override_seconds` (AOC_GATHERABLE_RESPAWN_SECONDS), returned above, stays absolute.
    const double live = live_rates::factor(live_rates::Rate::HarvestRespawn);
    timing.replacement_delay_s *= live;
    timing.removal_delay_s *= live;
    return timing;
}

// def_id -> the two numbers harvest_timing() itself needs, read from a
// GatheringCatalog (`catalog.foliage_data(def->foliage_data_id)->
// empty_duration` and `def->override_respawn_duration`) -- the one lookup
// both the net layer's own spawn worker (net/gathering/gatherable_spawns.cpp)
// and a GM-placed node need alike. A def_id the catalog does not resolve, or
// one with no foliage_data_id, answers {0, 0} -- harvest_timing() already
// treats an all-zero GatherableActorDefTiming as "both delays default to
// 0", the same as any other def with no override and no empty_duration.
GatherableActorDefTiming gatherable_def_timing(const GatheringCatalog& catalog, uint64_t def_id);

// def_id -> the resource tier players name it by: its interaction's own
// certification tier counted from 1 (Novice = T1, Apprentice = T2,
// Journeyman = T3; design/gathering-records.json "certification_id",
// design/profession-certifications.json "tier"). `certification_tier` is
// LevelingCatalog::tier_of, handed in so this library needs no leveling
// catalog of its own. 0 when the def, its interaction or the certification
// does not resolve.
uint8_t gatherable_def_resource_tier(const GatheringCatalog& catalog, uint64_t def_id,
                                      const std::function<std::optional<int>(uint64_t)>& certification_tier);

// A node level's pull on where a spawner places (docs/gathering-wire.md
// "Node level and T2/T3 spawns"): an instance counts `multiplier[level]`
// times, `level` being the level of the node whose zone holds it
// (world/gathering/node_spawn_zones.h). The row's quota grows by the mean
// over its candidates, so the density where every multiplier is 1 stays the
// retail one. `level_by_instance` is the caller's, indexed by instance id,
// and outlives every call the spawner makes with it.
struct GatherablePlacementBias {
    const std::vector<uint8_t>* level_by_instance = nullptr;
    std::array<double, kNodeLevelCount> multiplier{};

    double of(uint32_t instance_id) const {
        const size_t level = level_by_instance && instance_id < level_by_instance->size()
                                 ? (*level_by_instance)[instance_id] : 0;
        return multiplier[level < multiplier.size() ? level : multiplier.size() - 1];
    }
};

// Shared by every uniform-range roll in this stage (GatherableSpawner's own
// row/cluster rolls below and GatherableSpawnService's own row-timer
// intervals, net/gathering/gatherable_spawns.cpp) -- one reversed-bounds
// rule (swap, don't collapse to lo) rather than two call sites that used to
// disagree about it.
inline double roll_uniform_double(std::mt19937& rng, double lo, double hi) {
    if (hi < lo) std::swap(lo, hi);
    if (hi <= lo) return lo;
    return std::uniform_real_distribution<double>(lo, hi)(rng);
}

// One node this spawner currently has standing, keyed by the L2 instance id
// it occupies (`GatherableSpawnIndex::instance`).
struct GatherableSpawnedNode {
    uint32_t instance_id = 0;
    uint64_t gatherable_actor_def_id = 0;
    uint8_t rarity = 0;
    bool harvested = false;
};

// One rarity row's own `evaluate_row` outcome.
struct GatherableEvaluationResult {
    size_t retired = 0;     // this row's own standing nodes freed by this call (not harvested)
    size_t placed = 0;      // new nodes this call placed for this row
    size_t shortfall = 0;   // 1 if this row ended below its own freshly-rolled quota, else 0
    size_t quota = 0;       // the quota this call rolled, already capped at the row's pool share
    size_t standing = 0;    // this row's standing nodes after the call
};

// One spawner's own runtime placement. Occupancy ("never two nodes on one
// instance") is the *service's* own set (net/gathering/gatherable_spawns.h),
// injected by reference and shared across every GatherableSpawner it owns --
// several live spawners share a candidate pool (e.g. 11 stone-kind spawners
// all query plain "Riverlands+Stone", docs/gathering-wire.md "Spawner
// records, exported"), and a set private to each spawner used to let two of
// them both claim the same instance, rejected by the applier's own suppress
// the moment the second Add landed.
class GatherableSpawner {
public:
    GatherableSpawner(const GatherableSpawnIndex& index, const GatherableSpawnerDef& def,
                       std::set<uint32_t>& shared_occupied);

    const GatherableSpawnerDef& def() const { return def_; }

    // The rarity row's own quota from its last `evaluate_row` call, 0 if
    // that row has never been evaluated -- the same number `replace` checks
    // against, exposed so a caller (or a test) can read it per row too.
    size_t quota_of(uint8_t rarity) const;

    // Sets this row's own last-rolled quota directly, without rolling or
    // placing anything -- layer L7's own restore (net/gathering/
    // gatherable_spawns.cpp), for a quota this run never itself rolled but a
    // persisted row remembers from whichever `evaluate_row` call rolled it
    // before the restart. Never called outside a restore; every ordinary
    // roll goes through `evaluate_row` instead.
    // Capped at the row's pool share at `quota_scale` the same way a roll
    // is, so a quota saved before the cap existed does not outlive it.
    void set_quota(uint8_t rarity, size_t quota, double quota_scale);

    // One rarity row's own evaluation -- the unit retail's own persistence
    // times independently per row (see the file header):
    //  1. retires every standing node *of this rarity* that is not
    //     currently harvested -- every other row's own nodes are untouched.
    //     `freed_instances`, when given, collects the freed instance ids so
    //     the caller can restore them (un-suppress the underlying foliage
    //     instance);
    //  2. releases whatever a rejected placement of this same row blocked
    //     since the last call (`block` below) -- back in the shared pool
    //     for this call's own fresh placement pass;
    //  3. rolls this row's own quota, U[qty_min, qty_max] * quota_scale
    //     (scale 1 = retail, 0 = no rares), times its kind's fill under a
    //     band (DynamicGatheringKind::fill);
    //  4. places clusters -- a weighted entry, a random free centre of it,
    //     then random free members of the same entry within a rolled
    //     radius of the centre -- until the row's rolled quota is met or no
    //     entry has a free candidate left (a shortfall, logged as a count,
    //     never invented). `placed_instances`, when given, collects every
    //     node this call placed, appended the moment it lands (the same
    //     shape `freed_instances` already is) -- never a before/after diff
    //     against `standing()`: a freed instance a fresh pick lands right
    //     back on (a pool no bigger than the row's own quota reliably does
    //     this) is still a placed node, not a false "unchanged". Whole
    //     nodes, not just ids, so a caller (net::GatherableSpawnService)
    //     never needs a second lookup back into `standing()` to build its
    //     own Add.
    // `retire` false skips steps 1 and 2: a top-up that rolls the quota
    // afresh and places up to it without letting anything go -- a node level
    // gained under a band (GatherableSpawnService::apply_node_levels); a
    // lower roll places nothing and removes nothing.
    // A no-op (returns a default, all-zero result) when `rarity` names no
    // row this spawner has. The def for every placed node is drawn
    // uniformly from this spawner's own `gatherable_actor_def_ids` that
    // `has_pid` accepts (the caller's own `GatherableActorPidCatalog`
    // predicate, design/gatherable-actor-pids.json) -- a spawner with none
    // placeable rolls a shortfall instead of guessing at one.
    GatherableEvaluationResult evaluate_row(std::mt19937& rng, uint8_t rarity, double quota_scale,
                                             const std::function<bool(uint64_t)>& has_pid,
                                             std::vector<uint32_t>* freed_instances = nullptr,
                                             std::vector<GatherableSpawnedNode>* placed_instances = nullptr,
                                             bool retire = true, bool reroll_quota = true);

    // Marks (or clears) the standing node at `instance_id` as being
    // harvested -- a harvested node survives its own row's `evaluate_row`
    // retirement step regardless of quota. False when no standing node
    // occupies `instance_id`.
    bool set_harvested(uint32_t instance_id, bool harvested);

    // Removes the standing node at `instance_id` outright and, only while
    // this rarity's last-rolled quota (`quota_of`, this row's own last
    // `evaluate_row`) is not yet met, places one replacement: under a band
    // (set_kind), a random free candidate of this spawner's entries in the
    // harvested node's own place when that place has one; else a freshly
    // weight-picked entry's random free candidate, excluding `instance_id` itself even
    // though it is free again by the time the pick runs -- "never lands on
    // the instance the harvested node stood on" is an absolute rule here,
    // not just "usually free". Where the vacated spot block is on, `instance_id`
    // also becomes a vacated spot of the kind and no candidate within the block's
    // radius of it (or of any other held spot) is taken, by either pick -- unless
    // neither finds one: the block is soft, so a second ask leaves it out and takes
    // the candidate farthest from the held spots (never `instance_id`). Returns the replacement node itself, or
    // nullopt: no such standing node, quota already met, no eligible def, or
    // no free candidate. The caller's own removal/replacement-delay timer
    // (`harvest_timing`) is what decides when to call this -- this method
    // does not schedule anything itself.
    std::optional<GatherableSpawnedNode> replace(uint32_t instance_id, std::mt19937& rng,
                                                  const std::function<bool(uint64_t)>& has_pid);

    // A placement the applier's own suppress refused (the world already has
    // `instance_id` Empty -- an ordinary player harvest, not this spawner's
    // own doing): erases the standing node without touching quota_by_rarity_
    // (so this row is simply short by one, not immediately re-picked -- no
    // synchronous re-pick against a pool other spawners may be drawing from
    // at the same time) and keeps `instance_id` out of the shared pool until
    // `rarity`'s own next `evaluate_row` call releases it again. False when
    // no standing node occupies `instance_id`.
    bool block(uint32_t instance_id, uint8_t rarity);

    // Restores a standing node an earlier run already placed (layer L7's own
    // restore, net/gathering/gatherable_spawns.cpp) -- bypasses the ordinary
    // weighted pick entirely, since the instance and def were already
    // decided before the restart; the caller resolved `node.instance_id`
    // itself (a persisted row stores the instance's own component ref + key,
    // not this run's own renumbered id -- gatherable_spawn_index.h) and is
    // the one iterating a whole snapshot, so this method only enforces the
    // one invariant it alone can: never onto an instance another spawner (or
    // an earlier record in the same snapshot) already restored onto. Returns
    // false and does nothing when `node.instance_id` is already occupied,
    // when an unharvested node would put its place past its kind's band at
    // the highest node level (`over_peak`), when an unharvested node would
    // stand closer to a node of its kind already restored than the kind's spacing,
    // or to a node of another spaced kind already restored than the cross
    // distance (`too_close`: the first placement of a snapshot wins), or when it
    // lies in a hosted pool (`hosted`).
    bool restore_standing(const GatherableSpawnedNode& node);

    const std::vector<GatherableSpawnedNode>& standing() const { return standing_; }

    // Sets the bias every later `evaluate_row` and `replace` places by.
    // True when it changes what this spawner would place: one of its
    // candidates' multipliers is not what it was. The
    // nodes already standing stay where they are until their row is
    // evaluated again; that is the caller's to ask for.
    bool set_bias(const GatherablePlacementBias& bias);

    // Joins this spawner to its kind's band (DynamicGatheringKind), shared with
    // every spawner of the kind. Every later roll, placement, replacement and
    // restore keeps to it; nodes already standing are counted into it.
    void set_kind(std::shared_ptr<DynamicGatheringKind> kind);

    // Whether a node of this spawner at `instance_id` would put its place
    // past its kind's band, stand within a vacated spot's block, or stand closer to a node of its kind or of another
    // spaced kind than the spacing (`too_close`): the one gate every placement path asks
    // (pick_free, place_cluster, replace). The band check first, then the
    // spacing lookup. False without a band.
    // Also a spot a node of the kind just left (`DynamicGatheringKind::vacated_near`, dynamic_gathering.h "Vacated spots"): a candidate
    // within the block's radius of one is as unavailable as a full place.
    bool crowded(uint32_t instance_id) const { return crowded_ignoring(instance_id, Relax::none); }
    // What a placement's ask leaves out, when a stricter ask found nothing free, each step also what the one before it left out:
    // `block`, the vacated spot block (the soft block's second ask); `band`, the band too, so a node keeps only the spacing; `all`,
    // every rule of the kind. The last two are the retail floor's (`DynamicGathering::retail_floor`): a node stands past its band
    // rather than not at all, and where even the spacing leaves no candidate, inside it.
    enum class Relax { none, block, band, all };
    bool crowded_ignoring(uint32_t instance_id, Relax relax) const {
        if (!kind_ || relax == Relax::all) return false;
        return (relax < Relax::band && kind_->crowded(instance_id)) || (relax == Relax::none && kind_->vacated_near(instance_id)) ||
               kind_->too_close(instance_id);
    }
    // Whether a node of its kind or of another spaced kind already stands
    // closer to `instance_id` than the spacing (DynamicGatheringKind::too_close).
    // False without a band or a spacing.
    bool too_close(uint32_t instance_id) const { return kind_ && kind_->too_close(instance_id); }
    // The same, for a node of the kind itself only (the rest of `too_close` is another spaced kind's).
    bool near_own_kind(uint32_t instance_id) const { return kind_ && kind_->near_own_kind(instance_id); }
    // Whether this spawner is held to a band (set_kind).
    bool banded() const { return kind_ != nullptr; }
    // Whether its kind keeps a spacing (a `spread` on its band).
    bool spaced() const { return kind_ && kind_->rule().spread > 0.0; }
    // The kind's current band fill ratio (1.0 when unbanded).
    double kind_fill() const { return kind_ ? kind_->fill() : 1.0; }
    // Whether `instance_id`'s place holds its kind's band at the highest node level (`over_peak`). False without one.
    bool over_peak(uint32_t instance_id) const { return kind_ && kind_->over_peak(instance_id); }

    // Whether `instance_id` lies in a pool its kind's foliage hosts (GatherableSpawnerDef::hosted_entries).
    bool hosted(uint32_t instance_id) const;

    // What the bias multiplies a rolled quota by: the entries' mean
    // multipliers, weighted the way pick_entry weighs the entries. 1 without
    // a bias.
    double quota_factor() const;

private:
    size_t standing_count(uint8_t rarity) const;

    // The most `row` may place at `quota_scale` times `quota_factor()` (`GatherableSpawnIndex::pool_share`);
    // the max for a row build() never saw.
    size_t share_of(const GatherableRarityRow& row, double quota_scale) const;

    // This spawner's own `gatherable_actor_def_ids` that `has_pid` accepts
    // -- what `evaluate_row` and `replace` each used to compute by hand.
    std::vector<uint64_t> eligible_defs(const std::function<bool(uint64_t)>& has_pid) const;

    // Picks one weighted entry of this spawner's own `weighted_location_tags`
    // by its weight (`entry_weight`: weight times pool size); as if every
    // weight were 1 when every weight is 0 (several live spawners' only
    // entry weighs 0,
    // docs/gathering-wire.md "Spawner records, exported": "0.0 doesn't
    // switch a spawner off"). `excluded`, when given, is a per-entry-index
    // mask this call skips entirely (place_cluster's own "this entry's pool
    // is exhausted for the rest of this evaluate_row" set) -- absent or too
    // short for an index means "not excluded". Null when this spawner has
    // no entries at all, or every one of them is excluded.
    const GatherableWeightedEntry* pick_entry(std::mt19937& rng, const std::vector<bool>& excluded = {}) const;

    // One candidate of `pool` not already occupied (shared across every
    // spawner of the owning service), not `exclude` and not in a place its
    // band has filled or within its kind's spacing of a node of the kind
    // (`crowded`), picked uniformly among the free ones by walking from a
    // random start; under a band with a minimum, a place below it first
    // (a second walk only when none is left) -- O(pool) worst
    // case, fine at row-evaluation frequency (once per 72 000-86 400 s per
    // rarity row, docs/gathering-wire.md "Spawner records, exported").
    // ponytail: not perfectly uniform under heavy occupancy skew right
    // after the random start (a run of occupied entries biases toward the
    // free slot right after it); a proper free-list swap-remove would fix
    // that, not needed at this call frequency.
    // `relax` block: the soft block's second ask -- a candidate within a vacated spot's radius is allowed and the one farthest from the
    // held spots is taken (counted as a fallback). `relax` all: any free candidate, as retail picks.
    const uint32_t* pick_free(const std::vector<uint32_t>& pool, std::mt19937& rng,
                               std::optional<uint32_t> exclude = std::nullopt, Relax relax = Relax::none) const;

    static uint64_t draw_def(const std::vector<uint64_t>& eligible_defs, std::mt19937& rng);

    static int32_t roll_int(std::mt19937& rng, int32_t lo, int32_t hi);
    // 1 with the probability `value` (under 1), else 0.
    static int64_t round_up_at_random(std::mt19937& rng, double value);
    static int32_t roll_cluster_size(std::mt19937& rng, const GatherableRarityRow& row);

    // One place_cluster call's own outcome: how many nodes it actually
    // placed, and which entry index (into def_.weighted_location_tags) it
    // tried -- unset only when pick_entry itself found nothing left to try
    // (every entry already excluded, or this spawner has none). `placed`
    // is 0 with `entry_index` set when the entry it picked turned out to
    // have no free candidate; the caller (evaluate_row) excludes that index
    // and tries again with what is left, rather than stopping the whole row
    // the moment one entry runs dry.
    struct ClusterPlacement {
        size_t placed = 0;
        std::optional<size_t> entry_index;
    };

    // Places one cluster for `row`: a centre (one node of a freshly
    // weight-picked entry, skipping any index `excluded_entries` marks)
    // plus, within a rolled radius of it, up to cluster_size - 1 more
    // members of the *same* entry -- never more than `room` nodes total,
    // never on an instance already occupied.
    ClusterPlacement place_cluster(const GatherableRarityRow& row, size_t room,
                                    const std::vector<uint64_t>& eligible_defs, std::mt19937& rng,
                                    const std::vector<bool>& excluded_entries, Relax relax = Relax::none);

    // An entry's mass: its own weight (1 each when none has any) times the
    // size of its pool. Picking an entry by mass and then a free candidate
    // inside it uniformly gives every location a chance in proportion to the
    // summed weights of the entries it matches. Retail 2025-03-13: "a
    // weighted system to inform their chance to spawn at their viable tagged
    // locations" (docs/gathering-wire.md "A small pool at equal weight").
    // Picking by weight alone sent half of an equal-weight Lumadon quota into
    // the 480 cave stones of a 21 348-stone region.
    double entry_mass(size_t entry_index, bool flat) const;

    // An entry's weight for pick_entry: its mass times its pool's mean
    // multiplier under the bias.
    double entry_weight(size_t entry_index, bool flat) const;

    const GatherableSpawnIndex& index_;
    const GatherableSpawnerDef& def_;
    std::optional<GatherablePlacementBias> bias_;
    std::shared_ptr<DynamicGatheringKind> kind_;
    std::vector<double> entry_mean_;  // per weighted entry: its pool's mean multiplier, 1 without a bias
    std::vector<double> candidate_multiplier_;  // what bias_ gave each candidate, entry by entry: set_bias compares it
    double bias_max_ = 1.0;           // the highest multiplier of bias_, what pick_free accepts against
    std::vector<GatherableSpawnedNode> standing_;
    std::set<uint32_t>& occupied_;  // the owning service's one shared set (see the class comment)
    std::map<uint8_t, size_t> quota_by_rarity_;
    // rarity -> instance ids `block` put on ice for that row, released the
    // next time that row's own `evaluate_row` runs.
    std::map<uint8_t, std::vector<uint32_t>> blocked_by_rarity_;
};

}  // namespace aoc::world
