#pragma once
// config/gathering-tuning.json: this server's own gathering-roll deviations
// from retail, off by default -- NOT a design-data export (design/ is
// client-derived and never hand-edited); this is a server-owned config file,
// the same "retail by default, our own deviation in our own file" rule
// config/rates.json and abilities/combat_settings.h already follow.
//
// First knob: rarity_quality_floor. Retail's own quality formulas
// already floor a *failed* rarity roll at a value keyed by the rolled
// rarity tier -- but only the one formula GetGatherableActorRarity()
// actually feeds does so with the node's own rarity
// (Artisan_Gathering_Hunting_Rarity_Prototype, design/stat-formulas.json:
// 1042-1045, equation Artisan_Gathering_Rarity_Prototype, design/stat-
// equations.json:171-173: Qual = 1,6,16,31,61,71,101 for rarity 0..6 on the
// `!succeed` branch). A gathering interaction whose own reward table names a
// different rarity formula -- the willow's own
// Artisan_Gathering_Lumberjacking_Rarity, which calls the *other*
// Artisan_Gathering_Rarity equation and never reads GetGatherableActorRarity
// at all (design/stat-formulas.json:1255-1257) -- gets no such floor from
// retail's own data. This knob is this server's own choice to guarantee one
// anyway for a gatherable actor's own rarity, not something a capture
// evidences (docs/gathering-wire.md "Rarity") -- hence off by default and
// named as a deviation only when it is one. The one harvest this switch does
// not govern is a freehold's planted plant: it is raised to the floor of the
// rarity it was planted with although `enabled` is false (raise_quality's
// `planted`; the user, 2026-10-15, docs/freeholds.md "Planting").
//
//     {
//       "rarity_quality_floor": {
//         "enabled": false,
//         "floors": { "0": 1, "1": 6, "2": 16, "3": 31, "4": 61, "5": 71, "6": 101 }
//       }
//     }
//
// Second knob: rare_spawn_quota_scale, stage 2 of rare gatherable spawns
// (docs/gathering-wire.md "Stage 2: the spawn worker"). Every placement rule
// a GatherableSpawnService row evaluates -- which instance, when, how many --
// is this server's own, run on retail's own qty_min/qty_max numbers
// (design/gatherable-spawners.json); no client code decides where a rare
// node spawns (docs/gathering-wire.md "What the client knows about
// spawning"). `enabled` off (retail) always rolls a row's quota against 1.0;
// on, `scale` replaces the 1.0 outright -- GatherableSpawner::evaluate_row's
// own `quota = round(rolled_qty * quota_scale)`, so 0.0 rolls every row's
// quota to 0 and places no rares at all.
//
//     {
//       "rare_spawn_quota_scale": { "enabled": false, "scale": 1.0 }
//     }
//
// Third knob: node_level_spawn_bonus (docs/gathering-wire.md "Node level and
// T2/T3 spawns"). A spawner of a named resource tier places more of its
// nodes inside the zone of a node that has levelled. The value is what the
// density there is multiplied by under a Metropolis; the levels below it
// take equal steps up from 1. The tier is the gatherable's own
// certification tier counted from 1 (Novice = T1, Apprentice = T2,
// Journeyman = T3). Retail's developers and players describe the direction
// and no source gives its size; the client's data has no such input. So the
// size is this server's own, and off is the spawner rows as that data
// states them.
//
//     {
//       "node_level_spawn_bonus": { "enabled": true, "at_metropolis": { "2": 2.0, "3": 2.0 } }
//     }
//
// Fourth knob: dynamic_gathering (world/gathering/dynamic_gathering.h has the
// whole rule and its lifecycle; docs/gathering-wire.md "A band per place by
// tier"). Until 2026-11-15 the key was rare_spawn_spread, a 1 km circle cap;
// that shape is no longer read. A spawner's quota is the whole world's and it places clusters of
// up to 10 within up to 500 m, so wherever its candidates are packed (a cave
// of stones) a few clusters stood dozens of one rare at once: about 50
// Lumadon in the Ursine Caves (2026-11-10). Now the map is cut into places,
// squares of `place_m`, and a place holds between `min` and `max` of one kind,
// the band of the kind's resource tier (`tiers`, the same tier as
// node_level_spawn_bonus) or of its name (`kinds`). A placement never fills a
// place past `max`; a place under `min` is filled first; a harvested node's
// replacement stands in its own place when that place has a free candidate.
// Every row of a kind asks its share of what the bands hold, so a full map
// still shows every rarity. A kind is the spawner's name less a trailing
// _Large, _Medium or _Small. A kind with no band (no tier, none named) is
// left alone. Our rule, not retail's: the client has no reader for where a
// rare goes, and retail's records hold no count per place.
// A band may carry `spread` (issue #1500, user decisions of 2026-11-23): two
// nodes of the kind never stand closer than spread x place_m / sqrt(the band's
// max as configured) x the live `gather_spacing` rate, the distance the band's
// nodes would have if they were spread evenly over the place, `spread` of it:
// no fixed metres, and the same at every node level. Missing or 0 is no
// spacing, a negative one warns and means none, one over 0.83 warns and is
// 0.83 (above it random placement cannot stand the band's nodes,
// gathering_tuning.cpp); the band stays either way. `other_kind_spread` (top level of dynamic_gathering) keeps
// two nodes of DIFFERENT spaced kinds that factor of the larger of their two
// spacings apart; 0 or missing is no such rule, a negative one warns and means
// none, one over 1 warns and is 1 (docs/gathering-wire.md "A spacing per kind").
//
//     {
//       "dynamic_gathering": {
//         "enabled": true,
//         "place_m": 1000,
//         "other_kind_spread": 0.3,
//         "tiers": { "1": { "min": 5, "max": 10 }, "3": { "min": 1, "max": 2, "spread": 0.2 } },
//         "kinds": { "Gem_Lumadon": { "min": 1, "max": 2 } },
//         "vacated_block": { "radius_m": 150, "minutes": 120 }
//       }
//     }
// `vacated_block` (owner decision 2026-11-26): the spot a node of a kind just left blocks a NEW node of that kind within
// max(radius_m, the kind's spacing) for `minutes`, so a harvested node does not reappear a few metres from where it stood
// (world/gathering/dynamic_gathering.h "Vacated spots", docs/gathering-wire.md "Vacated spots"). Absent, or a radius_m or
// minutes of 0, is off: retail's replacement, which only keeps off the harvested stone itself. A negative number warns and
// is off.
#include "world/gathering/node_spawn_zones.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {

struct RarityQualityFloor {
    bool enabled = false;
    std::map<std::uint8_t, std::uint32_t> floors;  // rarity 0..6 -> minimum quality
};

struct RareSpawnQuotaScale {
    bool enabled = false;
    double scale = 1.0;
};

struct NodeLevelSpawnBonus {
    bool enabled = false;
    std::map<std::uint8_t, double> at_metropolis;  // resource tier (2 = T2) -> density multiplier at the highest level

    /// Whether `tier` has a bonus at all: on, and an at_metropolis other than 1 for it.
    bool applies_to(std::uint8_t tier) const;
    /// What a zone's node at each level multiplies the tier's density by: equal steps from 1 at Wilderness to
    /// at_metropolis at the highest level, never below 0, and 1 at every level for a tier the knob does not name.
    std::array<double, kNodeLevelCount> multipliers(std::uint8_t tier) const;
};

struct DynamicGathering {
    struct Band {
        std::size_t min = 0;  // a place under this is filled first
        std::size_t max = 0;  // a place never holds more
        double spread = 0.0;  // the share of an even spread over a place that two nodes of the kind keep apart; 0: no spacing
        bool has_spread = false;  // the band names a `spread` itself (0 included); a named kind's band without one takes its tier's
    };
    bool enabled = false;
    double place_cm = 0.0;                    // the side of a place
    double other_kind_spread = 0.0;           // two spaced kinds' nodes keep this x the larger spacing apart; 0: no such rule
    std::map<std::uint8_t, Band> tiers;       // resource tier (1 = T1) -> how many of one kind a place holds
    std::map<std::string, Band> kinds;        // kind (spawner name less its size) -> its band, in place of its tier's

    /// The vacated spot block (dynamic_gathering.h "Vacated spots"): a node that leaves its stone (harvested and replaced, or retired by a
    /// row's re-roll) keeps a new node of its kind from standing within `radius_cm` for `seconds`. Off (retail's behaviour) when
    /// `vacated_block` is absent or either number is 0. The config names metres and minutes; `load` converts. The live rates
    /// `gather_vacated_radius` and `gather_vacated_time` multiply both.
    struct VacatedBlock {
        double radius_cm = 0.0;
        double seconds = 0.0;
        bool on() const { return radius_cm > 0.0 && seconds > 0.0; }
    };
    VacatedBlock vacated_block;

    /// A spawner's kind: its name less a trailing _Large, _Medium or _Small.
    static std::string kind_of(const std::string& spawner_name);
    /// The band of a spawner of this name and resource tier: its kind's, else its tier's; none when the knob is off.
    const Band* band_for(const std::string& spawner_name, std::uint8_t tier) const;
    /// The spread of that band: a named kind's band that names none (no "spread" key) takes its tier's, so naming a kind to
    /// change its min or max does not drop its spacing; an explicit "spread": 0 is how a kind is exempted. 0 for no band.
    double spread_of(const std::string& spawner_name, std::uint8_t tier) const;

    /// The most a band's `spread` can be (the reason is in gathering_tuning.cpp): the config's is held to it, and so is an operator's.
    static constexpr double kMostSpread = 0.83;

    /// The operator's override of one kind's band (world.design_overrides, catalog `gather_band`, features/live_rates): a field it
    /// names replaces the config's value of that field for the kind, a field it leaves out stays the config's.
    struct BandOverride {
        std::optional<double> min, max, spread;
        bool operator==(const BandOverride&) const = default;
    };

    /// The band a kind is held to NOW, from what config and operator hold: the kind's band (`band_for`) with `over`'s fields in place of
    /// its own, then min and max multiplied by `tier_factor` (the live rate gather_band_t<tier>; 1 = as it is, 0 = the tier holds
    /// none), each rounded to the nearest whole node (halves up), max never under min. `spread` is the override's, else
    /// `spread_of`, held to 0..kMostSpread; the spacing follows from the new max (dynamic_gathering.h). Nothing when the kind has no band.
    std::optional<Band> live_band(const std::string& kind, std::uint8_t tier, const BandOverride* over, double tier_factor) const;
};

// Fifth knob: node_foliage_off_ground (#1465, #1460). A settlement centre's foliage is drawn by the client from the
// node layout's own definitions (features/nodes/data/node_foliage_catalog.h); retail reuses one daffodil definition laid
// for Layout_Flat_D on Layout_River_C, whose landscape differs, so on Miraleth, Halcyon and Vhalgadim 47 of its 49
// daffodils float or are buried. On, every instance more than `tolerance_cm` over or under its town's ground is held
// suppressed (States 11, the state a rare's spot wears), so the client does not draw it. The town's heights are the
// client's own, every 1 m, so the tolerance is their noise alone: of 86 827 distinct instances at levels 0-6
// (2026-11-24), 1 210 lie 1-2 cm off and 519 lie 2-5 cm, as many over as under; past 5 cm the offsets are no longer
// even, so 5 cm is the tightest bound the data has. Past it stand the 141 River_C daffodils and 161 other plants and
// trees on 14 towns (test_node_foliage_ground; docs/gathering-wire.md "Plants off the ground"), which 50 cm kept.
//
//     { "node_foliage_off_ground": { "enabled": true, "tolerance_cm": 5 } }
struct NodeFoliageGroundTolerance {
    bool enabled = false;
    double tolerance_cm = 0.0;
};

// Sixth knob: hunting_mix (world/population_hunting_mix.h; docs/monster-population.md "Hunting mix"). Every
// population point of a species with a huntable variant draws between the ordinary and the huntable class, at
// the share retail's own two-way slots give the pair, where retail's data leaves many such points with one class
// only -- 792 that are only ever Wolf_C, 247 only ever Hunting_Wolf_C. Server policy, not retail: off is the
// population files as they are. Read at the population load.
//
//     { "hunting_mix": { "enabled": true } }
struct HuntingMix {
    bool enabled = false;
};

class GatheringTuning {
public:
    RarityQualityFloor rarity_quality_floor;
    RareSpawnQuotaScale rare_spawn_quota_scale;
    NodeLevelSpawnBonus node_level_spawn_bonus;
    DynamicGathering dynamic_gathering;
    NodeFoliageGroundTolerance node_foliage_off_ground;
    HuntingMix hunting_mix;

    /// A missing file is retail, silently -- an undeployed tuning file is
    /// the expected, ordinary case, not an error worth a log line. A file
    /// that exists but fails to parse is also retail (every knob at its off
    /// default), but warns once: unlike a missing file, that means an
    /// operator's own edit did not do what they thought.
    static GatheringTuning load(const std::filesystem::path& path);

    bool is_retail() const {
        return !rarity_quality_floor.enabled && !rare_spawn_quota_scale.enabled && !node_level_spawn_bonus.enabled &&
               !dynamic_gathering.enabled && !node_foliage_off_ground.enabled && !hunting_mix.enabled;
    }

    /// Raises `quality` to the floor for `gatherable_actor_rarity` (0-6) when
    /// the knob is on and a floor is defined for that rarity; a no-op
    /// otherwise, including any rarity no floor was ever given for. Gatherable
    /// actors only -- see gathering.h's GatheringRollContext::
    /// gatherable_actor_rarity; a foliage harvest has no rarity of its own to
    /// pass here (docs/gathering-wire.md "Rarity").
    ///
    /// `planted`: the harvest of a freehold's planted plant. Its floor applies
    /// although `rarity_quality_floor.enabled` stays false -- the user's
    /// decision of 2026-10-15, that a planted plant's harvest is never below
    /// the floor of the rarity it was planted with (docs/freeholds.md "Planting",
    /// "Rarity"). Only the switch is skipped: the table is the same one, on the
    /// same scale (EItemRarity 0 Common to 6 Artifact,
    /// client type layout, which is
    /// what ItemDefinitionCatalog::rarity clamps to, item_definition_catalog.cpp:
    /// 205-223, and the keys "0" to "6" of config/gathering-tuning.json), and
    /// with no floor loaded (the file missing, or no entry for that rarity) it is
    /// a no-op as before. A world gatherable passes false and the switch governs
    /// it exactly as it always did.
    void raise_quality(std::uint32_t& quality, std::uint8_t gatherable_actor_rarity, bool planted = false) const;
};

}  // namespace aoc::world
