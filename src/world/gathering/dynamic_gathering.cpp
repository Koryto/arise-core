// Out-of-line bodies for world/gathering/dynamic_gathering.h -- see that header for the rule and its lifecycle.
#include "world/gathering/dynamic_gathering.h"

#include <atomic>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>

namespace aoc::world {

namespace {
/// The index of the cell of side `size_cm` that holds the coordinate `v_cm`, on one grid over the whole map. A side that
/// is not positive counts as 1 cm.
int64_t cell_index(double v_cm, double size_cm) {
    return static_cast<int64_t>(std::floor(v_cm / (size_cm > 0.0 ? size_cm : 1.0)));
}

/// The key of the cell (`cx`, `cy`): the one packing of two cell indices into a map key, for a place and for the cells
/// the spacing count hashes alike.
int64_t cell_key(int64_t cx, int64_t cy) { return (cx << 32) ^ (cy & 0xffffffffll); }

/// The smallest live spacing factor that counts: below it the spacing is under ten centimetres, which no two stones of the map
/// keep, so the rule is off. It also keeps the cell index of a distance (a division by the spacing) far from overflowing.
constexpr double kLeastLiveFactor = 0.001;

/// The 64-bit golden-ratio constant of Knuth's multiplicative hashing: it makes the fixed order of the dry run in
/// `cross_credits` a hash of (candidate, kind), the same on every platform.
constexpr uint64_t kGoldenRatio64 = 0x9e3779b97f4a7c15ull;

/// A number no other kind of this process has had: what `share` knows a set of kinds by (an address is reused).
uint64_t next_serial() {
    static std::atomic<uint64_t> next{0};
    return next.fetch_add(1, std::memory_order_relaxed);
}

/// Whether two points are closer than `distance_cm` in the plane (equal is not closer).
bool closer_than(const GatherableInstance& a, const GatherableInstance& b, double distance_cm) {
    const double dx = a.x_cm - b.x_cm, dy = a.y_cm - b.y_cm;
    return dx * dx + dy * dy < distance_cm * distance_cm;
}
}  // namespace

void DynamicGatheringNodes::set_reach(const DynamicGatheringKind* kind, double reach_cm) {
    reach_by_kind_[kind] = reach_cm;
    reach_cm_ = 0.0;
    for (const auto& [owner, reach] : reach_by_kind_) reach_cm_ = std::max(reach_cm_, reach);
}

void DynamicGatheringNodes::add(const DynamicGatheringKind& kind, uint32_t instance_id, double x_cm, double y_cm) {
    cells_[cell_key(cell_index(x_cm, cell_cm_), cell_index(y_cm, cell_cm_))].push_back({instance_id, &kind, x_cm, y_cm});
}

void DynamicGatheringNodes::remove(const DynamicGatheringKind& kind, uint32_t instance_id, double x_cm, double y_cm) {
    const auto it = cells_.find(cell_key(cell_index(x_cm, cell_cm_), cell_index(y_cm, cell_cm_)));
    if (it == cells_.end()) return;
    std::erase_if(it->second, [&](const Node& node) { return node.id == instance_id && node.kind == &kind; });
    if (it->second.empty()) cells_.erase(it);
}

bool DynamicGatheringNodes::too_close(const DynamicGatheringKind& kind, double x_cm, double y_cm, double own_spacing_cm) const {
    // No pair of kinds keeps more than `other_kind_spread` x the largest spacing any kind has apart: the square of that
    // half side around the instance holds every node that can be too close, whatever its kind's spacing.
    const double reach = other_kind_spread_ * reach_cm_;
    for (int64_t x = cell_index(x_cm - reach, cell_cm_); x <= cell_index(x_cm + reach, cell_cm_); ++x)
        for (int64_t y = cell_index(y_cm - reach, cell_cm_); y <= cell_index(y_cm + reach, cell_cm_); ++y) {
            const auto cell = cells_.find(cell_key(x, y));
            if (cell == cells_.end()) continue;
            for (const auto& node : cell->second) {
                if (node.kind == &kind) continue;  // the kind's own nodes are judged by its own grid
                const double dx = node.x_cm - x_cm, dy = node.y_cm - y_cm;
                if (dx * dx + dy * dy >= reach * reach) continue;  // farther than any pair needs
                const double apart = other_kind_spread_ * std::max(own_spacing_cm, node.kind->spacing());
                if (dx * dx + dy * dy < apart * apart) return true;
            }
        }
    return false;
}

DynamicGatheringKind::DynamicGatheringKind(const GatherableSpawnIndex& index, Rule rule,
                                         std::vector<GatherableWeightedEntry> entries, double quota,
                                         std::shared_ptr<DynamicGatheringNodes> nodes)
    : index_(index), rule_(rule), entries_(std::move(entries)), quota_(quota),
      nodes_(std::move(nodes)), serial_(next_serial()) {
    std::set<uint32_t> pool;
    for (const auto& entry : entries_)
        for (const auto id : index_.candidates(entry.candidate_list_index)) pool.insert(id);
    pool_.assign(pool.begin(), pool.end());
    for (const auto id : pool_) ++candidates_in_[place_of(id)];
    per_place_ = candidates_in_;
    count_room();
    recount();
}

double DynamicGatheringKind::spacing_now() const {
    if (rule_.spread <= 0.0 || live_ < kLeastLiveFactor || rule_.max == 0) return 0.0;
    // The distance the band's nodes would have if spread evenly over a place (its side over the root of the band's max),
    // `spread` of it, times the operator's live factor: no fixed metres, and it follows the place size. It is computed from
    // the band as the live bands leave it (`rule_.max`: config, operator override and tier factor, `set_rule`), never from the node-level-scaled max: a level gained raises how many nodes a
    // place may hold, not how close they stand (user decision 2026-11-23).
    return rule_.spread * rule_.place_cm / std::sqrt(static_cast<double>(rule_.max)) * live_;
}

void DynamicGatheringKind::count_room() {
    if (rule_.spread <= 0.0 && spacing_cm_ <= 0.0) return;  // per_place_ is the pool's count, as it was built
    const double spacing = spacing_now();
    if (spacing == spacing_cm_) return;  // nothing moved: the count stands
    spacing_cm_ = spacing;
    ++room_generation_;
    if (nodes_) nodes_->set_reach(this, spacing_cm_);
    per_place_.clear();
    if (spacing_cm_ <= 0.0) {
        per_place_ = candidates_in_;
        return;
    }
    // One greedy pass over the pool in id order: a candidate counts when no candidate kept before it lies closer than the
    // spacing. Cells of the spacing's side hold the kept ones, so only the 3 x 3 cells around a candidate can hold one that
    // close, across place borders too (two stones either side of a grid line are not both counted).
    // ponytail: an estimate of the room, not a bound either way: random placement can land below it or above (the greedy's
    // order is storage order); measured on the shipped map, the room the rows are asked their share of (this count, then the
    // shared room of `cross_credits`) is within 1.2 % of the nodes saturation places for tier 2 and 0.6 % for tier 3
    // (docs/gathering-wire.md "A spacing per kind"). An exact count is a maximum independent set.
    std::unordered_map<int64_t, std::vector<uint32_t>> kept_in;
    for (const auto id : pool_) {
        const auto& at = index_.instance(id);
        const int64_t cx = cell_index(at.x_cm, spacing_cm_), cy = cell_index(at.y_cm, spacing_cm_);
        bool apart = true;
        for (int64_t x = cx - 1; apart && x <= cx + 1; ++x)
            for (int64_t y = cy - 1; apart && y <= cy + 1; ++y) {
                const auto cell = kept_in.find(cell_key(x, y));
                if (cell == kept_in.end()) continue;
                for (const auto other : cell->second)
                    if (closer_than(at, index_.instance(other), spacing_cm_)) {
                        apart = false;
                        break;
                    }
            }
        if (!apart) continue;
        kept_in[cell_key(cx, cy)].push_back(id);
        ++per_place_[place_of(id)];
    }
}

bool DynamicGatheringKind::near_own_kind(uint32_t instance_id) const {
    const double spacing = spacing_cm_;
    if (spacing <= 0.0) return false;
    const auto& at = index_.instance(instance_id);
    // The places the square of half side `spacing` around the instance touches: one to four at the shipped sizes, more
    // when the spacing is larger than a place (a spread of at most 0.83 bounds it, the live factor, up to 10, scales it).
    // Each holds what the kind has standing in it, never the pool.
    const int64_t x0 = cell_index(at.x_cm - spacing, rule_.place_cm), x1 = cell_index(at.x_cm + spacing, rule_.place_cm);
    const int64_t y0 = cell_index(at.y_cm - spacing, rule_.place_cm), y1 = cell_index(at.y_cm + spacing, rule_.place_cm);
    for (int64_t x = x0; x <= x1; ++x)
        for (int64_t y = y0; y <= y1; ++y) {
            const auto place = grid_.find(cell_key(x, y));
            if (place == grid_.end()) continue;
            for (const auto other : place->second)
                if (other != instance_id && closer_than(at, index_.instance(other), spacing)) return true;
        }
    return false;
}

double DynamicGatheringKind::own_clearance(uint32_t instance_id, double reach_cm) const {
    const auto& at = index_.instance(instance_id);
    double least = reach_cm;
    const int64_t x0 = cell_index(at.x_cm - reach_cm, rule_.place_cm), x1 = cell_index(at.x_cm + reach_cm, rule_.place_cm);
    const int64_t y0 = cell_index(at.y_cm - reach_cm, rule_.place_cm), y1 = cell_index(at.y_cm + reach_cm, rule_.place_cm);
    for (int64_t x = x0; x <= x1; ++x)
        for (int64_t y = y0; y <= y1; ++y) {
            const auto place = grid_.find(cell_key(x, y));
            if (place == grid_.end()) continue;
            for (const auto other : place->second) {
                if (other == instance_id) continue;
                const auto& b = index_.instance(other);
                least = std::min(least, std::hypot(b.x_cm - at.x_cm, b.y_cm - at.y_cm));
            }
        }
    return least;
}

bool DynamicGatheringKind::near_other_kind(uint32_t instance_id) const {
    if (!nodes_ || spacing_cm_ <= 0.0) return false;
    const auto& at = index_.instance(instance_id);
    return nodes_->too_close(*this, at.x_cm, at.y_cm, spacing_cm_);
}

bool DynamicGatheringKind::too_close(uint32_t instance_id) const { return near_own_kind(instance_id) || near_other_kind(instance_id); }

void DynamicGatheringKind::set_vacated_block(double radius_cm, double seconds) {
    const bool on = radius_cm > 0.0 && seconds > 0.0;
    vacated_radius_cm_ = on ? radius_cm : 0.0;
    vacated_seconds_ = on ? seconds : 0.0;
}

double DynamicGatheringKind::vacated_radius() const {
    if (vacated_radius_cm_ <= 0.0 || vacated_seconds_ <= 0.0) return 0.0;
    return std::max(vacated_radius_cm_, spacing_cm_) * std::max(0.0, vacated_radius_factor_);
}

double DynamicGatheringKind::vacated_seconds() const {
    return vacated_radius_cm_ <= 0.0 ? 0.0 : vacated_seconds_ * std::max(0.0, vacated_time_factor_);
}

void DynamicGatheringKind::tick(double now_s, double radius_factor, double time_factor) {
    now_s_ = now_s;
    vacated_radius_factor_ = std::isfinite(radius_factor) ? radius_factor : 1.0;
    vacated_time_factor_ = std::isfinite(time_factor) ? time_factor : 1.0;
    const double seconds = vacated_seconds();
    // Each place's spots are oldest first, so the oldest of all is the front of the place `vacated_order_` names first.
    while (!vacated_order_.empty()) {
        auto place = vacated_.find(vacated_order_.front());
        if (place != vacated_.end() && !place->second.empty() && place->second.front().at_s + seconds > now_s_) break;
        if (place != vacated_.end() && !place->second.empty()) place->second.pop_front();
        if (place != vacated_.end() && place->second.empty()) vacated_.erase(place);
        vacated_order_.pop_front();
    }
}

void DynamicGatheringKind::vacate(uint32_t instance_id) {
    if (vacated_radius() <= 0.0 || vacated_seconds() <= 0.0) return;
    const auto& at = index_.instance(instance_id);
    const int64_t place = cell_key(cell_index(at.x_cm, rule_.place_cm), cell_index(at.y_cm, rule_.place_cm));
    vacated_[place].push_back({at.x_cm, at.y_cm, now_s_});
    vacated_order_.push_back(place);
}

double DynamicGatheringKind::vacated_clearance(uint32_t instance_id) const {
    const auto& at = index_.instance(instance_id);
    double least = std::numeric_limits<double>::infinity();
    // ponytail: every spot of the kind (hundreds at the busiest); only a fallback's few candidates ask. A grid walk if it ever shows.
    for (const auto& [place, spots] : vacated_)
        for (const auto& spot : spots) least = std::min(least, std::hypot(spot.x_cm - at.x_cm, spot.y_cm - at.y_cm));
    return least;
}

bool DynamicGatheringKind::vacated_near(uint32_t instance_id) const {
    if (vacated_.empty()) return false;
    const double radius = vacated_radius();
    if (radius <= 0.0) return false;
    const auto& at = index_.instance(instance_id);
    const int64_t x0 = cell_index(at.x_cm - radius, rule_.place_cm), x1 = cell_index(at.x_cm + radius, rule_.place_cm);
    const int64_t y0 = cell_index(at.y_cm - radius, rule_.place_cm), y1 = cell_index(at.y_cm + radius, rule_.place_cm);
    for (int64_t x = x0; x <= x1; ++x)
        for (int64_t y = y0; y <= y1; ++y) {
            const auto place = vacated_.find(cell_key(x, y));
            if (place == vacated_.end()) continue;
            for (const auto& spot : place->second) {
                const double dx = spot.x_cm - at.x_cm, dy = spot.y_cm - at.y_cm;
                if (dx * dx + dy * dy < radius * radius) {
                    ++vacated_skips_;
                    return true;
                }
            }
        }
    return false;
}

std::unordered_map<int64_t, double> DynamicGatheringKind::highest_by_place(const std::function<double(uint32_t)>& factor,
                                                                           double floor) const {
    std::unordered_map<int64_t, double> out;
    if (factor)
        for (const auto id : pool_) {
            const double f = std::max(floor, factor(id));
            const auto [it, fresh] = out.emplace(place_of(id), f);
            if (!fresh) it->second = std::max(it->second, f);
        }
    return out;
}

void DynamicGatheringKind::set_scale(std::function<double(uint32_t)> scale, double spacing_factor) {
    auto next_scale = highest_by_place(scale, 0.0);
    std::erase_if(next_scale, [](const auto& place) { return place.second == 1.0; });  // `scale_in` reads a missing place as 1
    if (next_scale != place_scale_) ++scale_generation_;  // the bands moved: the shared room is counted again (`share`)
    place_scale_ = std::move(next_scale);
    live_ = spacing_factor;
    count_room();  // the spacing follows the live factor only; the node level moves the band, not the spacing
    recount();
}

void DynamicGatheringKind::set_rule(Rule rule) {
    rule.place_cm = rule_.place_cm;  // the places are cut at build: a live band moves the counts, never the grid
    if (rule.min == rule_.min && rule.max == rule_.max && rule.spread == rule_.spread) return;
    const bool was_spaced = spaced_in_nodes();
    rule_ = rule;
    ++scale_generation_;  // the bands moved: the shared room is counted again (`share`), as when a node level moved them
    // A kind that gained or lost its spacing joins or leaves the cross-kind structure with what stands (`add`/`remove` follow from now on).
    if (nodes_ && was_spaced != spaced_in_nodes())
        for (const auto& [place, ids] : grid_)
            for (const auto id : ids) {
                const auto& at = index_.instance(id);
                if (spaced_in_nodes()) nodes_->add(*this, id, at.x_cm, at.y_cm);
                else nodes_->remove(*this, id, at.x_cm, at.y_cm);
            }
}

void DynamicGatheringKind::set_peak(std::function<double(uint32_t)> peak) { place_peak_ = highest_by_place(peak, 1.0); }

bool DynamicGatheringKind::over_peak(uint32_t instance_id) const {
    const auto it = place_peak_.find(place_of(instance_id));
    const double peak = it == place_peak_.end() ? 1.0 : it->second;
    return standing_in(instance_id) >= static_cast<size_t>(std::llround(static_cast<double>(rule_.max) * peak));
}

double DynamicGatheringKind::scale_in(int64_t place) const {
    const auto it = place_scale_.find(place);
    return it == place_scale_.end() ? 1.0 : it->second;
}

size_t DynamicGatheringKind::band_max_in(int64_t place) const {
    return static_cast<size_t>(std::llround(static_cast<double>(rule_.max) * scale_in(place)));
}

size_t DynamicGatheringKind::room_in(int64_t place) const {
    if (rule_.spread <= 0.0) return std::numeric_limits<size_t>::max();  // no spacing: the band alone
    const auto counted = per_place_.find(place);
    return counted == per_place_.end() ? 0 : counted->second;
}

size_t DynamicGatheringKind::max_in(int64_t place) const { return std::min(band_max_in(place), room_in(place)); }

size_t DynamicGatheringKind::min_in(int64_t place) const {
    return std::min(max_in(place), static_cast<size_t>(std::llround(static_cast<double>(rule_.min) * scale_in(place))));
}

void DynamicGatheringKind::recount() {
    capacity_ = 0;
    for (const auto& [place, n] : per_place_) capacity_ += std::min(n, max_in(place));
}

void DynamicGatheringKind::cross_credits(const std::vector<DynamicGatheringKind*>& states) {
    // A dry run of the placement itself, once, in a fixed pseudo-random order: every (kind, candidate) the spaced kinds have
    // is offered in turn, and stands when its stone is free, its place is under the kind's band (as the node level scales
    // it) and room of the kind's own count, no node of its kind stands within its spacing and no node of another kind within
    // `other_kind_spread` x the larger of the two spacings. What each kind has standing per place at the end is its room in
    // the place, `credit_`: what random placement of all the kinds together reaches, none of them first. The kinds' own
    // order is left out on purpose: the rows ask for their share, and an order of kinds would give the first one the pool.
    // ponytail: an estimate from ONE fixed sample of the random process (the same on every platform: the order is a hash,
    // not a library shuffle); a kind of a handful of candidates can sit a node either way of what placement reaches. The
    // shipped map's measured bias is in docs/gathering-wire.md "A spacing per kind".
    const auto& index = states.front()->index_;
    const double cross = states.front()->nodes_->other_kind_spread();
    struct Offer {
        uint64_t order;
        uint32_t id;
        uint8_t kind;
    };
    std::vector<Offer> offers;
    double reach = 0.0;
    for (size_t s = 0; s < states.size(); ++s) {
        if (states[s]->spacing_cm_ <= 0.0) continue;
        reach = std::max(reach, states[s]->spacing_cm_);
        for (const auto id : states[s]->pool_)
            offers.push_back({(static_cast<uint64_t>(id) * states.size() + s) * kGoldenRatio64, id, static_cast<uint8_t>(s)});
    }
    std::sort(offers.begin(), offers.end(), [](const Offer& a, const Offer& b) { return a.order < b.order; });
    struct Standing {
        uint32_t id;
        uint8_t kind;
    };
    std::vector<bool> taken(index.instances().size(), false);
    std::unordered_map<int64_t, std::vector<Standing>> standing_in;  // cells of the largest spacing's side
    std::vector<std::unordered_map<int64_t, size_t>> held(states.size());
    for (const auto& offer : offers) {
        const auto& state = *states[offer.kind];
        const int64_t place = state.place_of(offer.id);
        // The kind's entry in the place exists as soon as it has a candidate there, even when every candidate is taken by
        // other kinds: a room of 0 is a room, a missing entry reads as no limit (`share`).
        size_t& held_here = held[offer.kind][place];
        if (taken[offer.id]) continue;
        const auto own = state.per_place_.find(place);
        const size_t allowed = own == state.per_place_.end() ? 0 : std::min(own->second, state.band_max_in(place));
        if (held_here >= allowed) continue;
        const auto& at = index.instance(offer.id);
        const int64_t cx = cell_index(at.x_cm, reach), cy = cell_index(at.y_cm, reach);
        bool apart = true;
        for (int64_t x = cx - 1; apart && x <= cx + 1; ++x)
            for (int64_t y = cy - 1; apart && y <= cy + 1; ++y) {
                const auto cell = standing_in.find(cell_key(x, y));
                if (cell == standing_in.end()) continue;
                for (const auto& other : cell->second) {
                    const double least = other.kind == offer.kind
                                             ? state.spacing_cm_
                                             : cross * std::max(state.spacing_cm_, states[other.kind]->spacing_cm_);
                    if (closer_than(at, index.instance(other.id), least)) {
                        apart = false;
                        break;
                    }
                }
            }
        if (!apart) continue;
        taken[offer.id] = true;
        standing_in[cell_key(cx, cy)].push_back({offer.id, offer.kind});
        ++held_here;
    }
    std::vector<std::tuple<uint64_t, uint64_t, uint64_t>> key;  // (kind, its room generation, its scale generation)
    for (const auto* state : states) key.emplace_back(state->serial_, state->room_generation_, state->scale_generation_);
    for (size_t s = 0; s < states.size(); ++s) {
        states[s]->credit_.clear();
        for (const auto& [place, n] : held[s]) states[s]->credit_[place] = static_cast<double>(n);
        states[s]->credit_key_ = key;
    }
}

void DynamicGatheringKind::share(const std::vector<DynamicGatheringKind*>& states) {
    if (states.empty()) return;
    // The kinds the cross rule bounds: the spaced ones (a kind with no `spread` holds no structure), whichever comes first;
    // the service makes one structure for all of them.
    std::vector<DynamicGatheringKind*> crossed;
    for (auto* state : states)
        if (state->spaced_in_nodes() && state->nodes_->other_kind_spread() > 0.0) crossed.push_back(state);
    std::vector<bool> seen(states.front()->index_.instances().size(), false);
    std::unordered_map<int64_t, size_t> stones, asked;  // place -> distinct candidates; what the kinds count there
    for (const auto* state : states) {
        for (const auto id : state->pool_)
            if (!seen[id]) {
                seen[id] = true;
                ++stones[state->place_of(id)];
            }
        for (const auto& [place, n] : state->per_place_) asked[place] += std::min(n, state->max_in(place));
    }
    // The cross rule's room depends on the pools and the spacings only: counted again when a kind's spacing changed (its
    // room generation moved) or the set of kinds did, kept in each kind otherwise (a live factor or level change that
    // moves nothing shares again for free).
    if (!crossed.empty()) {
        std::vector<std::tuple<uint64_t, uint64_t, uint64_t>> key;
        for (const auto* state : crossed) key.emplace_back(state->serial_, state->room_generation_, state->scale_generation_);
        if (!std::all_of(crossed.begin(), crossed.end(), [&](const auto* state) { return state->credit_key_ == key; }))
            cross_credits(crossed);
    }
    for (auto* state : states) {
        double capacity = 0.0;
        const bool crossed_here = std::find(crossed.begin(), crossed.end(), state) != crossed.end();
        for (const auto& [place, n] : state->per_place_) {
            double held = static_cast<double>(std::min(n, state->max_in(place))) *
                          std::min(1.0, static_cast<double>(stones[place]) / static_cast<double>(asked[place]));
            // The tighter of the two: the place-wide count above, and the room of the slots this kind's own candidates
            // have in the place once the other spaced kinds' distance is kept.
            if (crossed_here)
                if (const auto credit = state->credit_.find(place); credit != state->credit_.end()) held = std::min(held, credit->second);
            capacity += held;
        }
        state->capacity_ = static_cast<size_t>(capacity);
    }
}

int64_t DynamicGatheringKind::place_of(uint32_t instance_id) const {
    const auto& at = index_.instance(instance_id);
    return cell_key(cell_index(at.x_cm, rule_.place_cm), cell_index(at.y_cm, rule_.place_cm));
}

void DynamicGatheringKind::add(uint32_t instance_id) {
    auto& place = grid_[place_of(instance_id)];
    if (std::find(place.begin(), place.end(), instance_id) != place.end()) return;
    place.push_back(instance_id);
    if (!spaced_in_nodes()) return;
    const auto& at = index_.instance(instance_id);
    nodes_->add(*this, instance_id, at.x_cm, at.y_cm);
}

void DynamicGatheringKind::remove(uint32_t instance_id) {
    const auto it = grid_.find(place_of(instance_id));
    if (it == grid_.end()) return;
    auto& place = it->second;
    const auto gone = std::remove(place.begin(), place.end(), instance_id);
    const bool was_there = gone != place.end();
    place.erase(gone, place.end());
    if (place.empty()) grid_.erase(it);
    if (!was_there || !spaced_in_nodes()) return;
    const auto& at = index_.instance(instance_id);
    nodes_->remove(*this, instance_id, at.x_cm, at.y_cm);
}

size_t DynamicGatheringKind::standing_in(uint32_t instance_id) const {
    const auto it = grid_.find(place_of(instance_id));
    return it == grid_.end() ? 0 : it->second.size();
}

}  // namespace aoc::world
