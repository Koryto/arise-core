#pragma once
// Live rates: the operator's multipliers on the server's own rates (XP, damage, death wear, harvest yield and respawn, loot, speeds),
// changed in world.live_rates (migration 128) and picked up within seconds by storage/live_rates_poller.h, no restart.
// The server-side value of a row is 1.0 until the poller has read it, and in replay mode forever.
//
// Header-only: the choke points (abilities, gathering, world state) read factor(Rate) on whatever thread they run on, so
// the values are relaxed atomics. The table below is the one list of keys; the migration seeds the same keys with the same
// bounds (test_live_rates compares them). Retail has no such multipliers: these are this server's tuning, not evidence.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::live_rates {

enum class Rate : size_t {
    XpCharacter, XpProfession, XpWeapon, XpNode, XpGuild,
    DamagePlayer, DamageCreature, DeathWear,
    HarvestYield, HarvestRespawn, LootAmount, LootChance, LootGlint,
    MovePlayer, MoveMount, MoveCreature, GatherSpacing, HuntShare,
    GatherBandT1, GatherBandT2, GatherBandT3, GatherBandT4, GatherBandT5,  // in tier order: `gather_band_rate` indexes from T1
    GatherVacatedRadius, GatherVacatedTime, GatherReshuffle, WorldBosses, NodeMaintenance, ShipDamage, ShipWeapons, GatherRetailFloor,
    PetPvp, RespawnPhaseOut, PartyDisparity, FreeholdUpkeep, WorldBossHealth, WorldBossDamage,
    Count
};

struct Entry {
    const char* key;   // world.live_rates.key
    double min, max;   // world.live_rates.min_factor, max_factor: what the row may hold, and what a read is clamped to
};

// In the order of Rate. The bounds are the migration's; loot_amount above ~3 is untested in the client (the corpse's slot
// ceiling is unknown, it needs a probe). The move_* factors scale MoveSpeedMult (a character's sheet, a mount's row 8) and a
// creature's run speed; below 1 the movement judges keep their factor-1 allowance.
inline constexpr std::array<Entry, static_cast<size_t>(Rate::Count)> kRates{{
    {"xp_character", 0, 100}, {"xp_profession", 0, 100}, {"xp_weapon", 0, 100}, {"xp_node", 0, 100}, {"xp_guild", 0, 100},
    {"damage_player", 0.1, 10}, {"damage_creature", 0.1, 10}, {"death_wear", 0, 10},
    {"harvest_yield", 0.1, 10}, {"harvest_respawn", 0.05, 10}, {"loot_amount", 0.1, 10},
    {"loot_chance", 0.1, 10}, {"loot_glint", 0, 10},
    {"move_player", 0.5, 3}, {"move_mount", 0.5, 3}, {"move_creature", 0.5, 3}, {"gather_spacing", 0, 10},
    {"hunt_share", 0, 1},
    // gather_band_t1..t5: the multiplier on every kind's band (min and max) of that resource tier, world/gathering/gathering_tuning.h
    // `DynamicGathering::live_band`. 0 = the tier holds none, 10 = ten times the band; the dynamic tuner does not steer them
    // (config/dynamic-tuning.json names none; owner decision 2026-11-26).
    {"gather_band_t1", 0, 10}, {"gather_band_t2", 0, 10}, {"gather_band_t3", 0, 10}, {"gather_band_t4", 0, 10}, {"gather_band_t5", 0, 10},
    // gather_vacated_radius / gather_vacated_time: the factors on the vacated spot block's radius and duration, config/gathering-tuning.json
    // dynamic_gathering.vacated_block (world/gathering/dynamic_gathering.h "Vacated spots"). 0 switches the block off; the dynamic tuner does not
    // steer them (owner decision 2026-11-26).
    {"gather_vacated_radius", 0, 10}, {"gather_vacated_time", 0, 10},
    // gather_reshuffle: the factor on every gatherable row's re-roll interval (retail 20-24 h for most): 0.25 moves the nodes nobody
    // harvested every 5-6 h. A change shortens or stretches the timers already running at once. Not steered by the dynamic tuner.
    {"gather_reshuffle", 0.05, 10},
    // world_bosses: 1 (default) the world bosses stand and their events start; 0 they are held out of the world and their events neither
    // start nor keep running (docs/monster-population.md "World bosses"). A switch, not a multiplier: `world_bosses_on` reads it. Not steered
    // by the dynamic tuner: `is_combat_invariant_rate` holds it at the operator's value (test_live_rates pins it).
    {"world_bosses", 0, 1},
    // node_maintenance: the factor on the whole weekly bill of a node's service buildings, copper and materials (docs/settlement-building-boons.md
    // "Maintenance", features/nodes/data/node_maintenance.h): 1 as the cost rows say, 0 nothing is charged, 10 ten times. Read when a due instant
    // passes. Not steered by the dynamic tuner, like world_bosses (`is_combat_invariant_rate`; test_live_rates pins it).
    {"node_maintenance", 0, 10},
    // ship_damage: 1 (default) players' abilities harm a ship whose alignment allows it and a ship at 0 sinks; 0 nothing harms a ship
    // (docs/boats.md 4.15). A switch, read by `ship_damage_on`; not steered by the dynamic tuner (`is_combat_invariant_rate`).
    {"ship_damage", 0, 1},
    // ship_weapons: 1 (default) a ship's owner and their party can man its radar station and fire its potion launcher; 0 nobody mans it
    // (docs/boats.md 4.16). A switch, read by `ship_weapons_on`; not steered by the dynamic tuner (`is_combat_invariant_rate`).
    {"ship_weapons", 0, 1},
    // gather_retail_floor: 1 (default) the bands, the spacing and the vacated block of dynamic gathering decide where a kind's nodes stand,
    // never how many: every row asks retail's own roll and a node stands past its band, or inside the spacing, rather than not at all
    // (owner rule "retail or better", #1725; world/gathering/dynamic_gathering.h "Retail floor"). 0: the bands and the spacing are hard limits
    // and the rows ask only what they hold. A switch: `gather_retail_floor_on` reads it. Not steered by the dynamic tuner.
    {"gather_retail_floor", 0, 1},
    // pet_pvp: 1 (default) a Summoner's pet fights players its owner may harm -- ordered, assisting, defending, its swings and its
    // kit, its blows its owner's harm (docs/summoner.md "Pet versus player"); 0 a pet takes no player for a target and lands no
    // blow on one, as before. A switch: `pet_pvp_on` reads it. Not steered by the dynamic tuner (`is_combat_invariant_rate`).
    {"pet_pvp", 0, 1},
    // respawn_phase_out: 1 (default) a respawn hides the pawn and phases it out until the client's ServerClientIsReadyToPhaseIn, as retail
    // (docs/moving-a-player.md "The phase-out"); 0 the respawn moves a visible pawn and the server's hold alone lets it fall. A switch:
    // `respawn_phase_out_on` reads it. Not steered by the dynamic tuner (`is_combat_invariant_rate`).
    {"respawn_phase_out", 0, 1},
    // party_disparity: how much of retail's ExperienceLevelDisparityMultCurve a party's kill applies (issue #1838, docs/anticheat.md section 9,
    // `disparity_share`): 1 (default) all of it, a payee 6-9 levels under the party's highest earns 80-20 % and from 10 levels nothing;
    // 0 none. Not steered by the dynamic tuner (`is_combat_invariant_rate`; test_live_rates pins it).
    {"party_disparity", 0, 1},
    // freehold_upkeep: the factor on the weekly gold upkeep of player freeholds (config/freeholds.json, features/freeholds/net/freehold_upkeep.h):
    // 1 as configured, 0 upkeep is paused (nothing charged or evicted), up to 10x. Not steered by the dynamic tuner (`is_combat_invariant_rate`).
    {"freehold_upkeep", 0, 10},
    // world_boss_health / world_boss_damage: this server's own tuning of the world bosses for a raid of the owner's size (20-30
    // players), over retail's numbers, which stay the default 1. Each a multiplier, 0.5 to 10, on every world boss and every
    // creature of one -- its event's, an add it stands (`NpcPlacement::world_boss_tuned`): health when standing, un-gating, or
    // on an idle full-HP boss (`world_boss_health`), damage on every blow it lands (`world_boss_factor`). Not steered by the dynamic tuner.
    {"world_boss_health", 0.5, 10}, {"world_boss_damage", 0.5, 10},
}};

/// The rate that multiplies the bands of resource tier `tier` (1-5); nothing for a tier with none (0, a kind named for its band with no tier).
inline std::optional<Rate> gather_band_rate(unsigned tier) {
    if (tier < 1 || tier > 5) return std::nullopt;
    return static_cast<Rate>(static_cast<size_t>(Rate::GatherBandT1) + tier - 1);
}

enum class DynamicMode : uint8_t { Shadow, Active };

/// Diagnostics snapshot published by the dynamic auto-tuner and returned by `rates.get`.
struct DynamicSnapshot {
    bool enabled = false;
    DynamicMode mode = DynamicMode::Shadow;
    double n_econ = 0.0;
    double n_live = 0.0;
    double copper_trim = 1.0;
    double node_xp_trim = 1.0;
    double net_copper_ratio = 1.0;
    double caravan_hp = 1.0;
    double turn_in_saturation = 1.0;
    double settlement_crate_credit = 1.0;
    double settlement_generation = 1.0;
    double settlement_treasury = 1.0;
    double settlement_build_time = 1.0;
    std::map<std::string, double> computed_rates;
    std::map<std::string, double> applied_rates;
    std::string updated_at_utc;
};

/// Returns true for rate keys strictly forbidden from dynamic scaling (combat core invariance).
inline bool is_combat_invariant_rate(std::string_view key) {
    return key == "damage_player" || key == "damage_creature" || key == "xp_character" || key == "xp_weapon" ||
           key == "death_wear" || key == "move_player" || key == "move_mount" || key == "move_creature" ||
           key == "hunt_share" || key == "world_bosses" ||  // world_bosses: an operator's switch, never a tuner's value
           key == "node_maintenance" ||                  // node_maintenance: the operator's own sink on the nodes, never a tuner's value
           key == "ship_damage" ||                       // ship_damage: an operator's switch, never a tuner's value
           key == "ship_weapons" ||                      // ship_weapons: the same
           key == "gather_retail_floor" ||               // gather_retail_floor: an operator's switch, never a tuner's value
           key == "pet_pvp" ||                           // pet_pvp: an operator's switch, never a tuner's value
           key == "respawn_phase_out" ||                 // respawn_phase_out: an operator's switch, never a tuner's value
           key == "party_disparity" ||                   // party_disparity: a retail rule's switch, never a tuner's value
           key == "freehold_upkeep" ||                   // freehold_upkeep: the operator's own sink on freeholds, never a tuner's value
           key == "world_boss_health" || key == "world_boss_damage";  // world boss raid tuning: never a tuner's value
}

enum class DynamicRate : size_t {
    CaravanHp,
    TurnInSaturation,
    SettlementCrateCredit,
    SettlementGeneration,
    SettlementTreasury,
    SettlementBuildTime,
    Count
};

struct DynamicEntry {
    const char* key;
    double min, max;
};

inline constexpr std::array<DynamicEntry, static_cast<size_t>(DynamicRate::Count)> kDynamicRates{{
    {"caravan_hp", 0.1, 10.0},
    {"turn_in_saturation", 0.05, 50.0},
    {"settlement_crate_credit", 0.25, 25.0},
    {"settlement_generation", 0.25, 25.0},
    {"settlement_treasury", 0.25, 25.0},
    {"settlement_build_time", 0.05, 5.0},
}};

/// Hot runtime override set via GM console (`tuning.set`) so operators can switch auto-tuner ON/OFF/Shadow
/// immediately without editing read-only config/ files.
struct DynamicRuntimeOverride {
    std::optional<bool> enabled;
    std::optional<DynamicMode> mode;
    uint64_t generation = 0;
};

namespace detail {
struct Values {
    std::array<std::atomic<double>, static_cast<size_t>(Rate::Count)> operator_v;
    std::array<std::atomic<double>, static_cast<size_t>(Rate::Count)> dynamic_v;
    std::array<std::atomic<double>, static_cast<size_t>(Rate::Count)> v;
    // The active tuner sent a row for this key: its value alone applies (owner decision 2026-11-25: the tuner's rates
    // must not multiply with ours).
    std::array<std::atomic<bool>, static_cast<size_t>(Rate::Count)> dynamic_owned{};
    std::array<std::atomic<double>, static_cast<size_t>(DynamicRate::Count)> dynamic_only_v;
    std::atomic<bool> speeds_changed{false};   // a move_* factor changed since the game thread last took it (take_speed_change)
    std::atomic<bool> world_boss_health_changed{false};  // world_boss_health changed since the game thread last took it (take_world_boss_health_change)
    mutable std::mutex rate_mu;                // serializes load / set_dynamic / clear_dynamic writes (lock order: snapshot_mu -> rate_mu)
    mutable std::mutex snapshot_mu;
    DynamicSnapshot dynamic_snapshot;
    DynamicRuntimeOverride dynamic_override;
    bool config_dynamic_enabled = false;
    DynamicMode config_dynamic_mode = DynamicMode::Shadow;
    std::filesystem::path tuning_override_path;
    Values() {
        for (auto& value : operator_v) value.store(1.0, std::memory_order_relaxed);
        for (auto& value : dynamic_v) value.store(1.0, std::memory_order_relaxed);
        for (auto& value : v) value.store(1.0, std::memory_order_relaxed);
        for (auto& value : dynamic_only_v) value.store(1.0, std::memory_order_relaxed);
    }
};
inline Values& values() {
    static Values instance;
    return instance;
}
}  // namespace detail

/// The applied factor now, clamped to bounds: the active tuner's value for a key it steers, else the operator's.
/// 1.0 until a row was read. Any thread.
inline double factor(Rate rate) {
    return detail::values().v[static_cast<size_t>(rate)].load(std::memory_order_relaxed);
}

/// The world bosses' switch (`world_bosses`, 0 to 1): on at the default 1, off under half of the range. Any thread.
inline constexpr double kWorldBossesOnAt = 0.5;
inline bool world_bosses_on() { return factor(Rate::WorldBosses) >= kWorldBossesOnAt; }

/// `rate` (world_boss_health or world_boss_damage) for a creature that is a world boss or one of its creatures (`tuned`), else 1.
inline double world_boss_factor(Rate rate, bool tuned) { return tuned ? factor(rate) : 1.0; }

/// A creature's health as it stands: `health` times world_boss_health for a world boss or one of its creatures, rounded, at least
/// 1 and at most what an int32 holds. Also re-applied when a held world boss un-gates or when world_boss_health changes on an
/// idle full-HP world boss.
inline int32_t world_boss_health(int32_t health, bool tuned) {
    if (!tuned || health <= 0) return health;
    const double scaled = std::round(static_cast<double>(health) * factor(Rate::WorldBossHealth));
    return static_cast<int32_t>(std::clamp(scaled, 1.0, static_cast<double>(std::numeric_limits<int32_t>::max())));
}
/// The respawn phase-out's switch (`respawn_phase_out`, 0 to 1): on at the default 1, off under half. Any thread.
inline bool respawn_phase_out_on() { return factor(Rate::RespawnPhaseOut) >= kWorldBossesOnAt; }

/// The ship damage switch (`ship_damage`, 0 to 1): on at the default 1, off under half of the range, as `world_bosses_on`. Any thread.
inline bool ship_damage_on() { return factor(Rate::ShipDamage) >= kWorldBossesOnAt; }

/// The ship weapons switch (`ship_weapons`, 0 to 1): on at the default 1, off under half of the range. Any thread.
inline bool ship_weapons_on() { return factor(Rate::ShipWeapons) >= kWorldBossesOnAt; }

/// The retail floor of dynamic gathering (`gather_retail_floor`, 0 to 1): on at the default 1, off under half. Any thread.
inline bool gather_retail_floor_on() { return factor(Rate::GatherRetailFloor) >= 0.5; }

/// Pet versus player's switch (`pet_pvp`, 0 to 1): on at the default 1, off under half of the range. Any thread.
inline bool pet_pvp_on() { return factor(Rate::PetPvp) >= kWorldBossesOnAt; }

/// A party payee's share of its experience after retail's disparity curve gave `curve` (1 - its cut), at the operator's
/// `party_disparity` (1: the curve, 0: no cut). Any thread.
inline double disparity_share(double curve) { return 1.0 - factor(Rate::PartyDisparity) * (1.0 - curve); }

/// Whether the active tuner steers `rate` now; then the server's own env rate for it (AOC_NODE_XP_RATE) is not applied either.
inline bool tuner_owns(Rate rate) {
    return detail::values().dynamic_owned[static_cast<size_t>(rate)].load(std::memory_order_relaxed);
}

/// The dynamic-only factor now (`caravan_hp`, `turn_in_saturation`): 1.0 until dynamic tuning is active. Any thread.
inline double dynamic_factor(DynamicRate rate) {
    return detail::values().dynamic_only_v[static_cast<size_t>(rate)].load(std::memory_order_relaxed);
}

/// The table entry for `key`, or nullptr (the console's rates.set checks against it before the database does).
inline const Entry* entry_of(std::string_view key) {
    for (const auto& entry : kRates)
        if (key == entry.key) return &entry;
    return nullptr;
}

/// The factor applied now for `key`, or nothing for a key that is not in kRates.
inline std::optional<double> factor_of(std::string_view key) {
    for (size_t i = 0; i < kRates.size(); ++i)
        if (key == kRates[i].key) return factor(static_cast<Rate>(i));
    return std::nullopt;
}

/// The dynamic multiplier currently folded into `key` (1.0 when untouched or in shadow mode), or nothing if unknown.
inline std::optional<double> dynamic_factor_of(std::string_view key) {
    for (size_t i = 0; i < kRates.size(); ++i)
        if (key == kRates[i].key) return detail::values().dynamic_v[i].load(std::memory_order_relaxed);
    return std::nullopt;
}

/// The operator multiplier from world.live_rates for `key`, or nothing if unknown.
inline std::optional<double> operator_factor_of(std::string_view key) {
    for (size_t i = 0; i < kRates.size(); ++i)
        if (key == kRates[i].key) return detail::values().operator_v[i].load(std::memory_order_relaxed);
    return std::nullopt;
}

struct Row {
    std::string key;
    double factor;
};

struct Change {
    std::string key;
    double from, to;
};

namespace detail {
inline double recompute_applied(size_t i) {
    const double op = values().operator_v[i].load(std::memory_order_relaxed);
    const double dyn = values().dynamic_v[i].load(std::memory_order_relaxed);
    const double chosen = values().dynamic_owned[i].load(std::memory_order_relaxed) ? dyn : op;
    const double combined = std::isfinite(chosen) ? std::clamp(chosen, kRates[i].min, kRates[i].max) : 1.0;
    const double before = values().v[i].exchange(combined, std::memory_order_relaxed);
    if (before != combined && i >= static_cast<size_t>(Rate::MovePlayer) && i <= static_cast<size_t>(Rate::MoveCreature))
        values().speeds_changed.store(true, std::memory_order_release);
    if (before != combined && i == static_cast<size_t>(Rate::WorldBossHealth))
        values().world_boss_health_changed.store(true, std::memory_order_release);
    return before;
}
}  // namespace detail

/// Sets every operator factor from `rows`, the whole table read at once: a key with no row is 1.0, a key that is not in kRates is
/// ignored, a value that is not a finite number of 0 or more is 1.0 (its key goes into `rejected`), any other value is
/// clamped to the key's bounds. Returns the applied factors that changed.
inline std::vector<Change> load(const std::vector<Row>& rows, std::vector<std::string>* rejected = nullptr) {
    std::lock_guard<std::mutex> rate_lock(detail::values().rate_mu);
    std::vector<Change> changes;
    for (size_t i = 0; i < kRates.size(); ++i) {
        double next = 1.0;
        for (const auto& row : rows) {
            if (row.key != kRates[i].key) continue;
            if (std::isfinite(row.factor) && row.factor >= 0.0) next = std::clamp(row.factor, kRates[i].min, kRates[i].max);
            else if (rejected) rejected->push_back(row.key);
            break;
        }
        detail::values().operator_v[i].store(next, std::memory_order_relaxed);
        const double before = detail::recompute_applied(i);
        const double after = detail::values().v[i].load(std::memory_order_relaxed);
        if (before != after) changes.push_back({kRates[i].key, before, after});
    }
    return changes;
}

namespace detail {
inline std::vector<Change> set_dynamic_locked(const std::vector<Row>& rows) {
    std::vector<Change> changes;
    for (size_t i = 0; i < kRates.size(); ++i) {
        double next = 1.0;
        bool owned = false;
        if (!is_combat_invariant_rate(kRates[i].key)) {
            for (const auto& row : rows) {
                if (row.key != kRates[i].key) continue;
                if (std::isfinite(row.factor) && row.factor > 0.0) {
                    next = std::clamp(row.factor, kRates[i].min, kRates[i].max);
                    owned = true;
                }
                break;
            }
        }
        values().dynamic_v[i].store(next, std::memory_order_relaxed);
        values().dynamic_owned[i].store(owned, std::memory_order_relaxed);
        const double before = recompute_applied(i);
        const double after = values().v[i].load(std::memory_order_relaxed);
        if (before != after) changes.push_back({kRates[i].key, before, after});
    }
    for (size_t i = 0; i < kDynamicRates.size(); ++i) {
        double next = 1.0;
        for (const auto& row : rows) {
            if (row.key != kDynamicRates[i].key) continue;
            if (std::isfinite(row.factor) && row.factor > 0.0)
                next = std::clamp(row.factor, kDynamicRates[i].min, kDynamicRates[i].max);
            break;
        }
        const double before = values().dynamic_only_v[i].exchange(next, std::memory_order_relaxed);
        if (before != next) changes.push_back({kDynamicRates[i].key, before, next});
    }
    return changes;
}
}  // namespace detail

/// Sets every dynamic multiplier from `rows` (missing keys reset to 1.0; combat-invariant keys are always held at 1.0)
/// and recomputes the applied factors: a key with a valid row is the tuner's alone, every other key the operator's.
/// Also updates DynamicRate keys (`caravan_hp`, `turn_in_saturation`).
inline std::vector<Change> set_dynamic(const std::vector<Row>& rows) {
    std::lock_guard<std::mutex> rate_lock(detail::values().rate_mu);
    return detail::set_dynamic_locked(rows);
}

/// Resets every dynamic factor back to 1.0 without touching operator overrides.
inline void clear_dynamic() { set_dynamic({}); }

/// The rows the tuner hands to `set_dynamic` for `snapshot`: its applied rates while it is on and active, none otherwise.
/// A shadow snapshot's applied rates are all 1.0; handed on as rows they would own every steered key and hide the
/// operator's panel values behind 1.0 (live 2026-11-25: loot_glint 0.5 read 1.0 in shadow mode).
inline std::vector<Row> dynamic_rows_of(const DynamicSnapshot& snapshot) {
    std::vector<Row> rows;
    if (!snapshot.enabled || snapshot.mode != DynamicMode::Active) return rows;
    rows.reserve(snapshot.applied_rates.size());
    for (const auto& [key, value] : snapshot.applied_rates) rows.push_back({key, value});
    return rows;
}

/// Atomically applies `rows` and publishes `snapshot` only if no newer `tuning.set` override raced in
/// since `expected_generation` was observed. Returns changes on commit, or std::nullopt if stale.
inline std::optional<std::vector<Change>> publish_dynamic_if_generation(
    uint64_t expected_generation, const std::vector<Row>& rows, DynamicSnapshot snapshot) {
    auto& vals = detail::values();
    std::lock_guard<std::mutex> snap_lock(vals.snapshot_mu);
    if (vals.dynamic_override.generation != expected_generation) return std::nullopt;
    std::lock_guard<std::mutex> rate_lock(vals.rate_mu);
    auto changes = detail::set_dynamic_locked(rows);
    vals.dynamic_snapshot = std::move(snapshot);
    return changes;
}

/// Publishes the latest dynamic-tuner diagnostics snapshot for `rates.get`.
inline void publish_dynamic_snapshot(DynamicSnapshot snapshot) {
    std::lock_guard<std::mutex> lock(detail::values().snapshot_mu);
    detail::values().dynamic_snapshot = std::move(snapshot);
}

inline DynamicSnapshot current_dynamic_snapshot() {
    std::lock_guard<std::mutex> lock(detail::values().snapshot_mu);
    return detail::values().dynamic_snapshot;
}

inline void set_tuning_override_path(std::filesystem::path path) {
    std::lock_guard<std::mutex> lock(detail::values().snapshot_mu);
    detail::values().tuning_override_path = std::move(path);
}

inline std::filesystem::path tuning_override_path() {
    std::lock_guard<std::mutex> lock(detail::values().snapshot_mu);
    return detail::values().tuning_override_path;
}

inline void set_dynamic_config_defaults(bool enabled, DynamicMode mode) {
    std::lock_guard<std::mutex> lock(detail::values().snapshot_mu);
    detail::values().config_dynamic_enabled = enabled;
    detail::values().config_dynamic_mode = mode;
}

inline std::pair<bool, DynamicMode> dynamic_config_defaults() {
    std::lock_guard<std::mutex> lock(detail::values().snapshot_mu);
    return {detail::values().config_dynamic_enabled, detail::values().config_dynamic_mode};
}

inline DynamicRuntimeOverride dynamic_runtime_override() {
    std::lock_guard<std::mutex> lock(detail::values().snapshot_mu);
    return detail::values().dynamic_override;
}

/// Applies a hot GM runtime override for dynamic auto-tuning. Turning it OFF or Shadow clears live dynamic
/// multipliers immediately (< 1ms); re-enabling Active applies immediately from the latest computed snapshot
/// and wakes the poller on its next pass.
inline void set_dynamic_runtime_override(std::optional<bool> enabled, std::optional<DynamicMode> mode) {
    auto& vals = detail::values();
    std::lock_guard<std::mutex> lock(vals.snapshot_mu);
    std::lock_guard<std::mutex> rate_lock(vals.rate_mu);
    vals.dynamic_override.enabled = enabled;
    vals.dynamic_override.mode = mode;
    ++vals.dynamic_override.generation;
    const bool eff_enabled = enabled.value_or(vals.config_dynamic_enabled);
    const DynamicMode eff_mode = mode.value_or(vals.config_dynamic_mode);
    vals.dynamic_snapshot.enabled = eff_enabled;
    vals.dynamic_snapshot.mode = eff_mode;
    if (!eff_enabled || eff_mode != DynamicMode::Active) {
        vals.dynamic_snapshot.applied_rates.clear();
        vals.dynamic_snapshot.caravan_hp = 1.0;
        vals.dynamic_snapshot.turn_in_saturation = 1.0;
        vals.dynamic_snapshot.settlement_crate_credit = 1.0;
        vals.dynamic_snapshot.settlement_generation = 1.0;
        vals.dynamic_snapshot.settlement_treasury = 1.0;
        vals.dynamic_snapshot.settlement_build_time = 1.0;
        detail::set_dynamic_locked({});
    } else {
        std::vector<Row> active_rows;
        vals.dynamic_snapshot.applied_rates = vals.dynamic_snapshot.computed_rates;
        for (const auto& [k, v] : vals.dynamic_snapshot.computed_rates) {
            active_rows.push_back({k, v});
            if (k == "caravan_hp") vals.dynamic_snapshot.caravan_hp = v;
            else if (k == "turn_in_saturation") vals.dynamic_snapshot.turn_in_saturation = v;
            else if (k == "settlement_crate_credit") vals.dynamic_snapshot.settlement_crate_credit = v;
            else if (k == "settlement_generation") vals.dynamic_snapshot.settlement_generation = v;
            else if (k == "settlement_treasury") vals.dynamic_snapshot.settlement_treasury = v;
            else if (k == "settlement_build_time") vals.dynamic_snapshot.settlement_build_time = v;
        }
        if (!active_rows.empty()) detail::set_dynamic_locked(active_rows);
    }
}

/// Scales a player-driven node treasury revenue credit by `DynamicRate::SettlementTreasury`
/// (minted bonus for small populations; zero extra player tax; returns `amount` unchanged at 1.0).
inline int64_t scale_settlement_treasury_credit(int64_t amount) {
    if (amount <= 0) return amount;
    const double mult = dynamic_factor(DynamicRate::SettlementTreasury);
    if (!(mult > 0.0) || !std::isfinite(mult) || mult == 1.0) return amount;
    const double scaled = std::round(static_cast<double>(amount) * mult);
    if (!std::isfinite(scaled) || scaled <= 0.0) return amount;
    return static_cast<int64_t>(std::min<double>(scaled, static_cast<double>(std::numeric_limits<int64_t>::max() / 2)));
}

/// Scales a destination node's raw 7-day crate turn-in count by `TurnInSaturation` so both server payout
/// and RPC 193 `window.counts` agree to the exact copper. Zero always stays zero.
inline uint64_t scaled_turn_ins(uint64_t raw_count) {
    if (raw_count == 0) return 0;
    const double f = dynamic_factor(DynamicRate::TurnInSaturation);
    if (!(f > 0.0) || !std::isfinite(f)) return raw_count;
    const double product = static_cast<double>(raw_count) * f;
    if (product >= static_cast<double>(std::numeric_limits<uint32_t>::max()))
        return std::numeric_limits<uint32_t>::max();
    return std::max<uint64_t>(1, static_cast<uint64_t>(std::ceil(product - product * 1e-12)));
}

/// Whether a move_* factor changed since the last call: the game thread then sends every character's sheet and every mount's
/// speed again, so the clients move at the new speed now and not at their next buff. Once per change.
inline bool take_speed_change() {
    return detail::values().speeds_changed.exchange(false, std::memory_order_acq_rel);
}

/// Whether `world_boss_health` changed since the last call: the game thread recomputes health on idle full-HP
/// `world_boss_tuned` population actors (`GameServer::tick_world_boss_switch`). Once per change.
inline bool take_world_boss_health_change() {
    return detail::values().world_boss_health_changed.exchange(false, std::memory_order_acq_rel);
}

/// `n` x the factor, rounded: a positive count under a positive factor stays at least 1 (a harvest under 0.1 still pays
/// one), a factor of 0 gives 0, and the product saturates at INT64_MAX. Zero or negative `n` is returned as it is.
inline int64_t scaled(int64_t n, Rate rate) {
    if (n <= 0) return n;
    const double f = factor(rate);
    if (!(f > 0.0)) return 0;
    const double product = static_cast<double>(n) * f;
    if (product >= 9.2233720368547758e18) return std::numeric_limits<int64_t>::max();
    return std::max<int64_t>(1, std::llround(product));
}

/// `scaled` for a stack size or any other uint32 count, saturating at UINT32_MAX.
inline uint32_t scaled_count(uint32_t n, Rate rate) {
    return static_cast<uint32_t>(std::min<int64_t>(scaled(n, rate), std::numeric_limits<uint32_t>::max()));
}

}  // namespace aoc::live_rates
