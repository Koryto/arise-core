#pragma once
// World foliage cells: the 21 `AIntrepidStateIFA` actors a live client's own
// memory held (design/foliage-cells.json, exported live client, CL439850,
// docs/gathering-wire.md "AIntrepidStateIFA open"). Each cell is one actor
// open, carrying one `IntrepidFoliageStateComponent` sub-object per FISMC
// instance the cell placed -- opening these is what makes the client draw an
// "F Interact" prompt over a tree at all; nothing here opened one before.
//
// `foliage_name_number` and each component's `uuid_number` are the RAW
// stored `FName` numbers, unchanged on the wire (docs/gathering-wire.md).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

// `FInstancedFoliageState::States` == 3, `Empty`
// (`client type layout,306-310`) -- the only
// state a harvest ever writes (docs/gathering-wire.md "Depletion on the
// wire": every capture's changed item reads `States=3`).
constexpr uint8_t kFoliageStateEmpty = 3;

// `States 11` (`0b1011`): Empty in the low two bits (same bits
// `kFoliageStateEmpty` sets) plus an unexplained suppression bit, worn by the
// one foliage instance a rare `AGatherableActor` takes over -- the actor
// stands exactly on that instance's own position in all 3 captured cases
// (docs/gathering-wire.md "Rare nodes in the captures" ~2306-2365, "States
// 11" ~1173-1186). Evidence: `granite_grey_value5.pcap` pkt 4, an IFA reopen
// with FISMC#4 key 19 -> 11; `gathering_lumberjacking_adult_weeping_willow_
// no_inventory_space.pcap` pkt 358; the byte-exact fixture items in
// `test_foliage_state_ifa.cpp:104-125`
// (`reference wire vector` FISMC#2/#3).
constexpr uint8_t kFoliageStateSuppressed = 11;

// A world foliage grid cell is 25600 cm on a side -- the constant that names
// every cell ("InstancedFoliageActor_25600_X_Y") and the spacing between
// consecutive `cell_x`/`cell_y` centres in design/foliage-cells.json.
constexpr double kFoliageCellSizeCm = 25600.0;

struct FoliageCellComponent {
    std::string uuid_name;         // always "IntrepidGatherableFISMC" so far
    int32_t uuid_number = 0;       // RAW stored FName number
    std::string dde_record_name;   // e.g. "Tree_Ash_Large_1"
    // The FGatheringFoliageDataRecordBase this instance's species resolves
    // to (design/gathering-records.json `foliage_data`, docs/gathering-wire.md
    // "Design records") -- what `GatheringCatalog::resolve` keys off of.
    // Parsed tolerantly: a component whose `dde_record_id` is absent or not
    // hex simply carries no id rather than discarding the whole 21-cell
    // catalog for one bad field (it used to be unparsed here entirely).
    std::optional<uint64_t> dde_record_id;
    // The mesh it is drawn with ("WesternLarch_Large_1"): how far over its base it reaches
    // (design/gatherable-mesh-bounds.json, world/gathering/gatherable_ground.h).
    std::string static_mesh;
};

struct FoliageCell {
    std::string foliage_name;      // "InstancedFoliageActor_25600_<cell_x>_<cell_y>"
    int32_t foliage_name_number = 0;
    int32_t cell_x = 0, cell_y = 0;
    // The cell's centre. z is 12800 for every cell in the export; retail's
    // actual per-instance z is unevidenced (docs/gathering-wire.md decision
    // #1), so this is what the actor opens at.
    double x_cm = 0, y_cm = 0, z_cm = 0;
    // Half the side of the square `foliage_cell_distance_cm` measures to: a
    // world cell's grid size over two. A settlement-centre actor
    // (node_foliage_registry.h) sets its instances' own extent instead -- they
    // spread over ~90 000 cm, far more than a cell.
    double half_extent_cm = kFoliageCellSizeCm / 2.0;
    std::vector<FoliageCellComponent> components;
};

class FoliageCellCatalog {
public:
    static FoliageCellCatalog load(const std::filesystem::path& path);

    bool empty() const { return cells_.empty(); }
    size_t size() const { return cells_.size(); }
    uint32_t auth_server_id() const { return auth_server_id_; }
    double visibility_radius_cm() const { return visibility_radius_cm_; }
    const std::vector<FoliageCell>& cells() const { return cells_; }

    // The component a 945 request's (FoliageName#number, UUID#number) names,
    // so a caller can read what it actually is (`dde_record_name`) without
    // its own copy of the placement data. `foliage_name_number` is part of
    // the key, not just `foliage_name`: 391 cell names in the whole-world
    // export occur twice, with distinct stored FName numbers (1 and 2) and
    // otherwise-identical component numbering -- e.g.
    // `InstancedFoliageActor_25600_-10_26`#1 and #2 each carry FISMC#1..#12
    // (docs/gathering-wire.md "391 duplicate cell names"), so `foliage_name`
    // alone would resolve every #2 request into its #1 sibling's component.
    const FoliageCellComponent* find_component(const std::string& foliage_name, int32_t foliage_name_number,
                                               const std::string& uuid_name, int32_t uuid_number) const;

private:
    std::vector<FoliageCell> cells_;
    std::map<std::pair<std::string, int32_t>, std::vector<size_t>> cell_index_;
    uint32_t auth_server_id_ = 0;
    double visibility_radius_cm_ = 25000.0;
};

// A harvested foliage instance's own world position
// (design/foliage-instances.json, docs/gathering-wire.md "Ground LootPile"
// -- what the ground pile spawns at instead of the harvester's own feet).
// Keyed the same way `FoliageCellCatalog::find_component` already keys one
// placed component (FoliageName, UUID name/number); `positions` is indexed
// by OriginalInstanceIndex, the same `Key` a depletion delta's own
// IndexedStates item carries (docs/gathering-wire.md "Depletion on the
// wire"). Written by a separate tool
// (`design generator`), per cell and component, alongside this
// file's own foliage-cells.json -- not necessarily present yet: `load`
// returns an empty catalog for a missing or unreadable file the same way
// `FoliageCellCatalog::load` does, and `position` answers `nullopt` for
// anything it does not have, so a caller's own fallback (the harvester's
// position) is unconditional either way.
class FoliageInstancePositionCatalog {
public:
    static FoliageInstancePositionCatalog load(const std::filesystem::path& path);

    bool empty() const { return entries_.empty(); }
    size_t size() const { return entries_.size(); }

    // (FoliageName#number, UUID#number, OriginalInstanceIndex) -> the
    // instance's own world position, if this catalog has it. `nullopt`
    // covers "no such component" and "index out of range" alike -- the
    // caller's own position fallback does not need to tell them apart.
    // `foliage_name_number` is part of the key for the same reason
    // `FoliageCellCatalog::find_component` needs it (two same-named cells,
    // docs/gathering-wire.md "391 duplicate cell names").
    std::optional<std::array<double, 3>> position(const std::string& foliage_name, int32_t foliage_name_number,
                                                   const std::string& uuid_name, int32_t uuid_number,
                                                   int32_t instance_index) const;

    // Every instance position of one component, indexed by
    // OriginalInstanceIndex (a NaN x marks an index the export has no
    // position for), or null for a component this catalog does not have.
    const std::vector<std::array<double, 3>>* positions(const std::string& foliage_name, int32_t foliage_name_number,
                                                        const std::string& uuid_name, int32_t uuid_number) const;

    // Visits every component this catalog holds once, in key order:
    // (FoliageName, #number, UUID name, #number), its positions, and its
    // tags (an empty map for a component with none) -- what a rare-spawn
    // picker walks to weigh candidates, without its own copy of `Key` or the
    // two maps it is split across.
    template <class F>
    void for_each_component(F&& f) const {
        static const std::map<int32_t, std::vector<std::string>> kEmptyTags;
        for (const auto& [key, positions] : entries_) {
            const auto it = tags_.find(key);
            f(key.foliage_name, key.foliage_name_number, key.uuid_name, key.uuid_number, positions,
              it != tags_.end() ? it->second : kEmptyTags);
        }
    }

private:
    struct Key {
        std::string foliage_name;
        int32_t foliage_name_number = 0;
        std::string uuid_name;
        int32_t uuid_number = 0;
        bool operator<(const Key& other) const;
    };
    std::map<Key, std::vector<std::array<double, 3>>> entries_;
    std::map<Key, std::map<int32_t, std::vector<std::string>>> tags_;
};

// One changed `IndexedStates` entry as a reopen or fresh open would carry
// it on the wire -- `key` is the OriginalInstanceIndex (client type layout,
// docs/gathering-wire.md "Depletion on the wire"'s `Key`); `rep_id` and
// `states` are the entry's own `ReplicationID`/`States`. Protocol-agnostic:
// `world/` names what changed, the wire shape lives in
// `protocol/emit/foliage_state_ifa_codec.h`'s `FoliageComponentItem`.
struct FoliageComponentChangedItem {
    uint32_t key = 0;
    uint32_t rep_id = 0;
    uint8_t states = 0;
};

// A RepID that left the map since some base key -- what "Respawn and
// removal" (docs/gathering-wire.md) evidences as `NumDeletes=1,
// NumChanged=0`, an item leaving the map entirely rather than a state
// transition.
struct FoliageComponentDeletion {
    uint32_t rep_id = 0;
    uint32_t deleted_at = 0; // the component's own array_key when this left
};

// What one component's IndexedStates map sends on an open or reopen:
// `array_key` is the ArrayReplicationKey to write, `base_key` is the
// BaseReplicationKey (the client's own last-acked key, i.e. the
// `client_key` `fields_since` was asked from), `deleted` and `items` are the
// RepIDs/entries that changed since it
// (docs/gathering-wire.md "Depletion on the wire" -- "BaseReplicationKey is
// the client's last-acked key, not 0").
struct FoliageComponentDelta {
    uint32_t array_key = 0;
    uint32_t base_key = 0;
    std::vector<FoliageComponentDeletion> deleted;
    std::vector<FoliageComponentChangedItem> items;
};

// What follows a foliage instance's entry into a state (protocol-ref, protocol-ref; docs/gathering-wire.md "The
// transition rule"). `leaves`: the state is the species' paint state, so the instance leaves `IndexedStates`.
// Otherwise it shows the state, and moves on to `next` at the world-clock second `due` (0 never); no `next`, it
// stays. `GatheringCatalog::step_after` makes one from the species' record.
struct FoliageStep {
    bool leaves = false;
    double due = 0;
    std::optional<uint8_t> next;
};

// The live, mutable `IndexedStates` state of one placed FISMC component --
// as many `AIntrepidStateIFA` components as the world has, each with its own
// instance of this (docs/gathering-wire.md "AIntrepidStateIFA open",
// "Depletion on the wire"). Not part of `FoliageCellCatalog`: the catalog is
// read-once design data, this is per-session runtime state a connection's
// own reopen reads through `fields_since` -- owning and keying a map of
// these per placed component is the net layer's job (`foliage_cells.inl`),
// not this header's.
//
// `array_key` is shared by every connection watching this component (one
// counter, +1 per change -- deplete or advance) the same way
// `CalloutQueueCodec`'s `ArrayReplicationKey` is shared per connection's own
// map (`callout_queue_codec.h`), just scoped to the component instead of the
// connection: every viewer's reopen reads the same clock. `next_rep_id`
// mints a fresh `ReplicationID` the first time a `Key` is ever depleted;
// re-depleting a key that is still live keeps its RepID, the way a
// `FastArraySerializer` entry's own id survives being edited in place.
class FoliageComponentState {
public:
    // Marks `key` Empty, refusing a key that is already depleted (returns
    // false, no state change) -- `finish_gathering`'s own "another player
    // emptied it first" check reads this. A key in a growth state (Infancy,
    // Juvenile) is not depleted and can be harvested again. `respawn_at` is
    // the world clock second the entry moves on at; 0 never on its own.
    // Then it enters `next` (`advance`), or with no `next` leaves the map.
    bool deplete(uint32_t key, uint8_t states, double respawn_at, std::optional<uint8_t> next = std::nullopt);

    // A rare `AGatherableActor` takes `key`'s spot: writes `States 11`
    // (`kFoliageStateSuppressed`) with `respawn_at` 0 -- a suppressed
    // instance never moves on by itself, only `restore` ends it
    // (docs/gathering-wire.md "The model stage 2 builds on"). Mints or
    // reuses the RepID the same way `deplete` does, and bumps `array_key`.
    // Refuses (returns false, no state change) when `key` has any live
    // entry: Empty, regrowing or already suppressed -- a rare stands only on
    // a full instance, and a regrowing one keeps its timer.
    bool suppress(uint32_t key);

    // Ends a suppression: `key` leaves the map as a tombstone, exactly the
    // shape `advance` produces (a `deleted_` push, one `array_key` bump) --
    // the rare actor vacated, and the instance it stood on reappears.
    // Refuses (returns false, no state change) when `key` is not currently
    // suppressed: missing, Empty, or any other live state.
    bool restore(uint32_t key);

    // Ends a suppression after the rare/journeyman actor standing on `key` was
    // harvested (#1915): transitions the existing item in place from
    // `kFoliageStateSuppressed` to `states` (typically `kFoliageStateEmpty`)
    // with its normal regrowth timer instead of emitting a deletion tombstone
    // that would snap the underlying painted foliage straight back to full-grown
    // Adult. Refuses (returns false) when `key` is not currently suppressed.
    bool deplete_suppressed(uint32_t key, uint8_t states, double respawn_at = 0.0,
                            std::optional<uint8_t> next = std::nullopt);

    // A GM's "respawn now" (net/gathering/resource_controls.h): `key`'s
    // live entry leaves the map the way `advance` would let it go when its
    // timer ran out, whatever that timer says. Refuses (false, no change) a
    // key with no live entry (already full) or a suppressed one -- a rare
    // stands there, and only `restore` ends that.
    bool refill(uint32_t key);

    // `key`'s live States (kFoliageStateEmpty, kFoliageStateSuppressed, ...),
    // or nothing when it has no live entry -- the instance stands full.
    std::optional<uint8_t> states_of(uint32_t key) const;

    // A live entry that is not suppressed: a spot a player or a GM harvested,
    // Empty or still regrowing (Infancy, Juvenile) -- not full yet. The one
    // rule `harvested()` counts by and the GM resource controls list by
    // (net/game_server/resource_nodes.inl).
    static bool harvested_state(uint8_t states) { return states != kFoliageStateSuppressed; }
    // How many live entries are harvested (`harvested_state`), kept as they
    // change: a look for harvested spots passes a component with none by
    // without reading its positions.
    size_t harvested() const { return harvested_; }

    // `key`'s live `respawn_at` (the world-clock second `advance` moves it on
    // at; 0 means never), or nothing when it has no live entry -- the GM
    // respawn-countdown read-out (net/gathering/resource_controls.h).
    std::optional<double> respawn_at_of(uint32_t key) const;

    // Visits every live entry: (key, States, respawn_at), in key order.
    template <class F>
    void for_each_live(F&& f) const {
        for (const auto& [key, item] : items_) f(key, item.states, item.respawn_at);
    }

    // Whether `key`'s live entry (if any) currently reads Empty in the low
    // two bits -- plain Empty (`kFoliageStateEmpty`, `0b011`) or suppressed
    // (`kFoliageStateSuppressed`, `0b1011`) alike, so `deplete` and the 945
    // request path both refuse a harvest against either the same way
    // (docs/gathering-wire.md "States 11": the low bits are 3, "so the
    // instance is hidden" either way).
    bool depleted(uint32_t key) const;

    // The regrowth (docs/gathering-wire.md "The transition rule"): every entry whose `respawn_at` has passed
    // enters its `next` state, and `step_of(state)` (a FoliageStep) says what follows. A step that `leaves` lets
    // the entry go as a tombstone; any other writes the state (a change every viewer's next reopen carries) with
    // the step's deadline and next state. An entry without a `next` leaves. Returns whether anything changed.
    // Asked of every component every population tick; walks its entries only once one is due.
    // Tombstones pushed to `deleted_` are ordered monotonically by `deleted_at` and reclaimed via `prune_deletions`
    // once every active connection's `client_key` has passed them (or immediately when no connection holds the cell).
    template <class StepOf>
    bool advance(double now, StepOf&& step_of) {
        if (now < next_expiry_) return false;
        next_expiry_ = std::numeric_limits<double>::infinity();
        bool changed = false;
        for (auto it = items_.begin(); it != items_.end();) {
            ItemState& item = it->second;
            if (item.respawn_at <= 0 || item.respawn_at > now) {
                if (item.respawn_at > 0) next_expiry_ = std::min(next_expiry_, item.respawn_at);
                ++it;
                continue;
            }
            changed = true;
            const std::optional<uint8_t> entered = item.next;
            const FoliageStep step = entered ? step_of(*entered) : FoliageStep{true};
            if (step.leaves) {
                erase_live(it++);
                continue;
            }
            enter(item, *entered, step);
            if (item.respawn_at > 0) next_expiry_ = std::min(next_expiry_, item.respawn_at);
            ++it;
        }
        return changed;
    }

    // Whether any live entry may still have a deadline: a season flip passes a component without one by.
    bool timed() const { return next_expiry_ != std::numeric_limits<double>::infinity(); }

    // The season changed the rate the regrowing spots count down at (docs/seasons.md, GetAdjustedLifecycleMult
    // protocol-ref): the real time still to run, r, at rate m_from becomes r * m_from / m_to, which is
    // `factor_of(states)` for an entry in that state (Empty and each growth state have their own def). Every
    // entry with a deadline moves to `now + max(0, respawn_at - now) * factor`; a suppressed spot and a deadline
    // of 0 (never) stay as they are. No wire change: `respawn_at` is server-side only. Unlike `deplete`, this can
    // bring the earliest deadline forward or push it back, so `next_expiry_` is rebuilt.
    template <class FactorOf>
    void rescale(double now, FactorOf&& factor_of) {
        next_expiry_ = std::numeric_limits<double>::infinity();
        for (auto& [key, item] : items_) {
            if (item.respawn_at > 0 && item.states != kFoliageStateSuppressed)
                item.respawn_at = now + std::max(0.0, item.respawn_at - now) * factor_of(item.states);
            if (item.respawn_at > 0) next_expiry_ = std::min(next_expiry_, item.respawn_at);
        }
    }

    // The delta a connection whose own `client_key` (its last-sent
    // BaseReplicationKey for this component) needs: every live item changed
    // after `client_key`, plus, unless `fresh` (a brand-new open, which
    // never carries deletions, docs/gathering-wire.md "BaseReplicationKey is
    // the client's last-acked key, not 0"), every tombstone deleted after
    // `client_key`. `nullopt` when nothing is newer -- the caller sends the
    // component map-less rather than an empty map, the default behaviour
    // "AIntrepidStateIFA open" decision #3 already documents.
    std::optional<FoliageComponentDelta> fields_since(uint32_t client_key, bool fresh) const;

    // The component's own current ArrayReplicationKey, regardless of any
    // particular connection's base -- what a caller records as a view's new
    // `client_keys` entry right after building an open or reopen around it
    // (net layer, `foliage_cells.inl`), whether or not that build actually
    // included a map (a map-less send still means the client is caught up
    // to this value; nothing changed to disagree with it).
    uint32_t array_key() const { return array_key_; }

    // Drops leading tombstones with `deleted_at <= through_key`, returning how many were reclaimed.
    // Safe whenever every connection holding a view of this cell has `client_key >= through_key`,
    // or with `through_key = array_key()` when no connection holds a view (new opens use `fresh = true`).
    size_t prune_deletions(uint32_t through_key);

    // Number of retained deletion tombstones awaiting delivery to older client views.
    size_t deletion_count() const { return deleted_.size(); }

private:
    struct ItemState {
        uint32_t rep_id = 0;
        uint8_t states = 0;
        uint32_t changed_at = 0; // array_key at the tick this entry last changed
        double respawn_at = 0;
        std::optional<uint8_t> next;  // the state entered at respawn_at; none: the entry leaves then
    };
    // `item` enters `states` with `step`'s deadline and next state, as one change (`array_key` bump).
    void enter(ItemState& item, uint8_t states, const FoliageStep& step);
    // Lets one live entry go as a tombstone (one `deleted_` push, one
    // `array_key` bump): what `restore`, `refill` and `advance` each do.
    FoliageComponentDeletion erase_live(std::map<uint32_t, ItemState>::iterator it);

    std::map<uint32_t, ItemState> items_; // Key -> live state
    // No live entry's `respawn_at` is earlier (infinity: none has one): `advance`, asked of every component every
    // population tick, walks its entries only once one can be due. A lower bound -- `deplete` lowers it, and only
    // the walks of `advance` and `rescale` raise it again.
    double next_expiry_ = std::numeric_limits<double>::infinity();
    size_t harvested_ = 0;  // live entries `harvested_state` says yes to
    std::deque<FoliageComponentDeletion> deleted_;
    uint32_t array_key_ = 0;
    uint32_t next_rep_id_ = 0;
};

// A point's 2D distance to a cell's rectangle (its centre +/- half the cell
// size on each axis), 0 when the point is inside it -- what
// `tick_foliage_cells` opens/closes a cell by. Because the visibility radius
// (25000 cm, config/monsters/populations/world.json:5) is smaller than one
// cell (25600 cm), a player is ever in range of at most a 3x3 neighbourhood
// of cells.
double foliage_cell_distance_cm(const FoliageCell& cell, double player_x_cm, double player_y_cm);

// The order `tick_foliage_cells` opens one connection's cells in, nearest
// first by `distance_of(actor)` (`foliage_cell_distance_cm` from the player).
// The pass opens at most `population_opens_per_tick_` cells a connection per
// tick, and the up to nine cells of a 3x3 neighbourhood (more with the
// duplicate-named ones) can be more than that. In actor order, the order
// `foliage_cells_near` returns them in, the cell the player stands in could
// wait a tick behind cells further off, and a node reached right after a
// login or a teleport then had no F prompt and no cast bar
// (docs/open-defects.md, "a node reached before its cell is open"). Nearest
// first, the player's own cell (distance 0) opens on the first tick and the
// rest of the budget goes to the cells nearest it. Equal distances keep actor
// order, so the budget still goes to the same cells tick after tick.
template <class DistanceOf>
void order_foliage_opens_nearest_first(std::vector<uint64_t>& actors, DistanceOf&& distance_of) {
    if (actors.size() < 2) return;
    std::vector<std::pair<double, uint64_t>> keyed;
    keyed.reserve(actors.size());
    for (const auto actor : actors) keyed.emplace_back(distance_of(actor), actor);
    std::sort(keyed.begin(), keyed.end());
    for (size_t i = 0; i < keyed.size(); ++i) actors[i] = keyed[i].second;
}

}
