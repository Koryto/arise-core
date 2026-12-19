#pragma once
// The combat jsonl's events, built from plain facts (net/combat_log.h writes
// them). GameServer knows the world; it hands what it knows to these builders
// and emits the result, so the shape of a `cast`, `hit`, `miss`, `refuse`,
// `points` or `effect_*` line lives in one place with a test of its own.
#include "abilities/effect_record_catalog.h"
#include "net/ability_trace.h"
#include "net/combat_log.h"
#include "net/event_log.h"

#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// An `[Event]` as the combat jsonl says it: an effect on/off is
/// `effect_apply`/`effect_expire` on the bearer (`target`) put there by `from`
/// (`actor`); everything else that happens to an actor is an `effect_recv` of
/// that kind. A `cast` event yields a line with no `ev`, which is not written:
/// casts are written where the use is confirmed (`cast_event`).
CombatEvent effect_event(const ActorEvent& event);

/// A use the server accepted.
struct CastFacts {
    long long use = 0;                           // the client's instance number of the use
    std::string client_key, actor, weapon;       // who, and their weapon skill line
    std::string ability;                         // the ability's label
    std::optional<int> combo_step;               // the montage index the press plays
    std::optional<int> chain_press;              // a weapon combo: the press the step stands at
    std::optional<int> expect_finisher_press;    // ... and where the data ends the plain combo
    std::optional<int> expect_extended_press;    // ... and the extended one
    std::string cost;                            // "114 Mana", empty when free
};
CombatEvent cast_event(const CastFacts& cast);

/// A use the server refused.
struct RefuseFacts {
    std::optional<long long> use;
    std::string client_key, who, weapon, ability;
    std::string reason;                          // the refusal in words
    std::string detail;                          // the refusal's own words: "71.2s, 0 of 1 charges"
};
CombatEvent refuse_event(const RefuseFacts& refuse);

/// A use that landed nothing, and why.
CombatEvent miss_event(const std::string& client_key, std::optional<long long> use, const std::string& ability,
                       const std::string& target, const std::string& why);

/// A `!skill` purchase or refund of one skill.
CombatEvent points_event(const std::string& client_key, const std::string& name, const std::string& skill,
                         bool bought);
/// Whether a `!skill` reply is a refusal a judge should see: no points, an
/// unknown skill, a rival pick.
bool is_points_refusal(const std::string& reply);
CombatEvent points_refusal_event(const std::string& client_key, const std::string& name, const std::string& reply);

/// One landing of a cast.
struct HitFacts {
    const HitTrace& trace;
    std::string client_key;                       // the caster, who the trace's use number belongs to
    std::string ability;                          // the ability's label; empty when the ability is unknown
    std::optional<int> combo_step;                // a weapon combo's montage index
    const abilities::EffectHit* record = nullptr; // the hit record, when there is one
    /// The target's effects afterwards. Empty means unknown (it died), so
    /// nothing is called missing.
    const std::vector<std::string>& after;
    std::optional<DamageInputs> inputs;           // what the number was made of, when known
};
CombatEvent hit_event(const HitFacts& hit);

}  // namespace aoc::net
