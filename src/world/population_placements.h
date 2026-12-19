#pragma once
// Which way each placed creature faces, and the level range its population
// set gives it: design/population-placements.json, written by
// design generator out of CacheDB's PopulationSet records
// and worldSpawns (docs/monster-population.md, "Facing" and "Set level").
//
// tools/import_population.py stands every creature at yaw 0: worldSpawns
// gives a world location and no rotation. Retail faces it set yaw + in-set
// yaw -- 707 of 736 retail opens within 1 cm of their placement do -- and the
// file carries that per placement id, with the rule it came by:
//
//   composed     the set's yaw plus the in-set entry's, as written
//   random_flag  the entry's bRandomRotation is set
//   area         a point of an area record, which has no rotation record
//   unmatched    no set entry fits the placement's location
//
// `apply` faces a composed placement as written; a random_flag or area one a
// yaw seeded from its spawn slot, (FNV-1a 64 of the slot % 36000) / 100
// degrees -- a SERVER choice, so a point faces the same way every start and
// a field of them does not all stare north; an unmatched one, and every
// placement the file does not name, keeps the yaw it loaded with. Positions
// are never moved.
//
// The set's min/maxLevelOverride, where both are set, is stored as the
// placement's `perception_level_range` when the level the placement stands at
// lies outside it: retail rolls a creature's level in it before the
// instance's own range (protocol-ref, SEEN), and this server keeps the level
// it already rolls for health, damage and rank and reads the range for the
// aggro level curve alone (docs/creature-ai.md, "Notice"). world.json stands
// a set's creatures at the set's own level since the population import reads
// the overrides, and its facing is this file's (one placement, one answer:
// docs/monster-population.md), so over world.json `apply` changes nothing and
// the aggro curve reads the level the creature stands at.
//
// The aggro radius its spawn gives it (`aggro_radius_overrides`: CacheDB's
// t230 instance records' bOverrideAggroRadius/AggroRadius by instance guid,
// t229 asset records' by asset guid), stored as the placement's
// `aggro_radius_override_cm`: the asset's where it has one, else the
// instance's -- retail's ApplyPopulationRecordData writes the instance's over
// the class's AggroRadius and the asset's over that (protocol-ref..
// protocol-ref, SEEN). Keyed by guid, not placement id, so every placement and
// every respawn alternative of a spawn record gets it, in whatever population
// file it stands, named in `placements` or not. What the notice does with it
// is docs/creature-ai.md's, "Notice" (net/game_server/npc_attacks.inl,
// `npc_notice_radius`).
//
// The rare-spawn tag its spawn records give it (`rare_spawn_records`:
// CacheDB's t229 asset records, t17 asset sets and t230 instance records that
// carry npc.stature.rareSpawn), stored as the placement's `rare_spawn`. Retail
// adds the tags of the instance, asset set, asset and population set records a
// creature was made from to the class's own (protocol-ref), so the
// tag is the spawn's and not the class's: a record names a guid, whatever
// population file the placement stands in. An asset-set tag is written as the
// (instance, asset) pairs of the sets it covers, not as instance guids, so an
// instance that lists a tagged and an untagged set does not tag its other
// assets (docs/monster-population.md, "The rare-spawn tag").
#include "world/monster_population.h"
// The other table applied over the population's placements, their height on a typed node town's own landscape
// (design/population-platform-ground.json): here so that what includes this one -- the game server -- has it too.
#include "world/population_platform_ground.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace aoc::world {

struct PlacementRecord {
    enum class Rule : uint8_t { Composed, RandomFlag, Area, Unmatched };
    Rule rule = Rule::Composed;
    std::optional<double> yaw_deg;
    std::optional<std::pair<int32_t, int32_t>> set_level;
};

class PopulationPlacements {
public:
    /// Reads `path`; never throws. A missing or malformed file is empty and
    /// says why in `problem()`; an entry that does not keep to the file's
    /// contract is left out and counted there.
    static PopulationPlacements load(const std::filesystem::path& path);

    const PlacementRecord* find(const std::string& id) const;
    size_t size() const { return records_.size(); }
    bool empty() const {
        return records_.empty() && instance_aggro_.empty() && asset_aggro_.empty() && asset_leash_.empty() &&
               rare_assets_.empty() && rare_instances_.empty() && rare_pairs_.empty();
    }
    const std::string& problem() const { return problem_; }

    /// The largest aggro radius the file may give, in cm: CacheDB's largest
    /// is 1 km (100000). Anything past it, negative or not finite is refused.
    static constexpr double kMaxAggroRadiusCm = 100000.0;
    /// The largest leash radius override the file may give, in cm.
    static constexpr double kMaxLeashRadiusCm = 100000.0;
    /// The spawn's own aggro radius for a placement of instance record
    /// `spawn_record` from population asset `definition_guid`: the asset's
    /// where the file has one (it wins, as in retail), else the instance's.
    /// (radius cm, whether it is the asset's), or nothing.
    std::optional<std::pair<double, bool>> aggro_radius(uint64_t spawn_record, uint64_t definition_guid) const;
    size_t aggro_instances() const { return instance_aggro_.size(); }
    size_t aggro_assets() const { return asset_aggro_.size(); }
    /// The population asset's own leash radius override (t229 bOverrideLeashRadius),
    /// or nothing when the asset leaves the class's LeashDistance alone.
    std::optional<double> leash_radius(uint64_t definition_guid) const;
    size_t leash_assets() const { return asset_leash_.size(); }

    /// Whether a placement of instance record `spawn_record` from population
    /// asset `definition_guid` carries the rare-spawn tag: its asset is
    /// tagged, or its instance is, or that very (instance, asset) pair is --
    /// an asset set's tag, for the assets of the set only. A zero guid, a
    /// roster or GM spawn's, names no record.
    bool rare_spawn(uint64_t spawn_record, uint64_t definition_guid) const;
    size_t rare_assets() const { return rare_assets_.size(); }
    size_t rare_instances() const { return rare_instances_.size(); }
    size_t rare_pairs() const { return rare_pairs_.size(); }

    /// (FNV-1a 64 of `spawn_slot` % 36000) / 100: the yaw a random_flag or
    /// area placement faces.
    static double seeded_yaw(const std::string& spawn_slot);

    struct Applied {
        size_t composed = 0, seeded = 0, unmatched = 0, set_levels = 0, not_named = 0;
        // Placements given their spawn's own aggro radius, how many of them 0,
        // and how many their population asset's.
        size_t aggro_overrides = 0, aggro_zero = 0, aggro_from_asset = 0;
        // Placements given their population asset's own leash radius override.
        size_t leash_overrides = 0;
        // Placements given the rare-spawn tag by their spawn records.
        size_t rare_spawns = 0;
    };
    /// Faces every placement of `population`, and every alternative a
    /// respawn can draw, by the file; stores the set level ranges and the
    /// spawns' own aggro radii.
    Applied apply(MonsterPopulation& population) const;
    /// The same for one placement; whether the file names it in
    /// `placements`. Its aggro radius and its rare-spawn tag are set (or
    /// cleared) either way.
    bool apply(NpcPlacement& placement) const;
    /// The rare-spawn tag alone, on every placement of `population` and every
    /// alternative a respawn can draw, for a population `apply` does not
    /// face: the event file keeps the yaw it was written with. Returns how
    /// many of the placements carry the tag.
    size_t mark_rare_spawns(MonsterPopulation& population) const;
    /// The spawns' own CacheDB aggro radius overrides alone (t229 asset over
    /// t230 instance), on every placement of `population` and every
    /// alternative a respawn can draw, without altering yaws. Returns how many
    /// placements received an override.
    size_t apply_aggro_overrides(MonsterPopulation& population) const;
    /// The population assets' own CacheDB leash radius overrides alone (t229),
    /// without altering yaws. Returns how many placements received an override.
    size_t apply_leash_overrides(MonsterPopulation& population) const;

private:
    std::unordered_map<std::string, PlacementRecord> records_;
    std::unordered_map<uint64_t, double> instance_aggro_, asset_aggro_, asset_leash_;
    // rare_spawn_records: tagged asset guids, tagged instance guids, and the
    // (instance, asset) pairs an asset set's tag covers.
    std::unordered_set<uint64_t> rare_assets_, rare_instances_;
    std::set<std::pair<uint64_t, uint64_t>> rare_pairs_;
    std::string problem_;
};

} // namespace aoc::world
