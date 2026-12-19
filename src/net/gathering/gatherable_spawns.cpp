// Out-of-line bodies for net/gathering/gatherable_spawns.h -- see that
// header for the architecture comment. Split out so a change to the
// worker's own logic recompiles this one translation unit (built into the
// aoc_gathering static library, CMakeLists.txt) rather than every TU
// that includes game_server.h.
#include "net/gathering/gatherable_spawns.h"
#include "features/live_rates/data/gather_band_overrides.h"
#include "storage/postgres/gatherable_spawn_store.h"
#include "world/gathering/ground_lean.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

#include <spdlog/spdlog.h>

namespace aoc::net {

// ── GatherableSpawnService ──────────────────────────────────────────────

namespace {
// The rows of one boot()/step() round that placed below their quota, named
// with their numbers ("Plant_GraveLily r0 17/19"), so the warning says which
// rows and by how much rather than only how many. The quota is already capped
// at the row's fair share of its pools (GatherableRarityRow::pool_share), so a
// row is short only where another pool that overlaps its own took the spots.
struct ShortRows {
    size_t count = 0;
    std::string names;
    void note(const std::string& spawner, uint8_t rarity, const aoc::world::GatherableEvaluationResult& result) {
        if (!result.shortfall) return;
        if (++count <= 6)
            names += fmt::format("{}{} r{} {}/{}", names.empty() ? "" : ", ", spawner, static_cast<unsigned>(rarity),
                                 result.standing, result.quota);
        else if (count == 7)
            names += ", ...";
    }
};
}  // namespace

GatherableSpawnService::GatherableSpawnService(std::function<bool(uint64_t)> has_pid,
                                               std::function<aoc::world::GatherableActorDefTiming(uint64_t)> timing_of,
                                               uint32_t rng_seed, double quota_scale,
                                               std::optional<double> respawn_override_seconds,
                                               std::optional<std::string> database_url,
                                               aoc::storage::pg::IGatherableSpawnStore* injected_store)
    : has_pid_(std::move(has_pid)), timing_of_(std::move(timing_of)), rng_(rng_seed), quota_scale_(quota_scale),
      respawn_override_seconds_(respawn_override_seconds), store_(injected_store) {
    // A dedicated pool, not GameServer's shared one -- see the member
    // comment (gatherable_spawns.h). Opened here, at construction (the game
    // thread, same as every other real construction site in this codebase:
    // GameServer's own Database is opened before the server is built), so a
    // bad URL fails startup instead of surfacing as a silently-store-less
    // worker later.
    if (database_url) {
        store_database_ = std::make_unique<aoc::storage::pg::Database>(*database_url);
        owned_store_ = std::make_unique<aoc::storage::pg::GatherableSpawnStore>(*store_database_);
        store_ = owned_store_.get();
    }
}

GatherableSpawnService::~GatherableSpawnService() { stop(); }

void GatherableSpawnService::load(const std::filesystem::path& design_directory,
                                   const aoc::world::GatheringCatalog& gathering_catalog,
                                   const aoc::world::FoliageCellCatalog& foliage_cells,
                                   const aoc::world::FoliageInstancePositionCatalog& foliage_instances) {
    auto index = aoc::world::GatherableSpawnIndex::load(design_directory / "gatherable-spawners.json",
                                                         design_directory / "gatherable-spawn-tags.json",
                                                         gathering_catalog, foliage_cells, foliage_instances, painted_zoi_);
    const auto& stats = index.stats();
    spdlog::info("[GatherableSpawns] {} instance(s) stand in two or more ZOI boxes; {} box(es) of another biome than "
                 "the painted ZOI's lend no region tags{}",
                 stats.overlap_instance_count, stats.foreign_box_count,
                 painted_zoi_ ? "" : " (no area map: the boxes' tags are unioned)");
    use_index(std::move(index), [&gathering_catalog](uint64_t def_id) {
        const auto* def = gathering_catalog.gatherable_actor_def(def_id);
        return def ? def->interaction_id : uint64_t{0};
    });
    node_zones_ = aoc::world::load_node_spawn_zones(design_directory / "gatherable-spawn-tags.json",
                                                     design_directory / "zois.json", level_nodes_);
}

void GatherableSpawnService::set_node_level_rule(aoc::world::NodeLevelSpawnBonus bonus,
                                                  std::function<uint8_t(uint64_t)> resource_tier_of) {
    node_level_bonus_ = std::move(bonus);
    resource_tier_of_ = std::move(resource_tier_of);
}

uint8_t GatherableSpawnService::tier_of(size_t spawner_index) const {
    if (!resource_tier_of_) return 0;
    for (const auto& def : spawners_[spawner_index].def().gatherable_actor_def_ids)
        if (const uint8_t tier = resource_tier_of_(def.id)) return tier;
    return 0;
}

void GatherableSpawnService::use_node_zones(std::vector<aoc::world::NodeSpawnZone> zones) {
    node_zones_ = std::move(zones);
}

void GatherableSpawnService::follow_settlements(std::vector<int64_t> nodes) {
    level_nodes_ = std::set<int64_t>(nodes.begin(), nodes.end());
}

void GatherableSpawnService::seed_node_levels(std::map<int64_t, uint8_t> levels) { node_levels_ = std::move(levels); }

std::array<double, 5> GatherableSpawnService::read_band_factors() {
    std::array<double, 5> factors{};
    for (size_t tier = 1; tier <= factors.size(); ++tier) factors[tier - 1] = aoc::live_rates::factor(*aoc::live_rates::gather_band_rate(static_cast<unsigned>(tier)));
    return factors;
}

GatherableSpawnService::VacatedCounts GatherableSpawnService::tick_vacated(double now) {
    const double radius = aoc::live_rates::factor(aoc::live_rates::Rate::GatherVacatedRadius);
    const double time = aoc::live_rates::factor(aoc::live_rates::Rate::GatherVacatedTime);
    VacatedCounts counts;
    for (const auto& kind : kinds_) {
        counts.refused += kind.state->take_vacated_skips();
        counts.fell_back += kind.state->take_vacated_fallbacks();
        kind.state->tick(now, radius, time);
    }
    return counts;
}

size_t GatherableSpawnService::apply_node_levels(std::optional<double> reroll_at) {
    // The live spacing factor (`gather_spacing`, features/live_rates) is applied by this same path as a node level is: the
    // factor read now is the one every kind's room is counted under until step() sees it move.
    const double live = aoc::live_rates::factor(aoc::live_rates::Rate::GatherSpacing);
    const double live_before = std::exchange(spacing_live_, live);
    const bool levels_on = node_level_bonus_.enabled && resource_tier_of_;
    if (!levels_on && kinds_.empty()) return 0;
    std::vector<uint8_t> was;
    if (levels_on)
        was = std::exchange(level_by_instance_,
                            aoc::world::node_levels_by_instance(index_.instances(), node_zones_, node_levels_));
    size_t following = 0, rows = 0;
    for (size_t si = 0; levels_on && si < spawners_.size(); ++si) {
        const uint8_t tier = tier_of(si);
        if (!node_level_bonus_.applies_to(tier)) continue;
        ++following;
        const aoc::world::GatherablePlacementBias bias{&level_by_instance_, node_level_bonus_.multipliers(tier)};
        if (!spawners_[si].set_bias(bias) || !reroll_at) continue;
        // A banded spawner is topped up, not re-rolled (step, right after this): its places' bands follow the level
        // below, a level gained fills now and a level lost despawns nothing (dynamic_gathering.h "Node level").
        if (spawners_[si].banded()) {
            // Whether any of its candidates' factors went up: then the top-up keeps a row's last quota if the fresh
            // roll is lower (a rise somewhere and a fall elsewhere in one step, or a rise in places already bound by
            // their candidates, can leave the kind's room or mean factor where it was).
            const auto multipliers = node_level_bonus_.multipliers(tier);
            bool gained = false;
            for (const auto& entry : spawners_[si].def().weighted_location_tags) {
                for (const auto id : index_.candidates(entry.candidate_list_index))
                    if (multipliers[level_by_instance_[id]] > multipliers[id < was.size() ? was[id] : 0]) {
                        gained = true;
                        break;
                    }
                if (gained) break;
            }
            top_up_.push_back({si, gained, /*reroll_quota=*/true, 1.0});
            continue;
        }
        for (auto& timer : row_timers_) {
            if (timer.spawner_index != si) continue;
            timer.due_at = *reroll_at;
            ++rows;
        }
    }
    // Dynamic gathering: a kind of a tier the bonus names holds its band times the same multiplier, place by place;
    // every kind's room is then shared out again.
    // A place's peak, what a restore judges it by, is its factor with every settlement at its highest level: the
    // zones are static, so a place outside them peaks at 1.
    if (!kinds_.empty()) {
        std::vector<double> fill_before(spawners_.size(), 1.0);
        for (size_t si = 0; si < spawners_.size(); ++si)
            if (spawners_[si].banded()) fill_before[si] = spawners_[si].kind_fill();
        // The live bands (dynamic_gathering.h "Live"): each kind's band is the config's with the operator's gather_band override over it,
        // times its tier's gather_band_t<n> factor; the spacing follows from the new max inside `set_scale` below. Taken from the
        // published snapshot, never from a catalog: this runs on the worker thread.
        const auto [band_generation, overrides] = aoc::live_rates::gather_bands();
        band_factors_ = read_band_factors();
        band_generation_ = band_generation;
        bool bands_changed = false;
        // The retail floor (gather_retail_floor) moves every kind's fill as a band does, so it takes the same path: switched on, the rows
        // grow to retail's roll at once; off, nothing is despawned and refills stop at the bands.
        retail_floor_ = aoc::live_rates::gather_retail_floor_on();
        for (const auto& [name, tier, state] : kinds_) {
            if (state->retail_floor() != retail_floor_) {
                state->set_retail_floor(retail_floor_);
                bands_changed = true;
            }
            const auto over = overrides.find(name);
            const auto rate = aoc::live_rates::gather_band_rate(tier);
            const auto band = dynamic_gathering_.live_band(name, tier, over == overrides.end() ? nullptr : &over->second,
                                                           rate ? aoc::live_rates::factor(*rate) : 1.0);
            if (!band) continue;
            const auto before = state->rule();
            state->set_rule({before.place_cm, band->min, band->max, band->spread});
            const auto& after = state->rule();
            bands_changed = bands_changed || before.min != after.min || before.max != after.max || before.spread != after.spread;
        }
        std::map<int64_t, uint8_t> top;
        for (const auto& zone : node_zones_) top[zone.node] = static_cast<uint8_t>(aoc::world::kNodeLevelCount - 1);
        const auto peak_levels = aoc::world::node_levels_by_instance(index_.instances(), node_zones_, top);
        std::vector<aoc::world::DynamicGatheringKind*> shared;
        for (const auto& [name, tier, state] : kinds_) {
            if (node_level_bonus_.applies_to(tier)) {
                const aoc::world::GatherablePlacementBias bias{&level_by_instance_, node_level_bonus_.multipliers(tier)};
                const aoc::world::GatherablePlacementBias peak{&peak_levels, node_level_bonus_.multipliers(tier)};
                state->set_scale([bias](uint32_t id) { return bias.of(id); }, live);
                state->set_peak([peak](uint32_t id) { return peak.of(id); });
            } else {
                state->set_scale(nullptr, live);
                state->set_peak(nullptr);
            }
            shared.push_back(state.get());
        }
        aoc::world::DynamicGatheringKind::share(shared);
        // A live change makes room only when the spacing factor fell or a band moved: scale each row's existing quota proportionally
        // to the newly opened fill ratio (never re-rolling RNG quotas, so 60s dynamic updates cannot ratchet rare rows) and place up to it.
        // When the spacing rose the rooms are counted again and that is all; a band that fell the same: nothing is added, nothing is
        // despawned, and `crowded` only stops refills above the new max.
        if (reroll_at && (live != live_before || bands_changed)) {
            size_t topped_up = 0;
            if (live < live_before || bands_changed)
                for (size_t si = 0; si < spawners_.size(); ++si)
                    if ((bands_changed ? spawners_[si].banded() : spawners_[si].spaced()) &&
                        std::none_of(top_up_.begin(), top_up_.end(), [si](const auto& up) { return up.spawner == si; })) {
                        const double after = spawners_[si].kind_fill();
                        const double before = fill_before[si];
                        const double ratio = (before > 0.0 && after > before) ? (after / before) : 1.0;
                        top_up_.push_back({si, /*keep_higher=*/false, /*reroll_quota=*/false, ratio});
                        ++topped_up;
                    }
            if (live != live_before)
                spdlog::info("[GatherableSpawns] gather_spacing {} -> {}: the spacing of the spaced kinds is counted again, {} spaced "
                             "spawner(s) refilled (a rise tops up none, a fall refills existing quotas)", live_before, live, topped_up);
            if (bands_changed)
                spdlog::info("[GatherableSpawns] gather bands changed (tier factors T1-T5 {} {} {} {} {}, {} kind override(s), retail floor {}): the "
                             "rooms and spacings are counted again, {} banded spawner(s) refilled (a band that rose tops up, one that fell despawns nothing)",
                             band_factors_[0], band_factors_[1], band_factors_[2], band_factors_[3], band_factors_[4], overrides.size(),
                             retail_floor_ ? "on" : "off", topped_up);
        }
    }
    if (!levels_on) return rows;
    spdlog::info("[GatherableSpawns] node levels: {} settlement zone(s), {} spawner(s) follow them, {} row(s) re-rolled for the change",
                node_zones_.size(), following, rows);
    return rows;
}

void GatherableSpawnService::use_index(aoc::world::GatherableSpawnIndex index,
                                       const std::function<uint64_t(uint64_t)>& interaction_of) {
    // Static rarity is dead since retail 0.18 (docs/gathering-wire.md "Rares as foliage"): a foliage kind with a host in
    // its own pools gets no spawner. Dropped before the spawners exist, as they hold refs into the index, and before
    // the index counts pool shares, so a dropped spawner takes none.
    if (interaction_of) {
        const auto split = index.drop_hosted_spawners(has_pid_, interaction_of);
        std::string hostless_names;
        for (const auto& name : split.hostless) hostless_names += (hostless_names.empty() ? " " : ", ") + name;
        std::string trimmed_names;
        for (const auto& name : split.trimmed) trimmed_names += (trimmed_names.empty() ? " " : ", ") + name;
        spdlog::info("[GatherableSpawns] {} spawner(s) of foliage kinds left out (a host stands in their pools); {} "
                    "foliage kind(s) with no host in their own pools keep the actor path:{}; {} keep only their hostless "
                    "pools:{}",
                    split.dropped, split.hostless.size(), hostless_names, split.trimmed.size(), trimmed_names);
    }
    index.log_oversubscribed_pools();
    index_ = std::move(index);
    shared_occupied_.clear();
    spawners_.clear();
    spawners_.reserve(index_.spawners().size());  // never reallocate again: spawners_ holds refs into index_
    for (const auto& def : index_.spawners()) spawners_.emplace_back(index_, def, shared_occupied_);
    // How many of each kind a place holds (dynamic_gathering): every spawner of a kind shares one state, built from
    // all of their entries and the sum of their rows' asks, under the band of the kind's resource tier.
    kinds_.clear();
    if (dynamic_gathering_.enabled) {
        std::map<std::string, std::vector<size_t>> kinds;
        for (size_t i = 0; i < spawners_.size(); ++i)
            kinds[aoc::world::DynamicGathering::kind_of(spawners_[i].def().name)].push_back(i);
        size_t banded = 0, kinds_banded = 0;
        // One structure of standing nodes for the cross-kind distance, shared by the spaced kinds (null: the rule is off).
        std::shared_ptr<aoc::world::DynamicGatheringNodes> nodes;
        if (dynamic_gathering_.other_kind_spread > 0.0)
            nodes = std::make_shared<aoc::world::DynamicGatheringNodes>(dynamic_gathering_.place_cm,
                                                                        dynamic_gathering_.other_kind_spread);
        struct Banded {
            std::string kind;
            uint8_t tier;
            std::shared_ptr<aoc::world::DynamicGatheringKind> state;
        };
        std::vector<Banded> states;
        for (const auto& [kind, members] : kinds) {
            uint8_t tier = 0;  // the kind's: its first spawner's that resolves one
            for (const auto i : members)
                if ((tier = tier_of(i)) != 0) break;
            const auto* band = dynamic_gathering_.band_for(kind, tier);
            if (!band) continue;
            std::vector<aoc::world::GatherableWeightedEntry> entries;
            std::vector<size_t> active_members;
            double quota = 0.0;
            for (const auto i : members) {
                const auto& def = spawners_[i].def();
                const bool has_eligible_def = std::any_of(
                    def.gatherable_actor_def_ids.begin(), def.gatherable_actor_def_ids.end(),
                    [this](const auto& d) { return has_pid_ && has_pid_(d.id); });
                if (!has_eligible_def) continue;
                active_members.push_back(i);
                entries.insert(entries.end(), def.weighted_location_tags.begin(), def.weighted_location_tags.end());
                for (const auto& row : def.rarity_rows) quota += static_cast<double>(row.qty_max) * quota_scale_;
            }
            if (active_members.empty()) continue;
            auto state = std::make_shared<aoc::world::DynamicGatheringKind>(
                index_, aoc::world::DynamicGatheringKind::Rule{dynamic_gathering_.place_cm, band->min, band->max,
                                                          dynamic_gathering_.spread_of(kind, tier)},
                std::move(entries), quota, nodes);
            state->set_vacated_block(dynamic_gathering_.vacated_block.radius_cm, dynamic_gathering_.vacated_block.seconds);
            state->set_retail_floor(aoc::live_rates::gather_retail_floor_on());
            state->set_floor_spread(floor_spread_);
            for (const auto i : active_members) spawners_[i].set_kind(state);
            banded += active_members.size();
            ++kinds_banded;
            states.push_back({kind, tier, state});
            kinds_.push_back({kind, tier, state});
        }
        // Kinds share candidates: each one's room is bounded by the stones its places really have.
        std::vector<aoc::world::DynamicGatheringKind*> shared;
        for (const auto& s : states) shared.push_back(s.state.get());
        aoc::world::DynamicGatheringKind::share(shared);
        for (const auto& [kind, tier, state] : states)
            spdlog::debug("[GatherableSpawns] {} (T{}): {} candidates in {} place(s) of {:.0f} m, {}-{} each: room for "
                          "{} of a quota up to {:.0f}, rows asked x{:.3f}", kind, tier, state->candidates(),
                          state->places(), dynamic_gathering_.place_cm / 100.0, state->rule().min, state->rule().max,
                          state->capacity(), state->quota(), state->fill());
        spdlog::info("[GatherableSpawns] dynamic gathering: {} spawner(s) in {} kind(s) held to a band per {:.0f} m place, retail floor {}",
                     banded, kinds_banded, dynamic_gathering_.place_cm / 100.0,
                     aoc::live_rates::gather_retail_floor_on() ? "on (the rules place, retail's rows count)" : "off (the bands are hard)");
    }
    row_timers_.clear();
    placements_.clear();
    placement_id_of_.clear();
    pending_removals_.clear();
    pending_replacements_.clear();
    index_ready_ = true;
}

void GatherableSpawnService::boot(double now) {
    tick_vacated(now);
    reshuffle_ = aoc::live_rates::factor(aoc::live_rates::Rate::GatherReshuffle);
    apply_node_levels(std::nullopt);
    std::vector<SpawnChange> produced;
    aoc::storage::pg::GatherableSpawnChanges persisted;  // built regardless; apply() itself no-ops when store_ is null
    size_t rows_evaluated = 0;
    ShortRows short_rows;
    for (size_t si = 0; si < spawners_.size(); ++si) {
        for (const auto& row : spawners_[si].def().rarity_rows) {
            const auto result = evaluate_and_emit(si, row.rarity, produced);
            ++rows_evaluated;
            short_rows.note(spawners_[si].def().name, row.rarity, result);
            const double interval = aoc::world::roll_uniform_double(rng_, row.freq_min_s, row.freq_max_s) * reshuffle_;
            const double due_at = now + aoc::world::roll_uniform_double(rng_, 0.0, interval);
            row_timers_.push_back({si, row.rarity, due_at});
            if (store_)
                persisted.rows.push_back(
                    {spawners_[si].def().id, row.rarity, static_cast<int32_t>(spawners_[si].quota_of(row.rarity)),
                     due_at, spawners_[si].kind_fill()});
        }
    }
    if (store_) append_placement_changes(produced, persisted);
    publish(std::move(produced));
    // "boot, then save" (docs/gathering-wire.md "Stage 2: the spawn
    // worker"): a fresh boot with a store attached always writes what it
    // produced, so the very next restart finds rows and restores instead.
    persist(std::move(persisted));
    spdlog::info("[GatherableSpawns] boot: {} spawner(s), {} row timer(s), {} placement(s)", spawners_.size(),
                row_timers_.size(), placements_.size());
    if (short_rows.count)
        spdlog::warn("[GatherableSpawns] boot: {} of {} row(s) placed below their own quota (pool taken by another "
                    "pool's rows): {}", short_rows.count, rows_evaluated, short_rows.names);
}

void GatherableSpawnService::step(double now) {
    std::vector<std::pair<uint64_t, double>> harvests;
    std::vector<uint64_t> rejects, despawns, respawns;
    std::vector<std::pair<int64_t, uint8_t>> node_level_changes;
    bool reroll = false;
    {
        std::scoped_lock lock(mu_);
        harvests.swap(pending_harvest_reports_);
        rejects.swap(pending_rejects_);
        node_level_changes.swap(pending_node_levels_);
        despawns.swap(pending_despawns_);
        respawns.swap(pending_respawns_);
        reroll = std::exchange(reroll_requested_, false);
    }

    // What the vacated spot block did since the last step (the counts are read at the start of a step, so a step reports the one before).
    const auto vacated = tick_vacated(now);
    if (vacated.fell_back)
        spdlog::info("[GatherableSpawns] step: {} placement(s) stood within a vacated spot's radius because nothing else was free "
                     "({} candidate check(s) refused for a vacated spot since the last step)", vacated.fell_back, vacated.refused);
    std::vector<SpawnChange> produced;
    aoc::storage::pg::GatherableSpawnChanges persisted;  // built regardless; apply() itself no-ops when store_ is null

    // Harvest reports: mark the node harvested (so its own row's next
    // re-roll, if any comes due before the replacement, does not retire
    // it) and schedule the removal and the replacement delays.
    for (const auto& [placement_id, reported_now] : harvests) {
        const auto it = placements_.find(placement_id);
        if (it == placements_.end()) continue;  // already gone (a stale report)
        auto& info = it->second;
        if (info.harvested) continue;  // the first report owns both absolute deadlines
        if (!spawners_[info.spawner_index].set_harvested(info.instance_id, true)) continue;
        info.harvested = true;
        const auto timing = aoc::world::harvest_timing(timing_of_(info.def_id), respawn_override_seconds_);
        const double remove_at = reported_now + timing.removal_delay_s;
        const double replace_at = reported_now + timing.replacement_delay_s;
        pending_removals_.push_back({placement_id, remove_at});
        pending_replacements_.push_back({placement_id, info.spawner_index, info.instance_id, replace_at});
        if (store_) persisted.harvested.push_back({placement_id, true, remove_at, replace_at});
    }

    // Rejects: the applier's own suppress found the instance already
    // Empty before this placement ever took effect world-side -- block it
    // (GatherableSpawner::block) rather than re-pick synchronously (the
    // file header: an immediate re-pick against a pool a sibling spawner
    // may be drawing from at the same moment is how this used to bounce
    // Add/reject forever). The row stays one short until its own next
    // evaluate_and_emit, which also releases the block.
    for (const auto placement_id : rejects) {
        const auto it = placements_.find(placement_id);
        if (it == placements_.end() || it->second.harvested) continue;
        const auto info = it->second;
        forget_placement(placement_id);
        spawners_[info.spawner_index].block(info.instance_id, info.rarity);
        // Never a SpawnChange (the world never actually saw this placement),
        // so append_placement_changes below cannot see it -- the one thing
        // added directly, at the one call site that knows about it.
        if (store_) persisted.removed.push_back(placement_id);
    }

    // A node's new level: the rows it reaches come due now, for the same
    // loop below (apply_node_levels).
    bool node_levels_moved = false;
    for (const auto& [node, level] : node_level_changes) {
        auto& held = node_levels_[node];
        if (held == level) continue;
        held = level;
        node_levels_moved = true;
    }
    // A moved live spacing factor goes the same way (apply_node_levels reads it), deadbanded to avoid EMA float churn.
    const double live_spacing = aoc::live_rates::factor(aoc::live_rates::Rate::GatherSpacing);
    const bool spacing_moved = std::abs(live_spacing - spacing_live_) >= 0.02;
    // So does a moved gather_band_t<n> rate or a new set of the operator's gather_band overrides (no deadband: nothing steers them).
    const bool bands_moved = !kinds_.empty() && (read_band_factors() != band_factors_ ||
                                                 aoc::live_rates::gather_bands_generation() != band_generation_ ||
                                                 aoc::live_rates::gather_retail_floor_on() != retail_floor_);
    if (node_levels_moved || spacing_moved || bands_moved) apply_node_levels(now);
    // A banded spawner a level change reached: each row rolls its quota afresh under the new bands and places up to
    // it, letting nothing go (evaluate_row with retire false). A gather_spacing fall scales existing non-zero quotas
    // deterministically by fill_ratio without re-rolling RNG.
    // A row the due loop below re-rolls in this same step is left to it: evaluated once, persisted once (two rows of
    // one (spawner, rarity) in one batch fail the store's upsert). Where a candidate gained a factor the row keeps its
    // last quota if the fresh roll comes out lower; on a pure drop it takes the fresh roll.
    for (const auto& up : std::exchange(top_up_, {}))
        for (const auto& timer : row_timers_) {
            if (timer.spawner_index != up.spawner || reroll || timer.due_at <= now) continue;
            const size_t last = spawners_[up.spawner].quota_of(timer.rarity);
            if (!up.reroll_quota) {
                if (up.fill_ratio > 1.0 && last > 0) {
                    const auto* row = aoc::world::find_row(spawners_[up.spawner].def(), timer.rarity);
                    const double max_at_fill = row
                        ? std::max(0.0, static_cast<double>(row->qty_max) * quota_scale_ *
                                            spawners_[up.spawner].quota_factor() * spawners_[up.spawner].kind_fill())
                        : 0.0;
                    const size_t cap = static_cast<size_t>(std::llround(max_at_fill));
                    const size_t grown = std::min(
                        cap, static_cast<size_t>(std::llround(static_cast<double>(last) * up.fill_ratio)));
                    if (grown > last) spawners_[up.spawner].set_quota(timer.rarity, grown, quota_scale_);
                }
                evaluate_and_emit(up.spawner, timer.rarity, produced, /*retire=*/false, /*reroll_quota=*/false);
            } else {
                evaluate_and_emit(up.spawner, timer.rarity, produced, /*retire=*/false, /*reroll_quota=*/true);
                if (up.keep_higher && spawners_[up.spawner].quota_of(timer.rarity) < last)
                    spawners_[up.spawner].set_quota(timer.rarity, last, quota_scale_);
            }
            if (store_)
                persisted.rows.push_back({spawners_[up.spawner].def().id, timer.rarity,
                                          static_cast<int32_t>(spawners_[up.spawner].quota_of(timer.rarity)), timer.due_at,
                                          spawners_[up.spawner].kind_fill()});
        }

    // A GM's despawn: the world sees a Remove now, the row is one short
    // until its own next re-roll (the same block a reject uses), and a
    // harvested placement's pending removal/replacement go with it.
    for (const auto placement_id : despawns) {
        const auto it = placements_.find(placement_id);
        if (it == placements_.end()) continue;
        const auto info = it->second;
        std::erase_if(pending_removals_, [&](const auto& r) { return r.placement_id == placement_id; });
        std::erase_if(pending_replacements_, [&](const auto& r) {
            return r.placement_id == placement_id;
        });
        remove_placement(placement_id, produced);
        if (store_ && !info.visible) persisted.removed.push_back(placement_id);
        spawners_[info.spawner_index].block(info.instance_id, info.rarity);
    }
    // A GM's respawn: a harvested placement's own removal and replacement
    // fall due now; the passes below run them in this same step.
    for (const auto placement_id : respawns) {
        const auto it = placements_.find(placement_id);
        if (it == placements_.end()) continue;
        for (auto& r : pending_removals_)
            if (r.placement_id == placement_id) r.due_at = now;
        for (auto& r : pending_replacements_)
            if (r.placement_id == placement_id) r.due_at = now;
    }

    // A moved gather_reshuffle rescales what is left of every running timer, so the operator's change shows within the new interval and
    // not only after the old one ran out (up to a day). Every row is written with its new due time.
    if (const double reshuffle = aoc::live_rates::factor(aoc::live_rates::Rate::GatherReshuffle); reshuffle != reshuffle_) {
        for (auto& timer : row_timers_) {
            if (timer.due_at > now) timer.due_at = now + (timer.due_at - now) * reshuffle / reshuffle_;
            if (store_)
                persisted.rows.push_back({spawners_[timer.spawner_index].def().id, timer.rarity,
                                          static_cast<int32_t>(spawners_[timer.spawner_index].quota_of(timer.rarity)),
                                          timer.due_at, spawners_[timer.spawner_index].kind_fill()});
        }
        spdlog::info("[GatherableSpawns] gather_reshuffle {} -> {}: {} row timer(s) rescaled", reshuffle_, reshuffle, row_timers_.size());
        reshuffle_ = reshuffle;
    }

    // A world-wide reroll forces every row timer due now, so the loop
    // right below evaluates every one of them exactly the way its own
    // ordinary timer firing would -- one code path for both.
    if (reroll)
        for (auto& timer : row_timers_) timer.due_at = now;
    size_t rows_evaluated = 0;
    ShortRows short_rows;
    for (auto& timer : row_timers_) {
        if (timer.due_at > now) continue;
        const auto result = evaluate_and_emit(timer.spawner_index, timer.rarity, produced);
        ++rows_evaluated;
        short_rows.note(spawners_[timer.spawner_index].def().name, timer.rarity, result);
        const auto* row = aoc::world::find_row(spawners_[timer.spawner_index].def(), timer.rarity);
        timer.due_at = now + (row ? aoc::world::roll_uniform_double(rng_, row->freq_min_s, row->freq_max_s) * reshuffle_ : 0.0);
        if (store_)
            persisted.rows.push_back({spawners_[timer.spawner_index].def().id, timer.rarity,
                                      static_cast<int32_t>(spawners_[timer.spawner_index].quota_of(timer.rarity)),
                                      timer.due_at, spawners_[timer.spawner_index].kind_fill()});
    }
    if (short_rows.count)
        spdlog::warn("[GatherableSpawns] step: {} of {} evaluated row(s) placed below their own quota (pool taken by "
                    "another pool's rows; {} candidate check(s) refused for a vacated spot and {} placement(s) fell back to one since the "
                    "last step): {}", short_rows.count, rows_evaluated, vacated.refused, vacated.fell_back, short_rows.names);

    // Removals due: world-visible only -- the spawner's own bookkeeping
    // (standing_/occupied_/quota) is untouched until the replacement
    // below fires, so the harvested slot keeps reserving its place.
    for (auto it = pending_removals_.begin(); it != pending_removals_.end();) {
        if (it->due_at > now) { ++it; continue; }
        hide_placement(it->placement_id, produced);
        it = pending_removals_.erase(it);
    }

    // Replacements due: GatherableSpawner::replace() erases the old
    // node from the spawner's own standing_ (freeing its quota slot)
    // and, only if still under the row's last-rolled quota, places one
    // elsewhere.
    for (auto it = pending_replacements_.begin(); it != pending_replacements_.end();) {
        if (it->due_at > now) { ++it; continue; }
        // Equal/reversed deadlines release old world state before any Add,
        // not a late Remove able to touch its replacement.
        const auto old = placements_.find(it->placement_id);
        if (old == placements_.end()) {
            it = pending_replacements_.erase(it);
            continue;
        }
        const bool was_visible = old->second.visible;
        remove_placement(it->placement_id, produced);
        std::erase_if(pending_removals_, [&](const auto& r) { return r.placement_id == it->placement_id; });
        // A hidden tombstone emits no Remove. Retire it explicitly in the
        // same transaction as the fresh Add (or alone if quota is full).
        if (store_ && !was_visible) persisted.removed.push_back(it->placement_id);
        auto& spawner = spawners_[it->spawner_index];
        if (const auto node = spawner.replace(it->instance_id, rng_, has_pid_))
            produced.push_back(make_add(it->spawner_index, *node));
        it = pending_replacements_.erase(it);
    }

    if (store_) append_placement_changes(produced, persisted);
    publish(std::move(produced));
    persist(std::move(persisted));
}

void GatherableSpawnService::persist(aoc::storage::pg::GatherableSpawnChanges changes) {
    if (!store_) return;
    if (!changes.added.empty() || !changes.removed.empty() || !changes.harvested.empty() || !changes.rows.empty() ||
        !changes.removed_rows.empty())
        pending_persistence_.push_back(std::make_unique<aoc::storage::pg::GatherableSpawnChanges>(std::move(changes)));
    while (!pending_persistence_.empty()) {
        const auto& batch = *pending_persistence_.front();
        try {
            store_->apply(batch);
        } catch (const aoc::storage::pg::DatabaseError& ex) {
            const auto first_placement = !batch.added.empty() ? batch.added.front().placement_id
                                         : !batch.removed.empty() ? batch.removed.front()
                                         : !batch.harvested.empty() ? batch.harvested.front().placement_id : 0;
            const auto first_spawner = batch.rows.empty() ? 0 : batch.rows.front().spawner_id;
            spdlog::error("[GatherableSpawns] persistence failed ({} add(s), {} remove(s), {} harvest(s), {} row(s), {} "
                          "row delete(s); first placement {}, first row spawner {}); retaining {} batch(es) for retry: {}",
                          batch.added.size(), batch.removed.size(), batch.harvested.size(), batch.rows.size(),
                          batch.removed_rows.size(),
                          first_placement, first_spawner, pending_persistence_.size(), ex.what());
            return;
        }
        pending_persistence_.pop_front();
    }
}

void GatherableSpawnService::report_harvest(uint64_t placement_id, double now) {
    std::scoped_lock lock(mu_);
    pending_harvest_reports_.emplace_back(placement_id, now);
    cv_.notify_one();
}

void GatherableSpawnService::reject(uint64_t placement_id) {
    std::scoped_lock lock(mu_);
    pending_rejects_.push_back(placement_id);
    cv_.notify_one();
}

void GatherableSpawnService::request_reroll() {
    std::scoped_lock lock(mu_);
    reroll_requested_ = true;
    cv_.notify_one();
}

void GatherableSpawnService::node_level_changed(int64_t node, uint8_t level) {
    std::scoped_lock lock(mu_);
    pending_node_levels_.emplace_back(node, level);
    cv_.notify_one();
}

void GatherableSpawnService::request_despawn(uint64_t placement_id) {
    std::scoped_lock lock(mu_);
    pending_despawns_.push_back(placement_id);
    cv_.notify_one();
}

void GatherableSpawnService::request_respawn(uint64_t placement_id) {
    std::scoped_lock lock(mu_);
    pending_respawns_.push_back(placement_id);
    cv_.notify_one();
}

std::vector<SpawnChange> GatherableSpawnService::drain_changes() {
    std::scoped_lock lock(mu_);
    return std::exchange(pending_changes_, {});
}

size_t GatherableSpawnService::quota_total() const {
    std::scoped_lock lock(mu_);
    return quota_total_;
}

std::optional<double> GatherableSpawnService::next_reroll_at() const {
    std::scoped_lock lock(mu_);
    return next_reroll_at_;
}

void GatherableSpawnService::start(std::filesystem::path design_directory,
                                   const aoc::world::GatheringCatalog& gathering_catalog,
                                   const aoc::world::FoliageCellCatalog& foliage_cells,
                                   const aoc::world::FoliageInstancePositionCatalog& foliage_instances,
                                   std::function<double()> clock) {
    clock_ = std::move(clock);
    thread_ = std::jthread([this, design_directory = std::move(design_directory), &gathering_catalog, &foliage_cells,
                            &foliage_instances](std::stop_token stop) {
        const auto t0 = std::chrono::steady_clock::now();
        if (!index_ready_) load(design_directory, gathering_catalog, foliage_cells, foliage_instances);
        const auto load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        spdlog::info("[GatherableSpawns] index loaded in {:.0f} ms: {} instance(s), {} live spawner(s)", load_ms,
                    index_.instances().size(), spawners_.size());
        const auto boot_t0 = std::chrono::steady_clock::now();
        // Layer L7: a store that already holds rows means this world was
        // booted before -- restore its state instead of re-rolling from
        // scratch. Empty (a fresh database, or no store at all) boots as
        // today; boot() itself saves through the store when one is set, so
        // the very next restart finds rows here.
        if (store_) {
            // A database that cannot be read yet is waited for, a second at a
            // time, as persist() waits for one that cannot be written. A
            // worker that gave up here left the world without one gatherable
            // until the process was restarted, where the uncaught error
            // before it at least ended the process for a supervisor to see.
            std::optional<aoc::storage::pg::GatherableSpawnSnapshot> snapshot;
            for (bool told = false; !snapshot;) {
                try {
                    snapshot = store_->load();
                } catch (const aoc::storage::pg::DatabaseError& ex) {
                    if (!told)
                        spdlog::error("[GatherableSpawns] cannot load persisted spawns; trying again every second: {}",
                                      ex.what());
                    told = true;
                    std::unique_lock lock(mu_);
                    cv_.wait_for(lock, std::chrono::seconds(1), [&] { return stop.stop_requested(); });
                    if (stop.stop_requested()) return;
                }
            }
            if (snapshot->rows.empty() && snapshot->placements.empty())
                boot(clock_());
            else
                restore(*snapshot, clock_());
        } else {
            boot(clock_());
        }
        spdlog::info("[GatherableSpawns] worker boot in {:.0f} ms",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - boot_t0).count());
        run(stop);
    });
}

void GatherableSpawnService::stop() {
    // request_stop() under mu_, notify outside it: a stop_source is not
    // itself synchronized with cv_, so setting it without the lock leaves a
    // window where the worker has just re-checked its own wait predicate
    // (false) but has not yet entered the wait -- a notify_all() landing in
    // that window is lost, and the worker sleeps out the full wait_for
    // instead of waking immediately. Taking the lock first forces the two
    // to happen-before/after each other the same way any other predicate
    // change here already does.
    { std::scoped_lock lk(mu_); thread_.request_stop(); }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void GatherableSpawnService::run(std::stop_token stop) {
    // A cap on the sleep even when nothing is due soon (387 row timers at
    // 72 000-86 400 s each, measured locally -- docs/gathering-wire.md
    // "Stage 2: the spawn worker"): defensive against a system_clock jump
    // (synchronized_seconds() reads it, docs comment on
    // GameServer::synchronized_seconds) leaving a stale, far-future
    // "next due" the predicate would otherwise sleep through.
    constexpr double kMaxWaitSeconds = 60.0;
    while (!stop.stop_requested()) {
        const double now = clock_();
        const double due = next_wake_at();
        const double wait_s = std::clamp(due - now, 0.0,
                                         pending_persistence_.empty() ? kMaxWaitSeconds : 1.0);
        {
            std::unique_lock lock(mu_);
            cv_.wait_for(lock, std::chrono::duration<double>(wait_s), [&] {
                return stop.stop_requested() || !pending_harvest_reports_.empty() || !pending_rejects_.empty() ||
                       !pending_node_levels_.empty() || !pending_despawns_.empty() || !pending_respawns_.empty() ||
                       reroll_requested_;
            });
        }
        if (stop.stop_requested()) break;
        step(clock_());
    }
    // One more attempt on the way out: a batch that failed during a short
    // outage is otherwise dropped by a stop that arrives inside its 1 s wait,
    // although the database may be back.
    persist({});
    if (!pending_persistence_.empty())
        spdlog::error("[GatherableSpawns] worker stopped with {} unsaved persistence batch(es)",
                      pending_persistence_.size());
}

double GatherableSpawnService::next_wake_at() const {
    double due = std::numeric_limits<double>::max();
    for (const auto& t : row_timers_) due = std::min(due, t.due_at);
    for (const auto& r : pending_removals_) due = std::min(due, r.due_at);
    for (const auto& r : pending_replacements_) due = std::min(due, r.due_at);
    return due;
}

std::string GatherableSpawnService::def_name_of(const aoc::world::GatherableSpawnerDef& def, uint64_t def_id) {
    for (const auto& d : def.gatherable_actor_def_ids)
        if (d.id == def_id) return d.name;
    return {};
}

SpawnChange GatherableSpawnService::build_change(SpawnChange::Kind kind, uint64_t placement_id, size_t spawner_index,
                                                  uint32_t instance_id, uint8_t rarity, uint64_t def_id) const {
    const auto& spawner_def = spawners_[spawner_index].def();
    const auto& inst = index_.instance(instance_id);

    SpawnChange change;
    change.kind = kind;
    change.placement_id = placement_id;
    change.spawner_name = spawner_def.name;
    change.def_id = def_id;
    change.def_name = def_name_of(spawner_def, def_id);
    change.rarity = rarity;
    change.component_ref = index_.component(inst.ref.component_index);
    change.instance_key = inst.ref.instance_key;
    change.x_cm = inst.x_cm; change.y_cm = inst.y_cm; change.z_cm = inst.z_cm;
    change.leans_with_ground = index_.leans_with_ground(instance_id);
    change.siblings = inst.siblings;
    return change;
}

SpawnChange GatherableSpawnService::make_add(size_t spawner_index, const aoc::world::GatherableSpawnedNode& node) {
    const uint64_t placement_id = next_placement_id_++;
    placements_[placement_id] = {spawner_index, node.instance_id, node.rarity, node.gatherable_actor_def_id};
    placement_id_of_[{spawner_index, node.instance_id}] = placement_id;
    return build_change(SpawnChange::Kind::Add, placement_id, spawner_index, node.instance_id, node.rarity,
                        node.gatherable_actor_def_id);
}

void GatherableSpawnService::forget_placement(uint64_t placement_id) {
    const auto it = placements_.find(placement_id);
    if (it == placements_.end()) return;
    placement_id_of_.erase({it->second.spawner_index, it->second.instance_id});
    placements_.erase(it);
}

void GatherableSpawnService::hide_placement(uint64_t placement_id, std::vector<SpawnChange>& out) {
    const auto it = placements_.find(placement_id);
    if (it == placements_.end() || !it->second.visible) return;
    const auto info = it->second;
    out.push_back(
        build_change(SpawnChange::Kind::Remove, placement_id, info.spawner_index, info.instance_id, info.rarity,
                     info.def_id));
    it->second.visible = false;
}

void GatherableSpawnService::remove_placement(uint64_t placement_id, std::vector<SpawnChange>& out) {
    hide_placement(placement_id, out);
    forget_placement(placement_id);
}

aoc::world::GatherableEvaluationResult GatherableSpawnService::evaluate_and_emit(size_t spawner_index, uint8_t rarity,
                                                                                  std::vector<SpawnChange>& out,
                                                                                  bool retire, bool reroll_quota) {
    auto& spawner = spawners_[spawner_index];
    std::vector<uint32_t> freed;
    std::vector<aoc::world::GatherableSpawnedNode> placed;
    const auto result = spawner.evaluate_row(rng_, rarity, quota_scale_, has_pid_, &freed, &placed, retire, reroll_quota);

    for (const auto instance_id : freed) {
        const auto pid_it = placement_id_of_.find({spawner_index, instance_id});
        if (pid_it != placement_id_of_.end()) remove_placement(pid_it->second, out);
    }
    for (const auto& node : placed) out.push_back(make_add(spawner_index, node));
    return result;
}

size_t GatherableSpawnService::compute_quota_total() const {
    size_t total = 0;
    for (const auto& spawner : spawners_)
        for (const auto& row : spawner.def().rarity_rows) total += spawner.quota_of(row.rarity);
    return total;
}

void GatherableSpawnService::publish(std::vector<SpawnChange> produced) {
    std::scoped_lock lock(mu_);
    for (auto& c : produced) pending_changes_.push_back(std::move(c));
    quota_total_ = compute_quota_total();
    next_reroll_at_ = row_timers_.empty() ? std::nullopt : std::optional<double>(next_wake_at());
}

void GatherableSpawnService::append_placement_changes(const std::vector<SpawnChange>& produced,
                                                      aoc::storage::pg::GatherableSpawnChanges& persisted) const {
    // Equal deadlines can hide and retire in one step: an explicit hidden
    // retirement and its world Remove must still delete the durable id once.
    const std::set<uint64_t> retired(persisted.removed.begin(), persisted.removed.end());
    for (const auto& c : produced) {
        if (c.kind == SpawnChange::Kind::Remove) {
            // Visible removal is not durable retirement while replacement
            // still owns the harvested placement and its two deadlines.
            if (!placements_.contains(c.placement_id) && !retired.contains(c.placement_id))
                persisted.removed.push_back(c.placement_id);
            continue;
        }
        if (c.kind != SpawnChange::Kind::Add) continue;
        const auto it = placements_.find(c.placement_id);
        if (it == placements_.end()) continue;  // defensive -- make_add always inserts first
        persisted.added.push_back({c.placement_id, spawners_[it->second.spawner_index].def().id, c.rarity, c.def_id,
                                   c.component_ref.foliage_name, c.component_ref.foliage_name_number,
                                   c.component_ref.uuid_name, c.component_ref.uuid_number, c.instance_key});
    }
}

void GatherableSpawnService::restore(const aoc::storage::pg::GatherableSpawnSnapshot& snapshot, double now) {
    tick_vacated(now);
    apply_node_levels(std::nullopt);

    std::map<uint64_t, size_t> spawner_index_of_id;
    for (size_t i = 0; i < spawners_.size(); ++i) spawner_index_of_id[spawners_[i].def().id] = i;

    // (component ref, instance key) -> this run's own instance id -- a
    // rebuilt index is free to renumber ids, so a restore always looks the
    // ref+key back up rather than trusting the number a previous run saved
    // (GatherableSpawnPlacementRecord's own comment,
    // storage/postgres/gatherable_spawn_store.h).
    std::map<std::pair<aoc::world::GatherableComponentRef, int32_t>, uint32_t> instance_of;
    for (uint32_t i = 0; i < index_.instances().size(); ++i) {
        const auto& inst = index_.instances()[i];
        instance_of[{index_.component(inst.ref.component_index), inst.ref.instance_key}] = i;
    }
    // Co-located foliage instances are one placement, on the kept (lowest) id (GatherableSpawnIndex::build): a database
    // written before that, with a node on the twin's own id, restores it onto the kept instance of its spot. That one
    // suppresses every instance there (SpawnChange::siblings) and takes the spot, where the twin's id would suppress
    // only itself and leave the kept twin's foliage standing at the same x/y with its id free for a second node.
    for (uint32_t i = 0; i < index_.instances().size(); ++i)
        for (const auto& sibling : index_.instances()[i].siblings)
            instance_of[{sibling.component_ref, sibling.instance_key}] = i;

    // A row or placement of a spawner this run no longer runs would otherwise stay in the store and be counted again on
    // every boot, and a dropped placement's id would be minted again (the insert is `on conflict do nothing`, so the
    // new placement would be lost behind the stale row): every snapshot id is skipped by next_placement_id_, and every
    // dropped row and placement is deleted.
    aoc::storage::pg::GatherableSpawnChanges persisted;
    size_t dropped_rows = 0;
    std::set<std::pair<size_t, uint8_t>> restored_rows;
    // A row saved under another fill than its kind has now (a band changed in the config, or by a live rate, while the server
    // was down): its quota belongs to the old band, so it is rolled again below, the way a thinned row is, instead of
    // waiting up to a day for its own re-roll. A row saved before the fill was (0) keeps its quota.
    std::set<std::pair<size_t, uint8_t>> band_moved;
    reshuffle_ = aoc::live_rates::factor(aoc::live_rates::Rate::GatherReshuffle);  // the saved due times are kept as they are
    for (const auto& row : snapshot.rows) {
        const auto sp = spawner_index_of_id.find(row.spawner_id);
        if (sp == spawner_index_of_id.end()) {  // spawner no longer live
            ++dropped_rows;
            if (store_) persisted.removed_rows.push_back(row);
            continue;
        }
        spawners_[sp->second].set_quota(row.rarity, static_cast<size_t>(row.quota), quota_scale_);
        row_timers_.push_back({sp->second, row.rarity, row.due_at_epoch_s});
        restored_rows.insert({sp->second, row.rarity});
        const double fill = spawners_[sp->second].kind_fill();
        if (row.fill > 0.0 && spawners_[sp->second].banded() && std::abs(fill - row.fill) > 0.01 * row.fill)
            band_moved.insert({sp->second, row.rarity});
    }

    std::vector<SpawnChange> to_publish;
    size_t dropped_placements = 0, over_band = 0, too_close = 0, too_close_other = 0, on_hosted = 0;
    std::set<std::pair<size_t, uint8_t>> thinned;  // restored rows that lost a placement to the spacing (topped up below)
    const auto drop = [&](const aoc::storage::pg::GatherableSpawnPlacementRecord& dropped, size_t& count) {
        ++count;
        if (store_) persisted.removed.push_back(dropped.placement_id);
    };
    for (const auto& p : snapshot.placements) {
        next_placement_id_ = std::max(next_placement_id_, p.placement_id + 1);
        const auto sp = spawner_index_of_id.find(p.spawner_id);
        if (sp == spawner_index_of_id.end()) { drop(p, dropped_placements); continue; }
        const aoc::world::GatherableComponentRef ref{p.foliage_name, p.foliage_number, p.uuid_name, p.uuid_number};
        const auto inst = instance_of.find({ref, p.instance_key});
        if (inst == instance_of.end()) { drop(p, dropped_placements); continue; }  // component/key gone from this index
        const size_t spawner_index = sp->second;
        const uint32_t instance_id = inst->second;
        auto& spawner = spawners_[spawner_index];
        // Today's rules (dynamic_gathering's band, a foliage kind's hosted pools) refuse what an earlier run placed:
        // counted apart, as on the first boot under a band most of a world restored before it is.
        if (!p.harvested && spawner.over_peak(instance_id)) { drop(p, over_band); continue; }
        // A spaced kind's spacing (issue #1500): the first placement of the snapshot wins, no level to forgive.
        if (!p.harvested && spawner.too_close(instance_id)) {
            drop(p, spawner.near_own_kind(instance_id) ? too_close : too_close_other);
            if (restored_rows.contains({spawner_index, p.rarity})) thinned.insert({spawner_index, p.rarity});
            continue;
        }
        if (spawner.hosted(instance_id)) { drop(p, on_hosted); continue; }
        if (!spawner.restore_standing({instance_id, p.def_id, p.rarity, p.harvested})) {
            drop(p, dropped_placements);  // already occupied -- defensive, a snapshot nothing else has touched yet
            continue;
        }
        const bool visible = !p.harvested ||
            ((!p.remove_at_epoch_s || *p.remove_at_epoch_s > now) &&
             (!p.replace_at_epoch_s || *p.replace_at_epoch_s > now));
        placements_[p.placement_id] = {spawner_index, instance_id, p.rarity, p.def_id, p.harvested, visible};
        placement_id_of_[{spawner_index, instance_id}] = p.placement_id;
        if (p.harvested) {
            // Fresh worlds have no old actor. Only a pre-removal placement
            // needs suppression and a world Remove; an overdue replacement
            // is left due, never re-based.
            if (visible) {
                to_publish.push_back(build_change(SpawnChange::Kind::Suppress, p.placement_id, spawner_index,
                                                  instance_id, p.rarity, p.def_id));
                if (p.remove_at_epoch_s) pending_removals_.push_back({p.placement_id, *p.remove_at_epoch_s});
            }
            if (p.replace_at_epoch_s)
                pending_replacements_.push_back({p.placement_id, spawner_index, instance_id, *p.replace_at_epoch_s});
        } else {
            to_publish.push_back(build_change(SpawnChange::Kind::Add, p.placement_id, spawner_index, instance_id,
                                              p.rarity, p.def_id));
        }
    }

    // A row that lost placements to the spacing is topped up at once, the way a node level gain or a live factor change tops
    // a row up: its quota rolled afresh under the current `fill()`, placed up to it, nothing retired. The restored placements
    // hold their spots by now, so a replacement stands clear of every one of them and of the rows topped up before it. The
    // row is written once, with its new quota; a restore that dropped nothing for the spacing does none of this.
    std::vector<SpawnChange> topped_up;
    thinned.insert(band_moved.begin(), band_moved.end());
    for (const auto& [si, rarity] : thinned) {
        evaluate_and_emit(si, rarity, topped_up, /*retire=*/false);
        if (!store_) continue;
        for (const auto& timer : row_timers_)
            if (timer.spawner_index == si && timer.rarity == rarity)
                persisted.rows.push_back({spawners_[si].def().id, rarity, static_cast<int32_t>(spawners_[si].quota_of(rarity)),
                                          timer.due_at, spawners_[si].kind_fill()});
    }
    if (store_ && !topped_up.empty()) append_placement_changes(topped_up, persisted);
    for (auto& change : topped_up) to_publish.push_back(std::move(change));

    // Any live (spawner, rarity) row absent from the snapshot (e.g. a spawner added or re-enabled after an earlier run
    // pruned its rows) is booted now, after restored placements have reserved their instances and placement ids.
    std::vector<SpawnChange> booted_changes;
    size_t booted_rows = 0, booted_placements = 0;
    ShortRows short_rows;
    for (size_t si = 0; si < spawners_.size(); ++si) {
        for (const auto& row : spawners_[si].def().rarity_rows) {
            if (restored_rows.contains({si, row.rarity})) continue;
            const auto result = evaluate_and_emit(si, row.rarity, booted_changes);
            ++booted_rows;
            booted_placements += result.placed;
            short_rows.note(spawners_[si].def().name, row.rarity, result);
            const double interval = aoc::world::roll_uniform_double(rng_, row.freq_min_s, row.freq_max_s) * reshuffle_;
            const double due_at = now + aoc::world::roll_uniform_double(rng_, 0.0, interval);
            row_timers_.push_back({si, row.rarity, due_at});
            if (store_)
                persisted.rows.push_back(
                    {spawners_[si].def().id, row.rarity, static_cast<int32_t>(spawners_[si].quota_of(row.rarity)),
                     due_at, spawners_[si].kind_fill()});
        }
    }
    if (store_ && !booted_changes.empty()) append_placement_changes(booted_changes, persisted);
    for (auto& c : booted_changes) to_publish.push_back(std::move(c));

    publish(std::move(to_publish));
    persist(std::move(persisted));
    spdlog::info("[GatherableSpawns] restored {} row timer(s), {} placement(s)", row_timers_.size(),
                placements_.size());
    if (!band_moved.empty())
        spdlog::info("[GatherableSpawns] restore: {} row(s) saved under another band rolled again at once ({} placement(s) "
                     "added, the thinned rows' among them)", band_moved.size(), topped_up.size());
    if (booted_rows)
        spdlog::info("[GatherableSpawns] restore: booted {} missing row(s), {} placement(s)", booted_rows,
                     booted_placements);
    if (short_rows.count)
        spdlog::warn("[GatherableSpawns] restore: {} of {} booted row(s) placed below their own quota (pool taken by "
                     "another pool's rows): {}", short_rows.count, booted_rows, short_rows.names);
    if (dropped_rows || dropped_placements)
        spdlog::warn("[GatherableSpawns] restore: {} row(s), {} placement(s) dropped (spawner or instance no longer"
                    " in this run's own index)",
                    dropped_rows, dropped_placements);
    if (over_band || too_close || too_close_other || on_hosted)
        spdlog::info("[GatherableSpawns] restore: {} placement(s) dropped as their place already holds its kind's "
                    "band at its highest node level (dynamic_gathering), {} as a node of their own kind already stands within "
                    "its spacing, {} as a node of another spaced kind stands within the cross distance, {} on a stone of a pool "
                    "their kind's foliage hosts; the rows refill inside the rules (rows that lost placements to a spacing were "
                    "topped up at once)",
                    over_band, too_close, too_close_other, on_hosted);
}

// ── GatherableSpawnApplier ──────────────────────────────────────────────

GatherableSpawnApplier::GatherableSpawnApplier(GatherableSpawnService& worker, IGatherableSpawnApplierSink& sink,
                                               double visibility_radius_cm)
    : worker_(worker), sink_(sink), visibility_radius_cm_(visibility_radius_cm) {}

void GatherableSpawnApplier::tick(::ClientTable& clients, double now_seconds, int population_tick_ms) {
    apply_changes(clients);
    // Materialisation/dematerialisation on the population cadence, not
    // every combat tick -- a scan of the whole standing set (~83k nodes at
    // world scale) for every connected player was ~15.7 ms/tick at 20
    // players; the grid query below is per player, not per placement, but
    // still only worth paying at the same cadence GatherableActors::tick/
    // tick_foliage_cells already run suppression/open-close on.
    if (now_seconds >= next_materialization_tick_) {
        next_materialization_tick_ = now_seconds + population_tick_ms / 1000.0;
        update_materialization(clients);
    }
    harvest_scan(now_seconds);
}

std::vector<GatherableSpawnApplier::NearbyPlacement> GatherableSpawnApplier::nearest(double x_cm, double y_cm, size_t n,
                                                                                      const std::string& filter) const {
    const auto lower = [](std::string t) {
        for (auto& c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return t;
    };
    const auto needle = lower(filter);
    std::vector<NearbyPlacement> out;
    for (const auto& [id, s] : standing_) {
        if (!needle.empty() && lower(s.def_name).find(needle) == std::string::npos &&
            lower(s.spawner_name).find(needle) == std::string::npos)
            continue;
        out.push_back(view_of(id, s, x_cm, y_cm));
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.distance_cm < b.distance_cm; });
    if (out.size() > n) out.resize(n);
    return out;
}

std::optional<std::array<double, 3>> GatherableSpawnApplier::position_of(uint64_t placement_id) const {
    const auto it = standing_.find(placement_id);
    if (it == standing_.end()) return std::nullopt;
    return std::array<double, 3>{it->second.x_cm, it->second.y_cm, it->second.z_cm};
}

GatherableSpawnApplier::NearbyPlacement GatherableSpawnApplier::view_of(uint64_t placement_id, const Standing& s,
                                                                        double from_x_cm, double from_y_cm) {
    return {placement_id, s.def_name, s.spawner_name, s.rarity, s.x_cm, s.y_cm, s.z_cm,
            std::hypot(s.x_cm - from_x_cm, s.y_cm - from_y_cm), s.harvested, s.materialized,
            s.materialized ? s.actor_id : 0};
}

std::vector<GatherableSpawnApplier::NearbyPlacement> GatherableSpawnApplier::within(double x_cm, double y_cm,
                                                                                     double radius_cm) const {
    std::vector<NearbyPlacement> out;
    if (radius_cm < 0) {
        for (const auto& [id, s] : standing_) out.push_back(view_of(id, s, x_cm, y_cm));
        return out;
    }
    for (const auto id : nearby_standing(x_cm, y_cm, radius_cm)) out.push_back(view_of(id, standing_.at(id), x_cm, y_cm));
    return out;
}

std::optional<GatherableSpawnApplier::NearbyPlacement> GatherableSpawnApplier::find(uint64_t placement_id) const {
    const auto it = standing_.find(placement_id);
    if (it == standing_.end()) return std::nullopt;
    return view_of(placement_id, it->second, it->second.x_cm, it->second.y_cm);
}

bool GatherableSpawnApplier::mark_harvested(uint64_t placement_id, double now_seconds) {
    const auto it = standing_.find(placement_id);
    if (it == standing_.end() || it->second.harvested || it->second.materialized) return false;
    it->second.harvested = true;
    worker_.report_harvest(placement_id, now_seconds);
    return true;
}

void GatherableSpawnApplier::apply_changes(::ClientTable& clients) {
    const auto suppress_all = [&](const SpawnChange& change) -> bool {
        if (!sink_.suppress(change.component_ref, change.instance_key)) return false;
        for (size_t i = 0; i < change.siblings.size(); ++i) {
            if (!sink_.suppress(change.siblings[i].component_ref, change.siblings[i].instance_key)) {
                for (size_t j = 0; j < i; ++j) {
                    sink_.restore(change.siblings[j].component_ref, change.siblings[j].instance_key);
                }
                sink_.restore(change.component_ref, change.instance_key);
                return false;
            }
        }
        return true;
    };

    for (auto& change : worker_.drain_changes()) {
        if (change.kind == SpawnChange::Kind::Add) {
            if (!suppress_all(change)) {
                worker_.reject(change.placement_id);
                continue;
            }
            Standing s;
            s.def_id = change.def_id; s.def_name = change.def_name; s.spawner_name = change.spawner_name;
            s.rarity = change.rarity;
            s.x_cm = change.x_cm; s.y_cm = change.y_cm; s.z_cm = change.z_cm;
            s.leans_with_ground = change.leans_with_ground;
            if (const auto prev = standing_.find(change.placement_id); prev != standing_.end()) {
                if (const auto prev_grid = standing_grid_.find(cell_key(prev->second.x_cm, prev->second.y_cm));
                    prev_grid != standing_grid_.end()) {
                    std::erase_if(prev_grid->second,
                                  [&](const GridEntry& e) { return e.placement_id == change.placement_id; });
                    if (prev_grid->second.empty()) standing_grid_.erase(prev_grid);
                }
            }
            auto& stored = (standing_[change.placement_id] = std::move(s));
            auto& cell = standing_grid_[cell_key(stored.x_cm, stored.y_cm)];
            const auto existing = std::find_if(cell.begin(), cell.end(),
                                               [&](const GridEntry& e) { return e.placement_id == change.placement_id; });
            if (existing == cell.end()) {
                cell.push_back({change.placement_id, stored.x_cm, stored.y_cm, &stored,
                                !stored.materialized && !stored.harvested});
            } else {
                existing->x_cm = stored.x_cm;
                existing->y_cm = stored.y_cm;
                existing->standing = &stored;
                existing->available = !stored.materialized && !stored.harvested;
            }
        } else if (change.kind == SpawnChange::Kind::Suppress) {
            // No actor or grid entry. Keep only the
            // harvested suppression so Remove releases it exactly once.
            // A refused suppression belongs elsewhere (or is Empty): do not
            // restore it later or discard the durable respawn timer.
            if (standing_.contains(change.placement_id) || !suppress_all(change)) continue;
            Standing s;
            s.def_id = change.def_id; s.def_name = change.def_name; s.spawner_name = change.spawner_name;
            s.rarity = change.rarity;
            s.x_cm = change.x_cm; s.y_cm = change.y_cm; s.z_cm = change.z_cm;
            s.harvested = true;
            standing_[change.placement_id] = s;
        } else if (change.kind == SpawnChange::Kind::Remove) {
            const auto it = standing_.find(change.placement_id);
            if (it == standing_.end()) continue;
            if (it->second.materialized) {
                sink_.despawn_node(it->second.actor_id, clients);
                actor_to_placement_.erase(it->second.actor_id);
            }
            // A harvested rare/journeyman node transitions its underlying painted
            // foliage into Empty + normal regrowth (#1915) instead of snapping it
            // back to full-grown Adult via `restore`. Unharvested removals (e.g.
            // quota rerolls) still restore the untouched painted node immediately.
            const bool was_harvested = it->second.harvested;
            const auto release = [&](const aoc::world::GatherableComponentRef& ref, int32_t key) {
                if (was_harvested) sink_.release_harvested(ref, key);
                else sink_.restore(ref, key);
            };
            release(change.component_ref, change.instance_key);
            for (const auto& sib : change.siblings) {
                release(sib.component_ref, sib.instance_key);
            }
            if (const auto grid_it = standing_grid_.find(cell_key(it->second.x_cm, it->second.y_cm));
                grid_it != standing_grid_.end()) {
                std::erase_if(grid_it->second,
                              [&](const GridEntry& e) { return e.placement_id == change.placement_id; });
                if (grid_it->second.empty()) standing_grid_.erase(grid_it);
            }
            standing_.erase(it);
        }
    }
}

void GatherableSpawnApplier::update_materialization(::ClientTable& clients) {
    // Collect active connected player coordinates once into a contiguous buffer so
    // Pass 1 avoids O(M * N) ClientTable walks and optional checks.
    std::vector<std::array<double, 2>> active_players;
    active_players.reserve(clients.size());
    for (auto& [key, cs] : clients) {
        (void)key;
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !cs.position_current) continue;
        active_players.push_back({(*cs.position_current)[0], (*cs.position_current)[1]});
    }
    if (active_players.empty() && actor_to_placement_.empty()) return;

    // Pass 1: dematerialize whatever no connected player is within 1.25x
    // visibility_radius_cm_ of any more -- scoped to what is actually
    // materialized (actor_to_placement_) and accelerated via PlayerProximityGrid
    // (`O(N + M)` instead of `O(M * N)`).
    std::vector<MaterializedRef> to_dematerialize;
    const double close = visibility_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
    proximity_grid_.rebuild(active_players, close);
    for (const auto& [actor_id, ref] : actor_to_placement_) {
        (void)actor_id;
        if (!ref.standing) continue;
        if (!proximity_grid_.any_within(ref.standing->x_cm, ref.standing->y_cm, close)) {
            to_dematerialize.push_back(ref);
        }
    }
    for (const auto& ref : to_dematerialize) {
        Standing* s = ref.standing;
        sink_.despawn_node(s->actor_id, clients);
        actor_to_placement_.erase(s->actor_id);
        s->materialized = false;
        s->actor_id = 0;
        set_grid_available(s->x_cm, s->y_cm, ref.placement_id, !s->harvested);
    }

    // Pass 2: materialize whatever a connected player is now within
    // visibility_radius_cm_ of -- iterate standing_grid_ buckets directly using
    // cache-local `e.available` so steady-state materialized/harvested entries
    // are skipped without touching scattered `standing_` map nodes.
    if (active_players.empty() || visibility_radius_cm_ < 0) return;
    const double size = visibility_radius_cm_ > 0 ? visibility_radius_cm_ : 1.0;
    const double r2 = visibility_radius_cm_ * visibility_radius_cm_;
    size_t materialized_this_pass = 0;
    const auto capped = [&] {
        return max_materializations_per_pass_ > 0 && materialized_this_pass >= max_materializations_per_pass_;
    };
    for (const auto& player : active_players) {
        if (capped()) break;
        const double px = player[0], py = player[1];
        const auto bx0 = static_cast<int32_t>(std::floor((px - visibility_radius_cm_) / size));
        const auto bx1 = static_cast<int32_t>(std::floor((px + visibility_radius_cm_) / size));
        const auto by0 = static_cast<int32_t>(std::floor((py - visibility_radius_cm_) / size));
        const auto by1 = static_cast<int32_t>(std::floor((py + visibility_radius_cm_) / size));
        for (int32_t bx = bx0; bx <= bx1 && !capped(); ++bx) {
            for (int32_t by = by0; by <= by1 && !capped(); ++by) {
                const auto grid_it = standing_grid_.find(pack_cell(bx, by));
                if (grid_it == standing_grid_.end()) continue;
                for (auto& e : grid_it->second) {
                    if (capped()) break;
                    if (!e.available) continue;
                    const double dx = e.x_cm - px, dy = e.y_cm - py;
                    if (dx * dx + dy * dy > r2) continue;
                    Standing& s = *e.standing;
                    if (s.materialized || s.harvested) {
                        e.available = false;
                        continue;
                    }
                    // Retail's rare on a Basalt or Granite rock opens with the rock's own lean, its up axis on the normal
                    // of the landscape or of the cliff or rock mesh the rock stands on (world/gathering/ground_lean.h);
                    // upright, a shallow ore sinks into a slope. Cached per Standing so players riding in and out of
                    // range never repeat terrain/BVH floor raycasts on the same placement.
                    if (lean_with_ground_ && s.leans_with_ground && !s.lean_computed) {
                        aoc::world::FloorsAt floors;
                        if (lean_with_floors_) floors = [this](double x, double y) { return sink_.floors(x, y); };
                        s.cached_lean = aoc::world::host_lean_pyr_deg(
                            [this](double x, double y) { return sink_.ground(x, y); },
                            floors, s.x_cm, s.y_cm, s.z_cm);
                        s.lean_computed = true;
                    }
                    const std::optional<std::array<double, 3>> lean =
                        (lean_with_ground_ && s.leans_with_ground) ? s.cached_lean : std::nullopt;
                    if (const auto actor = sink_.spawn_node(s.def_id, s.rarity, s.x_cm, s.y_cm, s.z_cm, lean)) {
                        s.materialized = true;
                        s.actor_id = actor;
                        e.available = false;
                        actor_to_placement_[actor] = {e.placement_id, &s};
                        ++materialized_this_pass;
                    }
                }
            }
        }
    }
    // If the per-pass cap stopped early, resume on the very next combat tick rather than waiting population_tick_ms.
    if (capped()) next_materialization_tick_ = 0.0;
}

void GatherableSpawnApplier::set_grid_available(double x_cm, double y_cm, uint64_t placement_id, bool available) {
    const auto grid_it = standing_grid_.find(cell_key(x_cm, y_cm));
    if (grid_it == standing_grid_.end()) return;
    for (auto& e : grid_it->second) {
        if (e.placement_id == placement_id) {
            e.available = available;
            break;
        }
    }
}

void GatherableSpawnApplier::harvest_scan(double now_seconds) {
    for (const auto actor_id : sink_.take_harvested_actor_ids()) {
        const auto it = actor_to_placement_.find(actor_id);
        if (it == actor_to_placement_.end()) continue;  // not one of ours (a GM `!gatherable` node, say)
        worker_.report_harvest(it->second.placement_id, now_seconds);
        if (it->second.standing) {
            it->second.standing->harvested = true;
            set_grid_available(it->second.standing->x_cm, it->second.standing->y_cm,
                               it->second.placement_id, false);
        }
    }
}

uint64_t GatherableSpawnApplier::cell_key(double x_cm, double y_cm) const {
    const double size = visibility_radius_cm_ > 0 ? visibility_radius_cm_ : 1.0;
    return pack_cell(static_cast<int32_t>(std::floor(x_cm / size)),
                     static_cast<int32_t>(std::floor(y_cm / size)));
}

std::vector<uint64_t> GatherableSpawnApplier::nearby_standing(double x_cm, double y_cm, double radius_cm) const {
    std::vector<uint64_t> out;
    if (radius_cm < 0) return out;
    const double size = visibility_radius_cm_ > 0 ? visibility_radius_cm_ : 1.0;
    const auto bx0 = static_cast<int32_t>(std::floor((x_cm - radius_cm) / size));
    const auto bx1 = static_cast<int32_t>(std::floor((x_cm + radius_cm) / size));
    const auto by0 = static_cast<int32_t>(std::floor((y_cm - radius_cm) / size));
    const auto by1 = static_cast<int32_t>(std::floor((y_cm + radius_cm) / size));
    const double r2 = radius_cm * radius_cm;
    for (int32_t bx = bx0; bx <= bx1; ++bx) {
        for (int32_t by = by0; by <= by1; ++by) {
            const auto it = standing_grid_.find(pack_cell(bx, by));
            if (it == standing_grid_.end()) continue;
            for (const auto& e : it->second) {
                const double dx = e.x_cm - x_cm, dy = e.y_cm - y_cm;
                if (dx * dx + dy * dy <= r2) out.push_back(e.placement_id);
            }
        }
    }
    return out;
}

// ── Real-use construction ───────────────────────────────────────────────

GatherableSpawnRuntime::GatherableSpawnRuntime(const aoc::world::GatheringCatalog& gathering_catalog,
                                               const aoc::world::GatherableActorPidCatalog& pid_catalog,
                                               const aoc::world::GatheringTuning& tuning,
                                               std::optional<double> respawn_override_seconds, uint32_t rng_seed,
                                               IGatherableSpawnApplierSink& sink, double visibility_radius_cm,
                                               std::optional<std::string> database_url,
                                               std::function<std::optional<int>(uint64_t)> certification_tier)
    : service_(std::make_unique<GatherableSpawnService>(
          [&pid_catalog](uint64_t id) { return pid_catalog.find(id) != nullptr; },
          [&gathering_catalog](uint64_t id) { return aoc::world::gatherable_def_timing(gathering_catalog, id); },
          rng_seed, tuning.rare_spawn_quota_scale.enabled ? tuning.rare_spawn_quota_scale.scale : 1.0,
          respawn_override_seconds, std::move(database_url))),
      applier_(*service_, sink, visibility_radius_cm) {
    service_->set_dynamic_gathering(tuning.dynamic_gathering);
    service_->set_node_level_rule(
        tuning.node_level_spawn_bonus,
        [&gathering_catalog, certification_tier = std::move(certification_tier)](uint64_t def_id) {
            return aoc::world::gatherable_def_resource_tier(gathering_catalog, def_id, certification_tier);
        });
}

void GatherableSpawnRuntime::start(std::filesystem::path design_directory,
                                   const aoc::world::GatheringCatalog& gathering_catalog,
                                   const aoc::world::FoliageCellCatalog& foliage_cells,
                                   const aoc::world::FoliageInstancePositionCatalog& foliage_instances,
                                   std::function<double()> clock) {
    service_->start(std::move(design_directory), gathering_catalog, foliage_cells, foliage_instances, std::move(clock));
}

void GatherableSpawnRuntime::stop() { service_->stop(); }

void GatherableSpawnRuntime::tick(::ClientTable& clients, double now_seconds, int population_tick_ms) {
    applier_.tick(clients, now_seconds, population_tick_ms);
}

}  // namespace aoc::net
