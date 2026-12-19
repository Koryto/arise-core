#pragma once
// Guards player-owned lingering zones whose `expire_if` predicate depends on an
// effect applied by the same ability's queued init hit.
//
// In `GameServer::combat_loop`, `tick_lingering_zones()` runs in
// `TickPart::Abilities` before `drain_pending_hits()` runs in
// `TickPart::Players`. An ability like `Tank_Aegis` schedules both the zone's
// `visible_at` and its self-buff hit (`Tank_Aegis_Init` -> `Tank_Aegis_SelfBuff`)
// at the exact same montage notify (0.2638 s). On the first tick at or after
// that timestamp, evaluating `expire_if` before `drain_pending_hits()` sees
// zero `Tank_Aegis_SelfBuff` stacks and consumes the zone before
// `show_lingering_zones()` can ever open the dome actor.

#include <cstdint>
#include <span>
#include <string_view>

namespace aoc::combat {

/// Policy object deciding whether a player-owned lingering zone must defer its
/// `expire_if` evaluation and initial actor open until its ability's queued
/// self-landing hit has drained.
class ZoneExpiryGate {
public:
    /// Decoupled view of a queued hit entry so the policy can be unit-tested
    /// without instantiating `ClientState`.
    struct PendingHitRef {
        uint64_t ability_id = 0;
        bool on_self = false;
    };

    /// Returns true when the zone carries an `expire_if` predicate and the
    /// caster still holds an undelivered self hit for `zone_ability_id`.
    static bool awaiting_init_hit(std::string_view expire_if,
                                  uint64_t zone_ability_id,
                                  std::span<const PendingHitRef> pending_hits);

    /// Container-generic overload accepting any range whose elements expose
    /// `.ability_id` and `.on_self` (for example `ClientState::pending_hits`).
    template <typename PendingHits>
    static bool awaiting_init_hit(std::string_view expire_if,
                                  uint64_t zone_ability_id,
                                  const PendingHits& pending_hits) {
        if (expire_if.empty() || zone_ability_id == 0) return false;
        for (const auto& hit : pending_hits) {
            if (hit.ability_id == zone_ability_id && hit.on_self) return true;
        }
        return false;
    }
};

}  // namespace aoc::combat
