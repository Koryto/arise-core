#pragma once
// What one impact of an ability lands on one enemy it reached: the blow its
// own hit key deals, and each extra key the same notify fires at that enemy
// (`AdditionalHitKeys`, abilities/notify_hits.h) -- Rogue_Thump's daze beside
// its hit, Hoarfrost's spawn hit confirmed with no stat mod.
//
// The one builder the three places that turn an impact into landings share
// (net/game_server/game_server_combat.inl): `strike_volume`'s sweep frozen at
// the cast, `sweep_tick`'s sweep re-aimed each tick, and `queue_landings` for
// an ability aimed at one target. Three hand-built copies of it had already
// drifted apart (review of MR !39); what still legitimately differs between
// them is an argument here, not a copy: which projectile the blow is priced
// for, and whether a held ability's charge scales it.
#include "abilities/scaled_inputs.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace aoc::abilities {

/// One landing to make: the key it is for, the projectile it rides (0 for
/// none), its damage, whether it lands moving nothing (confirmed for its
/// effects alone), and, for an extra key, the hit record it fires.
struct ImpactLanding {
    int key = 0;
    int projectile = 0;
    int32_t damage = 0;
    bool bare = false;
    uint64_t extra_hit = 0;
    // What `damage` was made of, when the caller could read it back
    // (`GameServer::landings_on`); the landing carries it to the combat log.
    std::optional<ScaledInputs> inputs;
};

/// An extra key of the notify, as the enemy it reached sees it.
struct ImpactExtra {
    int key = 0;
    bool damages = false;       // the damage export reads a blow under this key
    uint64_t record_id = 0;
};

/// What the builder asks of the ability's records.
struct ImpactReads {
    /// Whether this key's own record rules the enemy out (Self only, or nobody).
    std::function<bool(int key)> excludes_enemy;
    /// The blow under a key for this enemy, 0 when there is none.
    std::function<int32_t(int key, int projectile)> damage;
    /// Asked right after each `damage` read, with the number it returned: what
    /// that number was made of, if the caller can say. Optional.
    std::function<std::optional<ScaledInputs>(int32_t damage)> inputs_of;
    /// Whether a key with no blow still lands, for its effects (`lands_without_damage`).
    std::function<bool(int key, int projectile)> lands_bare;
    /// A held ability queued at full charge: the damage record's own
    /// (min, max), which the release later scales down. Nothing where the
    /// charge does not scale this landing.
    std::optional<std::pair<double, double>> full_charge;
    // Reviewed native damage is priced at impact. A zero legacy estimate
    // must not discard its authored Health hit or turn it into a bare hit.
    std::function<bool(int key, int projectile, uint64_t extra_hit)> damage_at_landing;
};

/// The landings of `impact_key` (priced for `projectile`) and of `extras`,
/// in that order.
std::vector<ImpactLanding> impact_landings(int impact_key, int projectile,
                                           const std::vector<ImpactExtra>& extras, const ImpactReads& reads);

}  // namespace aoc::abilities
