#pragma once
// Dynamic gathering: how many of one gatherable kind a place holds (#1235, docs/gathering-wire.md "A band per place by
// tier"). Our rule, not retail's: no client code decides where a rare node goes and retail's spawner records hold no
// count per place ("Checked against the record"); retail's own quotas stood about 50 Lumadon in the Ursine Caves. With
// `dynamic_gathering.enabled` false (or config/gathering-tuning.json missing) no state is built, every
// `GatherableSpawner::kind_` stays null and every path below runs as before dynamic gathering: retail's rows (and the
// other knobs of that file) alone decide.
//
// Beside the band, a band can carry one more rule of ours (issue #1500, user decisions of 2026-11-23): a spacing between
// nodes. The band bounds a kind per square kilometre, not how close its nodes stand: four Gem_Halcyonite stood 11-70 m
// apart in one place, and different rare kinds side by side (docs/gathering-wire.md "A spacing per kind"). The distances
// are not metres in a file but computed, and live-tunable:
//   - Same kind: `spacing = spread x place_size / sqrt(max) x live`, `max` the band's max before the node level scales it. `place_size /
//     sqrt(max)` is the distance the band's nodes would have if spread evenly over the place, `spread` (config `spread`
//     in a tier's or named kind's band, 0.2 on tiers 2-5, none on tier 1) its share, `live` the operator's
//     `gather_spacing` rate (features/live_rates, 0 turns both distances off); `max` is the band's max as the live bands leave it
//     (config, override, tier factor), so a band raised live spaces its nodes closer. One number per kind for the whole map (T2,
//     max 4: 0.2 x 1 000 m / 2 = 100 m; T3, max 2: 141 m), at every node level: a level gained raises the band, how many
//     nodes a place may hold, never how close they stand (user decision 2026-11-23: "es darf einfach nicht zu dicht
//     alles sein auch mit ansteigendem band durch settlement tier up"); how much of the raised band stands is bounded by
//     the room. A node of a spaced kind stands alone, no second node of its kind within the spacing, pairs not allowed.
//   - Different kinds: two nodes of different spaced kinds keep `other_kind_spread` (config, 0.3) x the larger of their two
//     same-kind spacings apart (T2 with T2: 30 m; a T3 kind: 42 m). A kind with no `spread` (tier 1) is never part of it:
//     Flax or basalt may stand beside a rare node.
// Not retail's: its spawner records hold no spacing field (FRarityGatherableSpawnerDef,
// client type layout). Without `spread` on a band none of it runs.
//
// Terms.
//   - Place: a square of `place_m` (shipped 1 000 m) on one grid over the whole map, `place_of` below. Every candidate
//     of every spawner lies in exactly one, open land and a packed cave alike; no POI or zone record covers the map
//     (settlement zones are ~4 x 4 km overlapping boxes that miss 6 % of the candidates).
//   - Kind: a spawner's name less a trailing _Large, _Medium or _Small (`DynamicGathering::kind_of`,
//     gathering_tuning.h); Large and Medium share one state.
//   - Tier: the kind's resource tier, its interaction's certification tier counted from 1 (Novice T1, Apprentice T2,
//     Journeyman T3; `gatherable_def_resource_tier`, gatherable_spawner.h), the first of its spawners' defs that
//     resolves one (`GatherableSpawnService::tier_of`). A spawner's rarity rows are the node's item rarity, not the
//     kind's; every kind has rows 0/1-5.
//   - Band: `{min, max}` of the kind in one place, from config/gathering-tuning.json `dynamic_gathering` (and the live rates and overrides, "Live bands" below): `place_m`,
//     `tiers` (tier -> band) and `kinds` (kind -> band, over its tier's; `DynamicGathering::band_for`). Shipped:
//     T1 5-10, T2 2-4, T3 1-2, T4 1, T5 0-1; three kinds named for their spread (Plant_GraveLily exempt, Stone_Coveglass and
//     Plant_Paintbrush 0.05: docs/gathering-wire.md "A spacing per kind"), and Stone_Slate for its band, 4-8. A kind with no tier and no named band gets no state.
//   - Spacing: `spacing()`, the formula above (`spread` is at most 0.83, `gathering_tuning.cpp`: random placement of the
//     discs the spacing implies jams at 0.547 coverage, which stands the band's nodes only up to that spread; `Rule::spread`, 0 = none). Two nodes of one kind stand at least that far
//     apart in the plane, whatever places they are in: `too_close` looks at every standing node of the kind within the
//     spacing, harvested ones included, across place borders, and, through `DynamicGatheringNodes`, at the nodes of
//     other spaced kinds within the cross distance.
//
// Lifecycle (one state per kind, shared by its spawners).
//   - Build: net/gathering/gatherable_spawns.cpp `GatherableSpawnService::use_index` makes one per banded kind from
//     all its spawners' weighted entries and the sum of their rows' qty_max (times the quota scale), then runs
//     `share` once across all of them, and joins each spawner with `GatherableSpawner::set_kind` (which counts what
//     already stands). `GatherableSpawnService::apply_node_levels` (boot, restore, every node level change) then sets
//     each kind's scale and runs `share` again ("Node level" below).
//   - Row quotas: `GatherableSpawner::evaluate_row` multiplies each rolled quota by `fill()`, what the bands hold over
//     what the kind asks, so where the bands are the limit every rarity row keeps its share instead of the row
//     evaluated first taking the room. With a spacing "what the bands hold" counts only the candidates that can stand
//     the spacing apart (`count_room`, recounted when the live factor moves the spacing; a node level does not), and with the cross rule the room the spaced kinds SHARE (`cross_credits`), or the rows
//     would ask for room the spacing takes and the row evaluated first would take what there is.
//   - The band follows the room: with a spacing a place can hold fewer than its band's max (a bunched kind: about 9 points fewer of
//     the tier 2 (kind, place) cells can reach their min), so `max_in` is the tighter of the band's max and the room
//     `count_room` found (`room_in`), and `min_in` never over it. A place that holds its room is neither wanting nor under
//     its max: the cheap band check answers before `too_close` runs, and `pick_free`'s thin pass stops steering centres at
//     a place that can take nothing. `over_peak` stays the band's alone: a restore keeps up to the band at its peak, and
//     what a spacing refuses it refuses itself (`too_close`). The cross rule's credit is not a bound here, only in
//     `capacity()` ("Invariants").
//   - One gate: `GatherableSpawner::crowded` is the band (`DynamicGatheringKind::crowded`) and then the spacing
//     (`DynamicGatheringKind::too_close`, a lookup in the places the spacing's square touches, then in the shared
//     structure's cells for other kinds). Centres and node-level
//     top-ups (`pick_free`, both passes), cluster members (`place_cluster`) and both picks of a replacement (`replace`)
//     all ask it; no path has its own copy of the check.
//   - Centres: `GatherableSpawner::pick_free` takes a candidate whose place is `wanting` (under min) first and one
//     that is merely not `crowded` (under max) only when no wanting place has a free candidate; never a crowded one.
//   - Cluster members: `GatherableSpawner::place_cluster` skips every member whose place is crowded; clusters stop at
//     the place's max.
//   - Respawn: `GatherableSpawner::replace`, on a harvest's replacement timer, takes a free candidate of the
//     spawner's own pools in the harvested node's place (`same_place`) first, so the place keeps its count; else it
//     picks as a centre does, an entry with no free candidate giving way to the others. Without a state it tries one
//     entry and gives up, as before the bands.
//   - Restore at boot: `GatherableSpawner::restore_standing` refuses an unharvested node whose place is full, one too
//     close to a node of its kind (`near_own_kind`) or of another spaced kind (`near_other_kind`) already restored (the
//     first of the snapshot wins) and any node on a hosted pool's stone; `GatherableSpawnService::restore` counts the
//     four apart from vanished spawners and instances and logs them as what they are, and tops up the rows that lost
//     a node to a distance at once. A spacing is judged at once, with no peak as a band has: it does not depend on the node
//     level, so there is no stale level to forgive, and the clusters in a database stand until their rows' re-rolls
//     otherwise. A harvested node is kept until its replacement fires.
//   - Bookkeeping: `add` and `remove` keep `grid_`, place by place, in step with the spawners' `standing_`: every
//     placement (centre, member, replacement, restore, set_kind) adds, every retirement (`evaluate_row`), replacement
//     of the old node (`replace`) and refused placement (`block`) removes. A harvested node counts until its
//     replacement removes it.
//
// Growth (the young -> adult -> old stages, docs/gathering-wire.md "Foliage growth lifecycle").
//   - Painted foliage regrows in place, Empty -> Infancy -> Juvenile -> its paint state, in the foliage cells
//     (net/game_server/foliage_cells.inl, `GatheringCatalog::step_after`). Dynamic gathering never counts it: a state
//     holds spawner placements only. The instance under a placement is suppressed (`FoliageComponentState::suppress`,
//     States 11), does not grow while it is, and stands full again when the placement goes (`restore`).
//   - A spawner placement is a GatherableActor that stands Adult; the actor path has no growth stages (only a
//     freehold's planted plant grows, net/gathering/gatherable_actors.h `grow`). Harvested, it shows Empty, keeps its
//     slot (`set_harvested`; a re-roll of its row does not retire it, and its place counts it once) until its
//     replacement timer, when `replace` removes it and stands the new node on another stone of the same place first.
//     It does not regrow on its own stone: "Random spawn gatherables will no longer respawn at the same location"
//     (retail 0.9.3, 2025-05-01; docs/gathering-wire.md "Node level and T2/T3 spawns"), and `replace` never lands on
//     the harvested instance. Trees and plants on the spawner path (Flax, Braidwood, ...) move like ores.
//   - A stage never changes the tier: of the 373 foliage records with stage interactions, none has two stages of
//     different certification tiers (a Juvenile Large tree pays the Medium table, same certification). The band
//     follows the kind's tier, never a stage.
//
// Node level. node_level_spawn_bonus raises a T2/T3 spawner's quota and placement weight inside a levelled
// settlement's zone (`GatherablePlacementBias`), and the band follows it: `GatherableSpawnService::apply_node_levels`
// hands every kind of a tier the bonus names `set_scale` with the same multiplier (`bias.of(id)`: 1 at Wilderness,
// at_metropolis at Metropolis, equal steps between; shipped T2/T3 x2, T1 x1), then runs `share` again. A place takes
// the highest factor among its candidates; `min_in`/`max_in` round band x factor to the nearest node, halves up
// (T2 2-4 at a Village, x1.5: 3-6; T3 1-2: 2-3). A banded spawner is not re-rolled by a level change, unlike an
// unbanded one: `GatherableSpawnService::step` tops its rows up at once (`evaluate_row` with `retire` false: each
// quota rolled afresh under the new `fill()` and bands, placed up to, nothing let go). Where any of the spawner's
// candidates gained a factor the row keeps its last quota if the fresh roll is lower (also when another zone fell in
// the same step, or the gain met places already bound by their candidates); on a pure drop it takes the fresh roll. A row the same step
// re-rolls anyway (due, or a GM's re-roll) is left to that re-roll, so it is evaluated once and written once -- the
// store's upsert refuses one (spawner, rarity) twice in a batch, and GatherableSpawnStore::apply keeps the last of a
// key besides. So a level gained fills now -- late levels too, which reach the worker as changes when the store could
// not answer them at boot -- and a level lost despawns nothing: the lower quota and `crowded` only stop refills above
// the new max until the rows' own re-rolls. apply_node_levels runs at boot and restore too, before anything is placed
// or restored. A restore judges a place by its band at its peak (`set_peak`, `over_peak`): the factor it would have
// with every settlement at the highest level, from the zones, which are static -- T2 4 x2 = 8 inside a zone, the
// plain 4 outside every zone. So the nodes a place held under a level the restore does not know yet (stale or
// missing levels, a level lost before a restart) are kept and simply not refilled above the current max.
//
// Invariants.
//   - No placement puts a place past its max. A place holds more only in three ways, all shrinking on their own: a
//     harvested node restored at boot is kept although its place is full (it goes when its replacement fires); a
//     restore keeps up to the band at its peak level; and a level lost lowers a max under what stands. The place
//     refills to the current max only, and its rows' next re-rolls place within it.
//   - Counts never drift: a change to a spawner's `standing_` without the matching add/remove is a bug; `add` ignores
//     an instance already counted.
//   - `capacity_` and so `fill()` are fixed at build; `share` bounds them by the distinct candidates a place really
//     has across banded kinds (kinds with no band also take stones, uncounted).
//   - With a spacing `per_place_` counts the candidates a greedy pass keeps, not all of them: an ESTIMATE of the room,
//     not a bound either way (random placement can land below it; measured harmless on the shipped map). `share` still
//     compares like with like: `asked` sums each kind's kept stones, `stones` counts the physical stones of the place,
//     and a kind's kept stones are stones. A stone a kind's spacing leaves out stays available to the other kinds.
//   - The cross rule's room is an estimate too (`cross_credits`): a dry run of the placement itself, once, in a fixed
//     pseudo-random order (a hash of candidate and kind, the same on every platform). Every (kind, candidate) the spaced
//     kinds have is offered in turn and stands when its stone is free, its place is under the kind's band (as the node
//     level scales it) and room of its own count, no node of its kind stands within its spacing and no node of another kind
//     within the cross distance. What each kind has standing per place at the end is its room there (`credit_`): what
//     random placement of all the kinds together reaches, none of them first. A kind's capacity in a place is the tighter
//     of the place-wide count and that, from ITS OWN candidates, not the whole place's (a place-wide ratio stays 1 when
//     other kinds have spread-out candidates elsewhere in the place, the failure of the chunk cap this replaced). (Two
//     cheaper counts were measured and dropped: slots of one greedy pass over the union of the kinds' candidates, given
//     to the kind with the most unmet demand, left T2 nodes at saturation 5.4 % over the room counted, boots 20 % under
//     no spacing; an equal split of each slot was worse.) It is one sample of a random process: a kind of a handful of
//     candidates can be a node either way, and on the shipped map the room counted is within 1.2 % of the nodes
//     saturation places for tier 2 and 0.6 % for tier 3 (above, as the same count without any spacing is above by 4.6-7.1 %).
//     It is counted again when a kind's spacing (the live factor) or bands (a node level) moved, otherwise kept. With no
//     cross rule `share` is what it was before it.
//   - No placement puts two nodes of a spaced kind closer than the spacing, or two
//     nodes of different spaced kinds closer than the cross distance. Two nodes can stand closer only through a harvested
//     node restored at boot (kept until its replacement fires), or after a spacing grew (the live factor
//     raised: nothing standing is removed, refills stop above the new room, and `!rares reroll` re-places everything).
//
// Live. `gather_spacing` (features/live_rates) is read by `GatherableSpawnService::step`; a changed factor re-applies
// through `apply_node_levels`, the path a node level change takes: `set_scale` (with the factor) recounts each kind's
// room when its spacing moved, `share` runs again, and where the room grew the existing at-once top-up places up to it.
// No second mechanism.
//
// Live bands (owner decision 2026-11-26; docs/gathering-wire.md "Live bands"). The band is no longer fixed at build: the five live rates
// `gather_band_t1`..`t5` multiply a tier's bands and the operator's `gather_band` overrides (`world.design_overrides`, one kind's min, max
// or spread) replace the config's; `DynamicGathering::live_band` (gathering_tuning.h) gives the band, `GatherableSpawnService::apply_node_levels`
// hands each kind its new `Rule` (`set_rule`), recounts the room (`set_scale`) and runs `share`, then tops up as for a spacing fall. The spacing
// is computed from the NEW max (`spacing_now`), so it shrinks when the band rises. A band that falls despawns nothing.
//
// Vacated spots (owner decision 2026-11-26; docs/gathering-wire.md "Vacated spots"). Under a band `GatherableSpawner::replace` keeps the
// place's count by standing the new node on a free candidate of the harvested node's own place, excluding only the harvested stone: a
// stone a few metres away was as good as any, and players saw a node come back beside the one they had just harvested (the same-kind
// spacing looks at standing nodes, and the harvested one is gone by then). So where a node of a kind leaves its stone -- `replace`
// (the harvest's replacement) and `evaluate_row` with `retire` (a row's re-roll) -- the stone's position is kept here, in the kind,
// and `vacated_near` refuses every NEW placement of the kind within the radius while the spot is held. It is part of
// `GatherableSpawner::crowded`, the one gate every placement path asks, so a replacement's same-place pick, its "anywhere" pick, a
// row's centres and cluster members and every top-up honour it alike. The block is SOFT: it steers, it never costs a node. A placement
// asks with the block first (for `replace`: the harvested node's place, then anywhere); only when that finds no free candidate at all
// does it ask again without it, and then takes the candidate farthest from the held spots (`vacated_clearance`), so a pool that lies
// wholly inside the radius (Plant_GraveLily's 19 candidates) keeps its count. `GatherableSpawner::replace` still never takes the
// harvested stone itself.
//   - Config `dynamic_gathering.vacated_block` `{radius_m, minutes}` (`DynamicGathering::VacatedBlock`, `set_vacated_block`); absent or
//     0: off, retail's replacement. Shipped 150 m and 120 min (docs/gathering-wire.md "Vacated spots": why).
//   - The radius in force is max(radius_m, the kind's `spacing()` now) x the live `gather_vacated_radius` rate, so a kind whose spacing
//     is larger (T3 141 m, T4 and T5 200 m) never lets a node back inside its own spacing of the old spot; the time is minutes x the
//     live `gather_vacated_time` rate. `tick` hands the kind the clock and both factors once per worker step; a changed factor applies to
//     the blocks checked from then on (the radius) and to every spot held (the time: a spot is held while age < time now).
//   - State is per KIND (shared by its spawners), in memory on the spawn worker, never persisted: after a restart no spot is blocked.
//     A spawner with no band (no kind state) has no block. Spots are kept place by place and in age order, so pruning pops the oldest
//     and a check reads the places its radius touches, never every spot.
//
// Retail floor (#1725, owner rule "retail or better"; docs/gathering-wire.md "Retail floor"). With the live switch gather_retail_floor on
// (the default) none of the above costs a node: `fill()` is 1, so every row asks retail's whole roll, and a placement that finds no stone the
// rules allow asks again past the band (`GatherableSpawner::Relax::band`, the spacing still held) and then without any rule
// (`Relax::all`), so a kind stands what retail's spawners stand and the rules only spread it. A restore keeps a node that stands past its
// band or inside the spacing. Off, everything above is a hard limit, as before.
//   - Spread past the band (owner 2026-12-10, "better than retail"): an ask past the band takes, of 8 free candidates drawn at random, the
//     one farthest from the kind's own standing nodes (`own_clearance`, best-candidate sampling), so the nodes past the band spread over
//     the pool instead of piling where its stones are dense; a cluster's members never stand past the band (its centre may). A pool with
//     no free candidate in 64 draws falls to the plain scan. `set_floor_spread(false)` (env AOC_GATHER_FLOOR_SPREAD_OFF) is the uniform
//     pick and the clusters of before.
//
// Extending. #1237 (bands that scale with the players online): `rule_.min` and `rule_.max` are read only through
// `min_in`/`max_in`, by `crowded`, `wanting`, `recount` and `share`. A player factor multiplies into `scale_in` beside
// the node level's (or into the function `set_scale` takes), and whoever changes it calls `set_scale` (which
// recounts) and `share` again, as apply_node_levels does. Lowering it despawns nothing, as with a level lost.
//
// Tests. test_gatherable_spawner ("band": packed cave and open land, a rare kind never past 2 in a place, a common one
// 5-10 in every place, rarity 5 keeps its share, 2 000 respawns stay in band and in place, a full place sends its
// replacement to a thin one, a harvested node keeps its slot until its replacement, restores; kinds sharing a pool via
// `share`; a hosted stone's restore refused; the node level: 2 at Wilderness, 4 at Metropolis, a drop despawns nothing,
// a rise lets the next respawn in, a restore keeps up to the peak),
// test_gatherable_spawner ("spacing": one node of a kind in a 20 m patch and `capacity()` counting 1; stones either side of
// a place border and a spacing larger than a place still held apart; 500 respawns; an unspaced kind fills its band and
// two spaced kinds stand side by side; every rarity row keeps its share when the spacing is the limit; restore),
// test_gathering_tuning (the knobs and the shipped bands and spacings), test_gathering_spawn_coverage (the shipped map:
// no kind past its band in any place, no two nodes of a spaced kind closer than its spacing, no kind shorter with the
// spacing than without over several seeds), test_gatherable_spawns (a restore of three nodes on adjacent stones keeps
// one under a spacing and all three without; a trimmed foliage kind off its hosted pools' stones; the band
// through apply_node_levels: 4 -> 8 in a Metropolis zone's place at once, nothing despawned on a drop; a restore
// with no levels keeps a Metropolis place's 8 and refuses the 9th).
#include "world/gathering/gatherable_spawn_index.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::world {

class DynamicGatheringKind;

// The standing nodes of every spaced kind in one spatial hash, shared by the kinds (one per service), so a node can be
// kept `other_kind_spread` x the larger of two spacings away from the nodes of OTHER spaced kinds. Kept in step with the
// kinds' own grids by `DynamicGatheringKind::add`/`remove`. Without one the cross rule is off. See the file header.
class DynamicGatheringNodes {
public:
    /// `cell_cm` is the side of the hash's cells (the place size), `other_kind_spread` the cross distance's factor.
    DynamicGatheringNodes(double cell_cm, double other_kind_spread) : cell_cm_(cell_cm), other_kind_spread_(other_kind_spread) {}

    /// Counts a node of `kind` at (`x_cm`, `y_cm`).
    void add(const DynamicGatheringKind& kind, uint32_t instance_id, double x_cm, double y_cm);
    /// Takes it out again; nothing when it is not there.
    void remove(const DynamicGatheringKind& kind, uint32_t instance_id, double x_cm, double y_cm);
    /// Whether a node of ANOTHER kind stands closer to (`x_cm`, `y_cm`) than `other_kind_spread` x the larger of
    /// `own_spacing_cm` and that node's own kind's spacing. Only the cells the square of the largest
    /// possible distance touches are read, never every node.
    bool too_close(const DynamicGatheringKind& kind, double x_cm, double y_cm, double own_spacing_cm) const;
    /// A kind's largest spacing over its places now (0: none); the hash searches as far as `other_kind_spread` x the
    /// largest of all of them.
    void set_reach(const DynamicGatheringKind* kind, double reach_cm);
    /// The cross distance's factor.
    double other_kind_spread() const { return other_kind_spread_; }

private:
    struct Node {
        uint32_t id;
        const DynamicGatheringKind* kind;
        double x_cm, y_cm;
    };
    double cell_cm_;
    double other_kind_spread_;
    double reach_cm_ = 0.0;
    std::unordered_map<const DynamicGatheringKind*, double> reach_by_kind_;
    std::unordered_map<int64_t, std::vector<Node>> cells_;
};

// Where one kind stands, place by place, and the band it is held to. See the file header.
class DynamicGatheringKind {
public:
    struct Rule {
        double place_cm = 0.0;
        size_t min = 0;
        size_t max = 0;
        double spread = 0.0;  // the share of an even spread over a place that two nodes of the kind keep apart; 0: none
    };

    /// `entries` are every weighted entry of the kind's spawners; `quota` their rows' asks summed. `nodes` is the
    /// service's one structure of standing nodes, shared by every kind; null: no cross-kind rule (a kind with no `spread`
    /// ignores it).
    DynamicGatheringKind(const GatherableSpawnIndex& index, Rule rule, std::vector<GatherableWeightedEntry> entries,
                        double quota, std::shared_ptr<DynamicGatheringNodes> nodes = nullptr);

    void add(uint32_t instance_id);
    void remove(uint32_t instance_id);

    /// Whether `instance_id`'s place already holds its max of the kind (`max_in`).
    bool crowded(uint32_t instance_id) const { return standing_in(instance_id) >= max_in(place_of(instance_id)); }
    /// Whether `instance_id`'s place holds fewer than its min of the kind (`min_in`).
    bool wanting(uint32_t instance_id) const { return standing_in(instance_id) < min_in(place_of(instance_id)); }
    /// Whether a node already stands closer to `instance_id` than the spacing (`spacing`): a node of the
    /// kind (any node in `grid_`, a harvested one included, never `instance_id` itself, in whatever place), or a node of
    /// another spaced kind within the cross distance (`DynamicGatheringNodes::too_close`). False without a spacing, with
    /// no lookup. It reads the places the square of half side `spacing` around the instance touches, so it holds for
    /// any place and spacing sizes; with a spacing many times a place that is (2 x spacing / place + 1)^2 lookups.
    bool too_close(uint32_t instance_id) const;
    /// The two halves of `too_close`: a node of the kind itself within the spacing, and a node of another spaced kind within
    /// the cross distance (what a restore counts apart).
    bool near_own_kind(uint32_t instance_id) const;
    bool near_other_kind(uint32_t instance_id) const;
    /// The distance in cm from `instance_id` to the nearest node of the kind standing (never itself), at most `reach_cm`: what the
    /// retail floor's asks past the band choose among their draws by (`GatherableSpawner::spread_pick`, "Retail floor" above).
    double own_clearance(uint32_t instance_id, double reach_cm) const;
    /// The kind's spacing now, in cm, one number for the whole map: `spread` x the place size / sqrt(the band's max as
    /// configured) x the live factor; 0 when the kind has none. The node level moves the band, never the spacing.
    double spacing() const { return spacing_cm_; }

    /// What multiplies the band, candidate by candidate: the node level's multiplier for the kind's tier
    /// (`GatherablePlacementBias::of`, GatherableSpawnService::apply_node_levels), or nothing for the plain band. A place
    /// takes the highest of its candidates' (zones overlap; an instance in two follows the higher level already).
    /// `spacing_factor` is the live `gather_spacing` rate (1 = as configured; 0 turns the spacing off): the spacing
    /// follows it, and the room is recounted (`count_room`) when it moved. The node level scales the band only.
    /// Recounts `capacity_` for this kind alone: the caller runs `share` again over every kind.
    void set_scale(std::function<double(uint32_t)> scale, double spacing_factor = 1.0);
    /// Takes a new band and spread (a live band: the tier's gather_band_t<n> rate or an operator's gather_band override,
    /// `DynamicGathering::live_band`); `place_cm` stays what it was built with. The spacing follows the new max (it is
    /// `spread` x place / sqrt(max)). Nothing is recounted here: the caller runs `set_scale` (which counts the room again
    /// when the spacing moved, and the capacity) and then `share`, as `apply_node_levels` does. A kind that gains or loses
    /// its `spread` joins or leaves the cross-kind structure with the nodes it has standing. Nothing standing is removed.
    void set_rule(Rule rule);
    /// The highest factor `set_scale` can ever give each place: `peak` is the node level bonus' multiplier at the
    /// highest level of the zone a candidate stands in, 1 outside every zone (zones are static; levels are not). A
    /// place takes its candidates' highest, never under 1; no function: 1 everywhere.
    void set_peak(std::function<double(uint32_t)> peak);
    /// Whether `instance_id`'s place already holds the band's max at its peak: a restore refuses only past it, so a
    /// node placed under a higher level than the restore knows (a level lost, or levels the store could not answer
    /// yet) is kept, a place outside every zone keeps only its plain band, and a world placed before the bands (185
    /// nodes in the Ursine square) is still cut down.
    bool over_peak(uint32_t instance_id) const;
    /// Whether two instances stand in one place.
    bool same_place(uint32_t a, uint32_t b) const { return place_of(a) == place_of(b); }

    /// The vacated spot block (file header "Vacated spots"): `radius_cm` and `seconds` are the config's; either 0 is off.
    void set_vacated_block(double radius_cm, double seconds);
    /// The worker's clock and the live factors (`gather_vacated_radius`, `gather_vacated_time`; 1 = as configured, 0 = off) for what
    /// follows, once per step; forgets the spots whose time is over.
    void tick(double now_s, double radius_factor = 1.0, double time_factor = 1.0);
    /// Holds the position of `instance_id`, a stone a node of this kind just left, from `tick`'s now. Nothing when the block is off.
    void vacate(uint32_t instance_id);
    /// Whether a spot held now lies within the block's radius of `instance_id`. Counts a refusal (`take_vacated_skips`).
    bool vacated_near(uint32_t instance_id) const;
    /// The refusals counted since the last call, and zero again: what a summary log reports.
    uint64_t take_vacated_skips() const { return std::exchange(vacated_skips_, 0); }
    /// The distance in cm from `instance_id` to the nearest spot held (infinity when none): the soft block's choice among blocked
    /// candidates is the farthest. Reads every spot held, so it is asked only of the candidates a fallback has to choose among.
    double vacated_clearance(uint32_t instance_id) const;
    /// Counts a placement that stood within a held spot's radius because nothing else was free (the soft block's fallback).
    void note_vacated_fallback() const { ++vacated_fallbacks_; }
    /// The fallbacks counted since the last call, and zero again.
    uint64_t take_vacated_fallbacks() const { return std::exchange(vacated_fallbacks_, 0); }
    /// How many spots are held (a test, a log).
    size_t vacated_held() const { return vacated_order_.size(); }

    /// The most the bands hold over the kind's quota, at most 1; 1 under the retail floor (`DynamicGathering::retail_floor`), where the
    /// rows ask retail's whole roll and the rules only steer where it stands.
    double fill() const {
        return retail_floor_ || quota_ <= 0.0 ? 1.0 : std::min(1.0, static_cast<double>(capacity_) / quota_);
    }
    void set_retail_floor(bool on) { retail_floor_ = on; }
    bool retail_floor() const { return retail_floor_; }
    /// Whether the retail floor's asks past the band spread their nodes ("Retail floor" above; AOC_GATHER_FLOOR_SPREAD_OFF turns it off).
    void set_floor_spread(bool on) { floor_spread_ = on; }
    bool floor_spread() const { return floor_spread_; }
    size_t candidates() const { return pool_.size(); }
    size_t places() const { return per_place_.size(); }
    /// What the bands hold: every place's max, or its candidates (those a spacing keeps) where it has fewer -- until
    /// `share`.
    size_t capacity() const { return capacity_; }

    /// Bounds every state's capacity by the stones its places really have. Kinds share candidates (Riverlands+Stone
    /// is basalt's, granite's, Lumadon's, ...): where the kinds' counts in a place (each its max, or its candidates
    /// where fewer) add up to more than the place's distinct candidates, each kind's count there is scaled by those
    /// over the sum. With the cross rule on, a spaced kind is also bounded, place by place, by the room the dry run of
    /// all the spaced kinds' placement counts for its own candidates (`cross_credits`), the tighter of the two. All
    /// states are of one index and one place size.
    static void share(const std::vector<DynamicGatheringKind*>& states);
    double quota() const { return quota_; }
    const Rule& rule() const { return rule_; }

private:
    /// The band of one place, scaled: `rule_` times the place's factor, each rounded to the nearest whole node
    /// (halves up), min never over max. `band_max_in` is the scaled max alone (what the spacing is computed from);
    /// `max_in` is the tighter of that and the place's room (`room_in`), so a place that holds all its room is neither
    /// wanting nor under its max, and the cheap band check answers before `too_close` runs. The readers of
    /// `rule_.min`/`rule_.max`.
    size_t min_in(int64_t place) const;
    size_t max_in(int64_t place) const;
    size_t band_max_in(int64_t place) const;
    /// What the kind can hold in the place under its spacing: the count of `count_room` (`per_place_`); unbounded without
    /// a spacing. An estimate. The cross rule's dry-run room (`credit_`) is NOT a bound here: it is one sample, and a
    /// bound at a sample's value would hold a kind below what placement reaches (measured on the shipped map with the first
    /// slot count: T2 nodes 3 599 with it as a bound against 4 130 without), so it only shapes `capacity()`, the room the
    /// rows are asked their share of.
    size_t room_in(int64_t place) const;
    int64_t place_of(uint32_t instance_id) const;
    /// Whether the kind's nodes are kept in the shared structure: it has one and the kind has a spacing rule.
    bool spaced_in_nodes() const { return nodes_ && rule_.spread > 0.0; }
    size_t standing_in(uint32_t instance_id) const;
    double scale_in(int64_t place) const;
    /// Place -> the highest of `factor` over the kind's candidates there, none under `floor`; empty without `factor`.
    std::unordered_map<int64_t, double> highest_by_place(const std::function<double(uint32_t)>& factor, double floor) const;
    void recount();
    /// Fills `per_place_`: every candidate of the pool, or with a spacing the ones a greedy pass keeps apart. Does nothing
    /// when the spacing did not move since the last count.
    void count_room();
    /// The spacing the band and the live factor give now (`spacing()` is the one in force; `count_room` moves it).
    double spacing_now() const;
    /// The cross rule's room (`share`): `credit_` of every spaced kind in `states`.
    static void cross_credits(const std::vector<DynamicGatheringKind*>& states);

    const GatherableSpawnIndex& index_;
    Rule rule_;
    std::vector<GatherableWeightedEntry> entries_;
    double quota_ = 0.0;
    bool retail_floor_ = false;                         // DynamicGathering::retail_floor: the rules steer, never cost a node
    bool floor_spread_ = true;                          // set_floor_spread
    std::vector<uint32_t> pool_;                        // the kind's candidates, every spawner's entries together
    std::unordered_map<int64_t, size_t> candidates_in_; // place -> the kind's candidates there
    std::unordered_map<int64_t, size_t> per_place_;     // place -> the kind's candidates there (spaced apart, with a spacing)
    size_t capacity_ = 0;
    std::unordered_map<int64_t, double> place_scale_;   // place -> its factor under `set_scale`; empty: 1 everywhere
    std::unordered_map<int64_t, double> place_peak_;    // place -> the highest factor it can get (`set_peak`)
    std::unordered_map<int64_t, std::vector<uint32_t>> grid_;  // place -> the kind's standing instances there
    std::shared_ptr<DynamicGatheringNodes> nodes_;     // shared with every spaced kind; null: no cross-kind rule
    double live_ = 1.0;                                // the live spacing factor `set_scale` was given
    double spacing_cm_ = 0.0;                          // the kind's spacing now, one number for the whole map; 0: none
    uint64_t room_generation_ = 0;                     // counts the times `spacing_cm_` moved
    uint64_t scale_generation_ = 0;                    // counts the times the node level moved the kind's bands
    /// The block's radius now, in cm: the larger of the config's and the kind's spacing, times the live factor; 0 when it is off.
    double vacated_radius() const;
    /// How long a spot blocks now, in seconds; 0 when the block is off.
    double vacated_seconds() const;
    struct Spot {
        double x_cm, y_cm, at_s;
    };
    double vacated_radius_cm_ = 0.0;                   // the config's; 0: off
    double vacated_seconds_ = 0.0;                     // the config's; 0: off
    double now_s_ = 0.0;                               // the worker's clock, `tick`
    double vacated_radius_factor_ = 1.0;               // the live gather_vacated_radius
    double vacated_time_factor_ = 1.0;                 // the live gather_vacated_time
    std::unordered_map<int64_t, std::deque<Spot>> vacated_;  // place -> the spots held there, oldest first
    std::deque<int64_t> vacated_order_;                // the place of every spot held, oldest first: what `tick` pops
    mutable uint64_t vacated_skips_ = 0;
    mutable uint64_t vacated_fallbacks_ = 0;
    uint64_t serial_;                                  // this kind's number among all kinds (`share` knows kinds by it)
    std::unordered_map<int64_t, double> credit_;       // place -> the cross rule's room of this kind's candidates there
    std::vector<std::tuple<uint64_t, uint64_t, uint64_t>> credit_key_;  // (serial, room generation, scale generation) of every kind `credit_` was counted for
};

}  // namespace aoc::world
