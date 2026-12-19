// Out-of-line bodies for world/gathering/gatherable_spawner.h -- see that
// header for the architecture comment. Split out so a change to the
// evaluation/placement logic recompiles this one translation unit (built
// into the aoc_gathering static library, CMakeLists.txt) rather than every
// TU that includes this header.
#include "world/gathering/gatherable_spawner.h"

#include "world/gathering/gathering.h"

#include <algorithm>
#include <set>
#include <cmath>
#include <utility>

namespace aoc::world {

namespace {
constexpr double kHalfANode = 0.5;  // below it nearest rounding gives 0
// The retail floor's asks past the band (#1887): of this many free candidates drawn at random (in at most kSpreadDraws draws), the
// one farthest from the kind's own nodes stands -- best-candidate sampling, so the nodes past the band spread over the pool rather
// than pile where its stones are dense. Measured on the shipped map in test_gathering_spawn_coverage ("Retail floor").
constexpr int kSpreadPicks = 8;
constexpr int kSpreadDraws = 64;
}  // namespace

GatherableActorDefTiming gatherable_def_timing(const GatheringCatalog& catalog, uint64_t def_id) {
    GatherableActorDefTiming timing;
    if (const auto* def = catalog.gatherable_actor_def(def_id)) {
        timing.override_respawn_duration_s = def->override_respawn_duration;
        if (def->foliage_data_id)
            if (const auto* fd = catalog.foliage_data(*def->foliage_data_id)) timing.empty_duration_s = fd->empty_duration;
    }
    return timing;
}

uint8_t gatherable_def_resource_tier(const GatheringCatalog& catalog, uint64_t def_id,
                                      const std::function<std::optional<int>(uint64_t)>& certification_tier) {
    const auto* def = catalog.gatherable_actor_def(def_id);
    const auto* interaction = def ? catalog.interaction(def->interaction_id) : nullptr;
    if (!interaction || !certification_tier) return 0;
    const auto tier = certification_tier(interaction->certification_id);
    return tier && *tier >= 0 ? static_cast<uint8_t>(*tier + 1) : 0;
}

GatherableSpawner::GatherableSpawner(const GatherableSpawnIndex& index, const GatherableSpawnerDef& def,
                                     std::set<uint32_t>& shared_occupied)
    : index_(index), def_(def), entry_mean_(def.weighted_location_tags.size(), 1.0), occupied_(shared_occupied) {}

bool GatherableSpawner::set_bias(const GatherablePlacementBias& bias) {
    std::vector<double> means(def_.weighted_location_tags.size(), 1.0);
    std::vector<double> held;
    bool any_raised = false;
    for (size_t i = 0; i < means.size(); ++i) {
        const auto& pool = index_.candidates(def_.weighted_location_tags[i].candidate_list_index);
        if (pool.empty()) continue;
        double sum = 0.0;
        for (const auto id : pool) {
            const double multiplier = bias.of(id);
            held.push_back(multiplier);
            any_raised = any_raised || multiplier != 1.0;
            sum += multiplier;
        }
        means[i] = sum / static_cast<double>(pool.size());
    }
    // Compared candidate by candidate, not by the means: two zones trading
    // levels can leave every mean where it was and still move the nodes.
    const bool changed = candidate_multiplier_.empty() ? any_raised : held != candidate_multiplier_;
    bias_ = bias;
    bias_max_ = *std::max_element(bias.multiplier.begin(), bias.multiplier.end());
    entry_mean_ = std::move(means);
    candidate_multiplier_ = std::move(held);
    return changed;
}

double GatherableSpawner::entry_mass(size_t entry_index, bool flat) const {
    const auto& entry = def_.weighted_location_tags[entry_index];
    return (flat ? 1.0 : entry.weight) * static_cast<double>(index_.candidates(entry.candidate_list_index).size());
}

double GatherableSpawner::entry_weight(size_t entry_index, bool flat) const {
    return entry_mass(entry_index, flat) * entry_mean_[entry_index];
}

double GatherableSpawner::quota_factor() const {
    if (!bias_ || entry_mean_.empty()) return 1.0;
    double weights = 0.0;
    for (const auto& entry : def_.weighted_location_tags)
        if (!index_.candidates(entry.candidate_list_index).empty()) weights += entry.weight;
    const bool flat = weights <= 0.0;
    // An entry with no candidate has no mass, so it has no say in the mean.
    double plain = 0.0, biased = 0.0;
    for (size_t i = 0; i < entry_mean_.size(); ++i) {
        plain += entry_mass(i, flat);
        biased += entry_weight(i, flat);
    }
    return plain > 0.0 ? biased / plain : 1.0;
}

size_t GatherableSpawner::quota_of(uint8_t rarity) const {
    const auto it = quota_by_rarity_.find(rarity);
    return it == quota_by_rarity_.end() ? 0 : it->second;
}

void GatherableSpawner::set_quota(uint8_t rarity, size_t quota, double quota_scale) {
    const auto* row = find_row(def_, rarity);
    quota_by_rarity_[rarity] = row ? std::min(quota, share_of(*row, quota_scale)) : quota;
}

size_t GatherableSpawner::share_of(const GatherableRarityRow& row, double quota_scale) const {
    if (row.pool_share == static_cast<size_t>(-1)) return row.pool_share;   // a row build() never saw
    // The bias raises the row's ask the way it raises a rolled quota; where
    // the pool still holds the raised asks the row gets its raised quota,
    // where it does not the split share stays what it was.
    const double scale = quota_scale * quota_factor();
    return scale == 1.0 ? row.pool_share : index_.pool_share(def_, row, scale);
}

GatherableEvaluationResult GatherableSpawner::evaluate_row(std::mt19937& rng, uint8_t rarity, double quota_scale,
                                                            const std::function<bool(uint64_t)>& has_pid,
                                                            std::vector<uint32_t>* freed_instances,
                                                            std::vector<GatherableSpawnedNode>* placed_instances,
                                                            bool retire, bool reroll_quota) {
    GatherableEvaluationResult result;
    const auto* row = find_row(def_, rarity);
    if (!row) return result;

    // Whatever a rejected placement of this row blocked since the last
    // call is back in play for this call's own fresh pick.
    if (const auto blocked = blocked_by_rarity_.find(rarity); retire && blocked != blocked_by_rarity_.end()) {
        for (const auto instance_id : blocked->second) occupied_.erase(instance_id);
        blocked_by_rarity_.erase(blocked);
    }

    std::vector<GatherableSpawnedNode> kept;
    kept.reserve(standing_.size());
    for (auto& node : standing_) {
        if (!retire || node.rarity != rarity || node.harvested) {
            kept.push_back(node);
            continue;
        }
        occupied_.erase(node.instance_id);
        if (kind_) {
            kind_->remove(node.instance_id);
            kind_->vacate(node.instance_id);  // a re-roll must not put a node back on the spot it just left
        }
        if (freed_instances) freed_instances->push_back(node.instance_id);
        ++result.retired;
    }
    standing_ = std::move(kept);

    const auto defs = eligible_defs(has_pid);

    size_t quota = 0;
    if (reroll_quota) {
        const int32_t rolled_qty = roll_int(rng, row->qty_min, row->qty_max);
        const double fill = kind_ ? kind_->fill() : 1.0;  // the row's share of what its kind's bands hold
        const double asked = std::max(0.0, rolled_qty * quota_scale * quota_factor() * fill);
        // A product under half a node rounds to 0 for ever (nearest rounding), and a kind whose room is a node or two (rows asked
        // x0.004, `Plant_GraveLily`) would never stand: where `fill` scales the ask and the product is under 0.5 the row stands
        // with the probability of the product, so the expected quota there is the product, for every row, no kind special-cased.
        // Everything from 0.5 up rounds to nearest as ever (rounding every product at random leaves the same totals but a
        // quota the row's pool can not always hold, and the shortfall of the kinds on a shared pool grows).
        const auto rolled = static_cast<size_t>(fill < 1.0 && asked < kHalfANode ? round_up_at_random(rng, asked) : std::llround(asked));
        // Never past the row's fair share of the pools it shares with other rows
        // (GatherableRarityRow::pool_share), at this scale: a whole pool no
        // longer goes to whichever row happens to be evaluated first.
        quota = std::min(rolled, share_of(*row, quota_scale));
        quota_by_rarity_[rarity] = quota;
    } else {
        quota = std::min(quota_of(rarity), share_of(*row, quota_scale));
    }
    result.quota = quota;

    const size_t placed_before = standing_.size();
    size_t have = standing_count(rarity);
    // The vacated spot block is soft: the row asks with it first, and only when no entry has a free candidate left does it ask once
    // more without it, so a row never stands short because of it. Under the retail floor the band and the spacing are soft the same
    // way: an ask past the band, then one without any rule, so the row stands retail's count.
    for (const Relax relax : {Relax::none, Relax::block, Relax::band, Relax::all}) {
        if (have >= quota) break;
        if (relax == Relax::block && !(kind_ && kind_->vacated_held())) continue;
        if (relax > Relax::block && !(kind_ && kind_->retail_floor())) continue;
        std::vector<bool> excluded_entries(def_.weighted_location_tags.size(), false);
        while (have < quota) {
            const auto attempt = place_cluster(*row, quota - have, defs, rng, excluded_entries, relax);
            if (attempt.placed == 0) {
                if (!attempt.entry_index) break;  // nothing left to try -- a real shortfall
                if (*attempt.entry_index < excluded_entries.size()) excluded_entries[*attempt.entry_index] = true;
                continue;  // that entry's pool is exhausted; the others may still have room
            }
            have += attempt.placed;
            result.placed += attempt.placed;
        }
    }
    if (have < quota) ++result.shortfall;
    result.standing = have;
    if (placed_instances)
        for (size_t i = placed_before; i < standing_.size(); ++i) placed_instances->push_back(standing_[i]);
    return result;
}

bool GatherableSpawner::set_harvested(uint32_t instance_id, bool harvested) {
    for (auto& node : standing_)
        if (node.instance_id == instance_id) {
            node.harvested = harvested;
            return true;
        }
    return false;
}

std::optional<GatherableSpawnedNode> GatherableSpawner::replace(uint32_t instance_id, std::mt19937& rng,
                                                                 const std::function<bool(uint64_t)>& has_pid) {
    const auto it = std::find_if(standing_.begin(), standing_.end(),
                                  [instance_id](const auto& n) { return n.instance_id == instance_id; });
    if (it == standing_.end()) return std::nullopt;
    const uint8_t rarity = it->rarity;
    standing_.erase(it);
    occupied_.erase(instance_id);
    if (kind_) {
        kind_->remove(instance_id);
        kind_->vacate(instance_id);  // blocks the spot whether or not a replacement follows
    }

    const auto quota_it = quota_by_rarity_.find(rarity);
    const size_t quota = quota_it == quota_by_rarity_.end() ? 0 : quota_it->second;
    if (standing_count(rarity) >= quota) return std::nullopt;

    const auto defs = eligible_defs(has_pid);
    if (defs.empty()) return std::nullopt;

    // Under a band the place keeps its count: a free candidate of this spawner's own entries in the harvested
    // node's place, when it has one; anywhere, picked as ever, when it has none. The vacated spot block is soft: both
    // picks ask with it first, and only when neither finds a candidate do they ask again without it (`Relax::block`), taking the
    // candidate farthest from the held spots. Under the retail floor two more asks, past the band and then without any rule, stand
    // the node rather than lose it.
    const auto attempt = [&](Relax relax) -> std::optional<uint32_t> {
        if (kind_) {
            const auto& at = index_.instance(instance_id);
            std::vector<uint32_t> here;
            for (const auto id : index_.nearby(at.x_cm, at.y_cm, kind_->rule().place_cm * std::sqrt(2.0))) {
                if (id == instance_id || occupied_.count(id) || !kind_->same_place(id, instance_id)) continue;
                // This spawner's own pools and a hosted stone first (cheap): `crowded` reads the spacing's cells, and an
                // instance that no pool of this spawner holds must not pay for it.
                bool in_pool = false;
                for (const auto& entry : def_.weighted_location_tags) {
                    const auto& pool = index_.candidates(entry.candidate_list_index);
                    if (std::binary_search(pool.begin(), pool.end(), id)) {
                        in_pool = true;
                        break;
                    }
                }
                if (in_pool && !hosted(id) && !crowded_ignoring(id, relax)) here.push_back(id);
            }
            if (!here.empty()) {
                std::uniform_int_distribution<size_t> any(0, here.size() - 1);
                if (relax >= Relax::band && kind_->floor_spread()) {  // past the band: the farthest of a few from the kind's own nodes (kSpreadPicks)
                    uint32_t best = here[any(rng)];
                    double best_clearance = kind_->own_clearance(best, kind_->rule().place_cm);
                    for (int pick = 1; pick < kSpreadPicks; ++pick) {
                        const uint32_t id = here[any(rng)];
                        if (const double clearance = kind_->own_clearance(id, kind_->rule().place_cm); clearance > best_clearance) {
                            best = id;
                            best_clearance = clearance;
                        }
                    }
                    return best;
                }
                if (relax != Relax::block) return here[any(rng)];
                kind_->note_vacated_fallback();
                return *std::max_element(here.begin(), here.end(), [&](uint32_t a, uint32_t b) {
                    return kind_->vacated_clearance(a) < kind_->vacated_clearance(b);
                });
            }
        }
        // Under a band, an entry with no free candidate (its places full) gives way to the others, as in evaluate_row.
        std::vector<bool> excluded(def_.weighted_location_tags.size(), false);
        for (;;) {
            const auto* entry = pick_entry(rng, excluded);
            if (!entry) return std::nullopt;
            if (const uint32_t* free = pick_free(index_.candidates(entry->candidate_list_index), rng, instance_id, relax))
                return *free;
            if (!kind_) return std::nullopt;  // no band: one entry's try, as before bands
            excluded[static_cast<size_t>(entry - def_.weighted_location_tags.data())] = true;
        }
    };
    std::optional<uint32_t> picked = attempt(Relax::none);
    if (!picked && kind_ && kind_->vacated_held()) picked = attempt(Relax::block);
    if (!picked && kind_ && kind_->retail_floor()) picked = attempt(Relax::band);
    if (!picked && kind_ && kind_->retail_floor()) picked = attempt(Relax::all);
    if (!picked) return std::nullopt;

    occupied_.insert(*picked);
    const GatherableSpawnedNode node{*picked, draw_def(defs, rng), rarity, false};
    standing_.push_back(node);
    if (kind_) kind_->add(*picked);
    return node;
}

bool GatherableSpawner::restore_standing(const GatherableSpawnedNode& node) {
    if (occupied_.count(node.instance_id)) return false;
    // A node an earlier run left standing where its kind is now capped is dropped, not restored; a harvested one
    // keeps its place until it is gone, as any harvest does.
    // Judged at the band's peak (DynamicGatheringKind::over_peak), not its current max: the levels a restore runs
    // under may be stale or lower than the ones it was placed under, and a level lost despawns nothing.
    // A spacing is judged at once, with no peak: it does not depend on the node level (issue #1500, user decisions of
    // 2026-11-23), so there is no stale level to forgive, and the clusters of an earlier run would stand until their rows'
    // re-rolls otherwise.
    // Under the retail floor a node that stood past its band or inside the spacing (`Relax::band`, `Relax::all`) is kept: refused, it
    // would only be placed again.
    if (!node.harvested && !(kind_ && kind_->retail_floor()) && (over_peak(node.instance_id) || too_close(node.instance_id))) return false;
    if (hosted(node.instance_id)) return false;  // possibly the kind's own foliage (hosted_entries)
    occupied_.insert(node.instance_id);
    standing_.push_back(node);
    if (kind_) kind_->add(node.instance_id);
    return true;
}

bool GatherableSpawner::block(uint32_t instance_id, uint8_t rarity) {
    const auto it = std::find_if(standing_.begin(), standing_.end(),
                                  [instance_id](const auto& n) { return n.instance_id == instance_id; });
    if (it == standing_.end()) return false;
    standing_.erase(it);
    if (kind_) kind_->remove(instance_id);
    blocked_by_rarity_[rarity].push_back(instance_id);  // stays in occupied_ -- see evaluate_row's own release
    return true;
}

size_t GatherableSpawner::standing_count(uint8_t rarity) const {
    return static_cast<size_t>(
        std::count_if(standing_.begin(), standing_.end(), [rarity](const auto& n) { return n.rarity == rarity; }));
}

std::vector<uint64_t> GatherableSpawner::eligible_defs(const std::function<bool(uint64_t)>& has_pid) const {
    std::vector<uint64_t> defs;
    for (const auto& d : def_.gatherable_actor_def_ids)
        if (has_pid(d.id)) defs.push_back(d.id);
    return defs;
}

const GatherableWeightedEntry* GatherableSpawner::pick_entry(std::mt19937& rng, const std::vector<bool>& excluded) const {
    const auto& entries = def_.weighted_location_tags;
    std::vector<size_t> active;
    active.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i)
        if (i >= excluded.size() || !excluded[i]) active.push_back(i);
    if (active.empty()) return nullptr;
    double plain = 0.0;
    for (const auto i : active) plain += entries[i].weight;
    const bool flat = plain <= 0.0;
    double total = 0.0;
    for (const auto i : active) total += entry_weight(i, flat);
    if (total <= 0.0) {
        std::uniform_int_distribution<size_t> d(0, active.size() - 1);
        return &entries[active[d(rng)]];
    }
    std::uniform_real_distribution<double> d(0.0, total);
    double r = d(rng);
    for (const auto i : active) {
        const double weight = entry_weight(i, flat);
        if (r < weight) return &entries[i];
        r -= weight;
    }
    return &entries[active.back()];  // floating-point edge: r landed exactly on the total
}

const uint32_t* GatherableSpawner::pick_free(const std::vector<uint32_t>& pool, std::mt19937& rng,
                                              std::optional<uint32_t> exclude, Relax relax) const {
    if (pool.empty()) return nullptr;
    std::uniform_int_distribution<size_t> dist(0, pool.size() - 1);
    // Under a band with a minimum, a place below it is taken first; any place with room after. An ask past the band has no thin pass:
    // every place under its min was already offered, and a scan of the pool per node would cost the retail floor's boot seconds.
    for (const bool thin : {true, false}) {
        if (thin && !(kind_ && kind_->rule().min > 0 && relax < Relax::band)) continue;
        const auto fits = [&](uint32_t id) {
            return (!thin || kind_->wanting(id)) && !occupied_.count(id) && !(exclude && *exclude == id) &&
                   !crowded_ignoring(id, relax) && !hosted(id);
        };
        if (relax == Relax::block) {
            // The soft block's second ask: whatever fits but for the block, the one farthest from the held spots (the walk starts
            // at a random candidate, so ties go to a random one).
            const uint32_t* best = nullptr;
            double best_clearance = -1.0;
            const size_t from = dist(rng);
            for (size_t i = 0; i < pool.size(); ++i) {
                const size_t at = (from + i) % pool.size();
                if (!fits(pool[at])) continue;
                const double clearance = kind_->vacated_clearance(pool[at]);
                if (clearance > best_clearance) {
                    best = &pool[at];
                    best_clearance = clearance;
                }
            }
            if (best) {
                kind_->note_vacated_fallback();
                return best;
            }
            continue;
        }
        if (relax >= Relax::band && kind_ && kind_->floor_spread()) {
            // The retail floor's asks past the band: the farthest from the kind's own nodes of up to kSpreadPicks free candidates
            // drawn (at the node level's bias, as below). None in kSpreadDraws draws (a pool nearly full): the plain scan.
            const uint32_t* best = nullptr;
            double best_clearance = -1.0;
            std::uniform_real_distribution<double> accept(0.0, bias_max_);
            for (int draw = 0, picks = 0; draw < kSpreadDraws && picks < kSpreadPicks; ++draw) {
                const size_t at = dist(rng);
                if (!fits(pool[at]) || (bias_ && accept(rng) >= bias_->of(pool[at]))) continue;
                ++picks;
                if (const double clearance = kind_->own_clearance(pool[at], kind_->rule().place_cm); clearance > best_clearance) {
                    best = &pool[at];
                    best_clearance = clearance;
                }
            }
            if (best) return best;
        }
        if (bias_) {
            // A free candidate taken as often as its multiplier is of the
            // highest. A pool this cannot settle on in a few draws (nearly full,
            // or nearly all of it at multiplier 0) falls to the plain scan below
            // rather than leave the row short.
            constexpr int kBiasedDraws = 64;
            std::uniform_real_distribution<double> accept(0.0, bias_max_);
            for (int draw = 0; draw < kBiasedDraws; ++draw) {
                const size_t at = dist(rng);
                if (fits(pool[at]) && accept(rng) < bias_->of(pool[at])) return &pool[at];
            }
        }
        const size_t start = dist(rng);
        for (size_t i = 0; i < pool.size(); ++i) {
            const size_t at = (start + i) % pool.size();
            if (fits(pool[at])) return &pool[at];
        }
    }
    return nullptr;
}

uint64_t GatherableSpawner::draw_def(const std::vector<uint64_t>& eligible_defs, std::mt19937& rng) {
    std::uniform_int_distribution<size_t> d(0, eligible_defs.size() - 1);
    return eligible_defs[d(rng)];
}

int64_t GatherableSpawner::round_up_at_random(std::mt19937& rng, double value) {
    return value > 0.0 && roll_uniform_double(rng, 0.0, 1.0) < value ? 1 : 0;
}

int32_t GatherableSpawner::roll_int(std::mt19937& rng, int32_t lo, int32_t hi) {
    if (hi < lo) std::swap(lo, hi);
    return std::uniform_int_distribution<int32_t>(lo, hi)(rng);
}

int32_t GatherableSpawner::roll_cluster_size(std::mt19937& rng, const GatherableRarityRow& row) {
    const auto lo = static_cast<int32_t>(std::lround(row.cluster_min));
    const auto hi = static_cast<int32_t>(std::lround(row.cluster_max));
    return std::max(1, roll_int(rng, lo, hi));
}

GatherableSpawner::ClusterPlacement GatherableSpawner::place_cluster(const GatherableRarityRow& row, size_t room,
                                                                      const std::vector<uint64_t>& eligible_defs,
                                                                      std::mt19937& rng,
                                                                      const std::vector<bool>& excluded_entries, Relax relax) {
    if (room == 0 || eligible_defs.empty()) return {};
    const auto* entry = pick_entry(rng, excluded_entries);
    if (!entry) return {};
    const size_t entry_index = static_cast<size_t>(entry - def_.weighted_location_tags.data());
    const auto& pool = index_.candidates(entry->candidate_list_index);
    const uint32_t* center = pick_free(pool, rng, std::nullopt, relax);
    if (!center) return {0, entry_index};  // this entry's own pool is exhausted -- not every entry's

    const uint32_t center_id = *center;
    occupied_.insert(center_id);
    standing_.push_back({center_id, draw_def(eligible_defs, rng), row.rarity, false});
    if (kind_) kind_->add(center_id);
    size_t placed = 1;
    if (placed >= room) return {placed, entry_index};

    const int32_t cluster_target = roll_cluster_size(rng, row);
    if (cluster_target <= 1) return {placed, entry_index};
    const double radius = roll_uniform_double(rng, row.radius_min_cm, row.radius_max_cm);
    const auto& center_inst = index_.instance(center_id);

    std::vector<uint32_t> members;
    for (const auto id : index_.nearby(center_inst.x_cm, center_inst.y_cm, radius)) {
        if (id == center_id || occupied_.count(id)) continue;
        if (!entry->matches(index_.instance(id).tags_mask) || hosted(id)) continue;
        members.push_back(id);
    }
    std::shuffle(members.begin(), members.end(), rng);

    // A member is judged as it is placed: under a band each one counts against the next.
    const size_t want = std::min<size_t>(static_cast<size_t>(cluster_target) - 1, room - placed);
    size_t added = 0;
    for (size_t i = 0; i < members.size() && added < want; ++i) {
        // Under the floor's spread a member never stands past the band: only the cluster's centre does (dynamic_gathering.h "Retail floor").
        if (crowded_ignoring(members[i], kind_ && kind_->floor_spread() ? std::min(relax, Relax::block) : relax)) continue;
        occupied_.insert(members[i]);
        standing_.push_back({members[i], draw_def(eligible_defs, rng), row.rarity, false});
        if (kind_) kind_->add(members[i]);
        ++placed;
        ++added;
    }
    return {placed, entry_index};
}

bool GatherableSpawner::hosted(uint32_t instance_id) const {
    return std::any_of(def_.hosted_entries.begin(), def_.hosted_entries.end(), [&](const auto& entry) {
        const auto& pool = index_.candidates(entry.candidate_list_index);
        return std::binary_search(pool.begin(), pool.end(), instance_id);
    });
}

void GatherableSpawner::set_kind(std::shared_ptr<DynamicGatheringKind> kind) {
    kind_ = std::move(kind);
    if (kind_)
        for (const auto& node : standing_) kind_->add(node.instance_id);
}

}  // namespace aoc::world
