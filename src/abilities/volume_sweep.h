#pragma once
// Whether a caster's position and facing catch an actor, and which ones --
// the one containment check `strike_volume`'s once-at-cast sweep and
// `sweep_tick`'s per-tick re-aim both use (game_server_combat.inl), so the
// two agree on what "inside the box" means instead of growing their own
// copies of it. `inside_any_shape` is that check for one point, which the
// instant areas' player and creature walks ask too
// (abilities/area_recipients.h, `GameServer::allies_in_area`); `caught_by` is
// its loop over a sweep's bodies. `caught_by`'s body is in volume_sweep.cpp
// (this header reaches game_server.h); `inside_any_shape` is inline here,
// because `area_contains_player` is in aoc_abilities, which links without
// volume_sweep.cpp.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "targeting_catalog.h"
#include "timing_catalog.h"

namespace aoc::abilities {

class AbilityHitCatalog;

// Where the check is measured from: the caster's (or the click's) position
// and facing, in world axes and degrees.
struct SweepPose {
    double x = 0;
    double y = 0;
    double yaw_deg = 0;
    double floor = 0;   // the height of the ground the origin stands on (`AbilityReach::reaches_floor`)
};

// One body the sweep can catch: an NPC's actor id, its position and the
// slack its own radius adds -- `strike_volume`'s `body`.
struct SweptBody {
    uint64_t id = 0;
    double x = 0;
    double y = 0;
    double slack = 0;
    double floor = 0;   // the height of the ground it stands on
};

/// Whether the point (`dx`, `dy`) -- a body measured from the caster, or from
/// the click, in world axes -- stands in any of `shapes`, the caster facing
/// `yaw_deg`: `AbilityReach::contains` over the set. The one any-of that
/// `caught_by` (a sweep's bodies), `area_contains_player` (the players of an
/// instant area) and `GameServer::allies_in_area` (its creatures) share, each
/// handing in what its own copy of the loop differed in: the body's `slack`
/// (its radius; none for a player), the `scale` of the reach
/// (`tuning.melee_reach_scale` for a sweep, 1.0 for an area) and whether the
/// facing counts (`tuning.melee_requires_facing` for a sweep, always for an
/// area). `floor_dz` is the body's floor less the origin's; a body beyond the shape's
/// own height is not in it (`AbilityReach::reaches_floor`). An empty set holds
/// nothing.
inline bool inside_any_shape(const std::vector<AbilityReach>& shapes, double dx, double dy, double yaw_deg,
                             double slack, double scale, bool use_facing, double floor_dz = 0.0) {
    return std::any_of(shapes.begin(), shapes.end(), [&](const AbilityReach& shape) {
        return shape.contains(dx, dy, yaw_deg, slack, scale, use_facing, false, floor_dz);
    });
}

/// The ids of every body inside any of `shapes`, measured from `pose`.
/// `scale` and `use_facing` are `tuning.melee_reach_scale` and
/// `tuning.melee_requires_facing`, read the same way `strike_volume` always
/// has.
std::vector<uint64_t> caught_by(const std::vector<AbilityReach>& shapes, const SweepPose& pose,
                                const std::vector<SweptBody>& bodies, double scale, bool use_facing);

/// Pre-load sweep flags from an explicit design/ability-targeting.json path.
void load_sweep_rules(const std::filesystem::path& path);

/// Whether `ability_name` is a Bard dance that strikes every enemy in its own
/// area around the dancer rather than the selection (driven by
/// `sweeps_around_dancer` in `design/ability-targeting.json`).
bool sweeps_around_the_dancer(std::string_view ability_name);

/// Whether `ability_name` strikes every enemy in its own area around the caster
/// even though its row carries a reach of its own (driven by
/// `sweeps_around_caster` in `design/ability-targeting.json`).
bool sweeps_around_the_caster(std::string_view ability_name);

/// `strike_volume`'s own-reach gate (P83, docs/fix-patterns.md): whether a
/// use is left to `strike_active_target`, the selection alone, instead of
/// sweeping its volume. `own` is the ability's own row
/// (`TargetingCatalog::reach_of`); `gathers_unaimed` is true when nothing is
/// selected and the ability gathers its own targets and fires at them.
inline bool left_to_selection(const AbilityReach* own, bool gathers_unaimed, std::string_view ability_name) {
    return own && !own->melee() && !gathers_unaimed && !sweeps_around_the_caster(ability_name);
}

/// `left_to_selection`'s `gathers_unaimed`: the montage fires, the ability
/// gathers its own targets (`TargetingCatalog::gathers`), and no enemy is
/// selected. `enemy_selected` is a selection the caster may harm
/// (`GameServer::selects_enemy`), not any selection.
inline bool gathers_unaimed(bool fires, bool gathers, bool enemy_selected) {
    return fires && gathers && !enemy_selected;
}

/// Whether `ability_name` re-aims its box from the caster's current position
/// and facing on every tick of a repeating hit window (driven by
/// `reaims_each_tick` in `design/ability-targeting.json`).
bool reaims_each_tick(std::string_view ability_name);

/// The interval tick `shot` expects since the one before it *in its own
/// window*: the previous impact carrying the same key, not the previous
/// impact of any key. Prismatic Beam's two windows are merged into one list
/// -- key 11 from 0.5 s, key 1 from 0.51 s -- so "the one before" alternated
/// 10 ms and 290 ms. Nothing for the first tick of a window.
std::optional<double> window_interval(const std::vector<AbilityEvent>& impacts, size_t shot);

/// Indices of `distances`, nearest first. `cap <= 0` is no cap: every
/// candidate is kept, still nearest first so a later cap and an uncapped
/// sweep agree on who is closest. A positive cap keeps that many.
inline std::vector<size_t> nearest_within_cap(const std::vector<double>& distances, int cap) {
    std::vector<size_t> order(distances.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return distances[a] < distances[b];
    });
    if (cap > 0 && static_cast<size_t>(cap) < order.size()) order.resize(static_cast<size_t>(cap));
    return order;
}

/// How many bodies one firing of a hit may strike, out of its record's two
/// caps: `max_targets` (`MaxTargetsPerHit`) and `max_global`
/// (`MaxHitsGlobally`), each an expression and empty where the record's flag
/// is off (`HitCaps`, effect_record_catalog.h). The one reader
/// `strike_volume`, `strike_active_target` and `land_sweep` share.
/// `evaluate` reads an expression's number (`EffectEngine::number_of`, for a
/// body the sweep holds). 0 is no cap, as `nearest_within_cap` reads it:
///  - an empty expression is none;
///  - a read that fails is one target for an enemy record, so a hit whose
///    count cannot be read does not flood, and none for the rest, so a hymn
///    whose expression needs the caster is not cut to one;
///  - a value is rounded, and a value below one is none;
///  - of two caps the smaller binds, and a cap that is none leaves the other.
inline int hit_target_cap(const std::string& max_targets, const std::string& max_global, bool enemy_record,
                          const std::function<std::optional<double>(const std::string&)>& evaluate) {
    const auto read = [&](const std::string& expression) {
        if (expression.empty()) return 0;
        const auto value = evaluate(expression);
        if (!value) return enemy_record ? 1 : 0;
        return std::max(0, static_cast<int>(std::lround(*value)));
    };
    const int targets = read(max_targets);
    const int global = read(max_global);
    if (targets == 0) return global;
    if (global == 0) return targets;
    return std::min(targets, global);
}

/// A centred sphere is measured around the actor the key already struck.
/// A box or a cone with an offset is the caster's frame, the way
/// `strike_volume` reads a sweep. An empty list is not around the target.
inline bool centred_on_target(const std::vector<AbilityReach>& shapes) {
    if (shapes.empty()) return false;
    for (const auto& shape : shapes)
        if (!shape.centred_sphere()) return false;
    return true;
}

/// Whether every hit notify on a montage step targets `Default_Melee_LockedTargetRange`,
/// meaning that step is single-target locked onto the selected enemy rather than sweeping
/// the ability's AoE volume (`design/ability-gates.json`, `design/ability-hits.json`).
bool step_targets_locked_melee(uint64_t ability_id, const std::vector<AbilityEvent>& hits,
                               const AbilityHitCatalog& catalog);

/// Whether an ability mixes locked-melee single-target steps and non-locked (AoE) steps
/// across its montage list (e.g. Rogue Lacerate, Kick, Flurry, Thrash, Doublestrike).
bool mixes_locked_melee_and_area(uint64_t ability_id, const AbilityTiming& record,
                                 const AbilityHitCatalog& catalog);

}
