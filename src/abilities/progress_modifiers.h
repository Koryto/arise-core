#pragma once
// Which of an ability's own hits strike its caster's running cast, rather
// than anything in the world (abilities/cast_progress.h).
//
// `Cleric_DivineInfusion` has no montage at all -- it is in none of
// ability-timing, ability-gates, montage-paths or cast-sections -- and its
// key 1, `Cleric_DivineInfusion` (Self, `Default_Self`), applies nothing,
// moves no stat and fires nothing: its whole work is its
// `ProgressModifierIds` (`Generic_CompleteCast`). Its key 2 is the Cleric's
// shared `Cleric_DivinePower_Gen_Damage`, which is no part of the press.
// Retail lands exactly the one hit, on the Cleric, with no stat mod, in the
// same packet that tells the client its Judgment was disrupted
// ("Divine_infusion+Judgement_50%_divine_power.pcap", packet 337).
//
// `Mage_Blink_Accelerative` is the other one: key 2 (3 for Frostbolt and
// Lightning Strike, 1 for Fireball) of the four casts that carry it, each
// with a montage of its own, so the hit is the cast's own and what it strikes
// is the cast it belongs to (`plan_cast_modifiers`, below).
#include "abilities/ability_hit_catalog.h"
#include "abilities/cast_progress.h"
#include "abilities/effect_record_catalog.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::abilities {

/// The hit records an ability's keys name that carry a progress modifier and
/// land on the caster (`ApplicableTargets` has Self), in key order.
/// `Mage_Blink_Accelerative` is the other one in the game: a key of Arcane
/// Volley, Fireball, Frostbolt and Lightning Strike (the records, not a list
/// here, say which), which have montages of their own -- a cast completing
/// itself while Accelerative stands (`plan_cast_modifiers`).
std::vector<const EffectHit*> cast_modifying_hits(uint64_t ability, const AbilityHitCatalog& hits,
                                                 const EffectRecordCatalog& records);

/// What a set of progress modifiers adds up to for one cast.
struct ProgressStrike {
    double seconds = 0;                    // DisruptionSeconds, summed over the modifiers that applied
    int struck = 0;                        // how many modifiers applied
    std::vector<const EffectHit*> hits;    // the hits (in order) with at least one modifier that applied
};

/// Which of `modifying`'s modifiers apply. A hit applies only behind its own
/// application requirement (`EffectHit::requirement`, empty for both records
/// that carry a modifier), and each of its modifiers behind its own
/// `DisruptionTrigger`. `passes(expression, what)` answers whether an
/// expression holds and `number(expression, what)` its value or nothing when
/// it cannot be read -- the server hands them the effect engine's
/// (`EffectEngine::passes`, `number_of`), a test a fake.
template <class Passes, class Number>
ProgressStrike evaluate_progress_modifiers(const std::vector<const EffectHit*>& modifying, Passes&& passes,
                                           Number&& number) {
    ProgressStrike out;
    for (const auto* hit : modifying) {
        if (!hit->requirement.empty() && !passes(hit->requirement, "the requirement of " + hit->name)) continue;
        bool applied = false;
        for (const auto& modifier : hit->progress_modifiers) {
            const auto what = modifier.record + " of " + hit->name;
            if (!passes(modifier.trigger, "the trigger of " + what)) continue;
            const auto moved = number(modifier.seconds, "the seconds of " + what);
            if (!moved) continue;
            out.seconds += *moved;
            ++out.struck;
            applied = true;
        }
        if (applied) out.hits.push_back(hit);
    }
    return out;
}

/// The hits a struck hit fires back on its caster that take an effect off:
/// its recursive links over `Default_Self` into a Self-only hit with a
/// `removes`. `Mage_Blink_Accelerative` recurses into
/// `Mage_Blink_Accelerative_Expire` (`removes` Accelerative, `max_removed` 1)
/// -- how the buff is spent by the cast it makes instant.
std::vector<const EffectHit*> consuming_hits(const EffectHit& struck, const EffectRecordCatalog& records);

/// What a montage-bearing cast's own progress modifiers do to the cast they
/// belong to.
struct CastModifierPlan {
    int struck = 0;                          // 0: nothing applies and nothing is consumed
    double seconds = 0;
    bool completes = false;                  // the bar has nothing left (`completes_cast`)
    std::vector<const EffectHit*> consume;   // each once, in order, whatever the modifiers struck
};

/// Whether the cast running now (`cast`, nothing when none is) is completed
/// by the Self hits `modifying` the use itself carries (`cast_modifying_hits`),
/// and which hits then spend what the modifier asked for. No cast running,
/// or no modifier applying (`Accelerative` absent, expired or already spent),
/// leaves the cast as it was and spends nothing.
template <class Passes, class Number>
CastModifierPlan plan_cast_modifiers(const std::vector<const EffectHit*>& modifying,
                                     const std::optional<CastProgress>& cast, const EffectRecordCatalog& records,
                                     Passes&& passes, Number&& number) {
    CastModifierPlan plan;
    if (!cast) return plan;
    const auto strike = evaluate_progress_modifiers(modifying, passes, number);
    if (!strike.struck) return plan;
    plan.struck = strike.struck;
    plan.seconds = strike.seconds;
    plan.completes = completes_cast(cast->remaining(), strike.seconds);
    std::set<uint64_t> seen;
    for (const auto* hit : strike.hits)
        for (const auto* spent : consuming_hits(*hit, records))
            if (seen.insert(spent->id).second) plan.consume.push_back(spent);
    return plan;
}

}  // namespace aoc::abilities
