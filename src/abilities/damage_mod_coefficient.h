#pragma once
// One reader of a coefficient -- `DamageMod`'s by default, or `HealingMod`'s
// when the caller passes its formula id and its own names for the formula
// and its Base-equivalent term -- shared by a creature's swing
// (`NpcAttackCatalog::coefficient_of`), a player's damage landing
// (`EffectEngine::damage_coefficient`) and a player's heal landing
// (`EffectEngine::heal_coefficient`), so the same magnitude reads the same
// number everywhere it lands. Used to be one `DamageMod` reading written
// twice, disagreeing on `Base` (docs/abilities.md, "A hit whose number
// depends on the moment"; docs/open-defects.md, "Settled: one reader of
// DamageMod") -- and then `heal_coefficient` was a second copy of this file
// with `HealingMod`'s formula id hand-substituted in, which drifted: it
// lacked the `bindings.size() != magnitude.terms.size()` refusal below, so a
// heal whose export lost a term id would have read as a coefficient instead
// of refusing, the way a damage magnitude in the same shape already does
// (found in review, 2026-09-25; changes no reading of the current
// design/effect-records.json export -- 58 of its 107 heal magnitudes carry a
// `terms` array, and none has a zero id in it).
//
// `DamageMod` is `GlobalMod * (Base * Damage + BaseAdd) * DamageMult * ...`
// (design/stat-equations.json, equation 0x5429e4ba694c0001); `HealingMod` is
// the same shape under `BV`/`BVAdd` in place of `Base`/`BaseAdd`
// (design/stat-equations.json:952-953) -- `EffectMagnitude::kBaseTerm` is
// the one term id both equations bind, under their own name
// (effect_record_catalog.h). A magnitude that binds no Base/BV leaves it at
// one, as `Status_BurningStatTick_DealDmg`'s own term says: "rn base value
// defaults to 1 since its not fully adopted yet". So a magnitude's
// coefficient is what it comes to with its formula standing at one --
// checked linear in it, by evaluating at one and at two and requiring the
// second to double the first -- times the Base/BV it binds, or one when it
// binds none: `Fighter_Leapstrike_Damage` is the formula alone with Base
// 2.25, and `PitchfireRaider_PitchfireCleave_Damage` is `1.1 *` the formula
// with Base 1.0, which is 1.1.
//
// A magnitude may bind other terms of its own -- ones its `value` or another
// of its bindings asks for by id (`asked` below) -- and those read through
// `GetTerm` as they always have. Anything bound that neither the magnitude
// nor another of its bindings asks for is an input to the formula this does
// not model, and refuses the whole magnitude: `Hippo_Charge_Damage` is
// `3.0 *` the formula with a penetration of 0.2 bound in, and reading its
// Base -- there is none -- or that one term as the number would have made a
// charge that hits for three a charge that hits for a fifth.
//
// Every evaluation shares the one context the caller hands in, so a
// creature's own questions -- `GetNpcEliteRank`/`GetNPCEliteRank`,
// `RandDoubleRange` -- and a player's -- `GetInstigator()`,
// `GetEffectCount`, its sheet -- are answered exactly as that side already
// answers them. The formula itself and a magnitude's own bound terms are the
// two things this reads instead of asking the context.
#include "abilities/effect_record_catalog.h"
#include "stats/stat_expression.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

/// What reading `magnitude`'s coefficient came to, or why not: for the
/// caller's own log, since a creature and a player log a refusal
/// differently (one does not, today; the other logs at debug).
struct DamageModCoefficient {
    std::optional<double> value;   // the value with DamageMod at one, times the Base it binds (1 when none)
    std::string refused;           // why there is no value; empty when it read
    /// The share of the target's mitigation the blow gets through, the Pen term it binds (`kPenetrationTerm`), read
    /// when the caller asks (`reads_penetration`); none when it binds none.
    std::optional<double> penetration;
};

/// `DamageMod`'s Pen input, `CalculateDamagePenetration`'s share (design/effect-records.json term 0x5429e42b89b9001a):
/// 15 magnitudes bind it, `Beetle_HornAttack_Damage` (the Scarab Hatchling's Horn Attack, 0.9) and
/// `Hippo_Charge_Damage` (0.2) among them.
inline constexpr uint64_t kPenetrationTerm = 0x5429e42b89b9001aULL;

/// `magnitude`'s coefficient, evaluated against `context`. `formula_id` is
/// `DamageMod`'s by default; `EffectEngine::heal_coefficient` passes
/// `kHealingModFormulaId`, `"HealingMod"` and `"BV"` for `HealingMod`'s own
/// reading, everything else identical.
// Opt in only when the caller supplied every hit-event input this magnitude
// reads. Static catalog callers leave it false. Flare reads just the eligible
// target count; reaction heals may also read the actual event's stat mods.
//
// `reads_penetration` (M4b, MOBS.md 9): a bound Pen term (`kPenetrationTerm`) is
// read into `penetration` -- a share in (0, 1] -- instead of refusing the
// magnitude. A creature's reader asks it (`NpcAttackCatalog::evaluate_coefficient`):
// the Scarab Hatchling's two swings land `Beetle_HornAttack_Damage`, 0.85 of the
// formula with Base 2 and Pen 0.9, and it stood still while players hit it. A
// player's landing does not (EffectEngine): a player's own penetration is its
// sheet's, read by `DamageMath::scaled_damage`.
DamageModCoefficient damage_mod_coefficient(const EffectMagnitude& magnitude,
                                            aoc::stats::ExpressionContext& context,
                                            uint64_t formula_id = EffectMagnitude::kDamageModFormulaId,
                                            std::string_view formula_name = "DamageMod",
                                            std::string_view base_name = "Base",
                                            bool have_hit_context = false,
                                            bool reads_penetration = false);
}
