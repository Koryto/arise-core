#include "features/combat/data/native_damage_context.h"
#include "features/combat/data/native_damage_school.h"

#include "abilities/effect_record_catalog.h"
#include "abilities/npc_damage.h"
#include "features/pvp/data/corruption_rules.h"
#include "protocol/emit/hit_confirmation_codec.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::combat {

NativeDamageContext::NativeDamageContext(world::EffectTargetView target, const stats::StatDesignData& design,
        std::chrono::steady_clock::time_point now, const world::EffectUse& use,
        const world::ReactionEvent& hit, const stats::INamedRecords* names,
        const world::RelationshipCatalog* relationships,
        const std::vector<std::pair<uint64_t, double>>* bindings, DamageContextMode mode,
        float hit_damage_multiplier, const world::ReactionEvent* causal_hit, float hit_critical_damage,
        float hit_penetration)
    : world::EffectContext(target, &design, now, &use, nullptr, names, causal_hit ? causal_hit : &hit,
          relationships, bindings),
      design_(design), target_(std::move(target)), use_(use), hit_(hit), relationships_(relationships),
      bindings_(bindings), mode_(mode), hit_damage_multiplier_(hit_damage_multiplier),
      hit_critical_damage_(hit_critical_damage), hit_penetration_(hit_penetration) {
    if (causal_hit) set_native_hit_in_progress(&hit);
    // Native tag resolver 146174C60 requires a known physical/magical family;
    // missing tags do not establish a damage school.
    if (mode == DamageContextMode::ItemAware) {
        if (!use.caster_item_tags)
            throw stats::ExpressionError("Weapon damage: unread item GameplayTags");
        const auto school = item_damage_school(hit.tags, use.caster_item_tags,
            caster("PhysicalPower"), caster("MagicalPower"));
        if (!school) throw stats::ExpressionError("Item damage: unknown item or damage school");
        power_school_ = school->school.power == abilities::NpcSchool::Physical ? "Physical" : "Magical";
        defence_school_ = school->school.defence == abilities::NpcSchool::Physical ? "Physical" : "Magical";
        aspect_ = school->aspect;
        return;
    }
    if (mode == DamageContextMode::Tagged) {
        const bool swap = abilities::has_tag(hit.tags, "ability.SwapStatScaling");
        const auto school = abilities::npc_hit_school(hit.tags,
            swap ? caster("PhysicalPower") : 0, swap ? caster("MagicalPower") : 0);
        if (!school.tagged) throw stats::ExpressionError("Tagged damage: missing damage school");
        power_school_ = school.power == abilities::NpcSchool::Physical ? "Physical" : "Magical";
        defence_school_ = school.defence == abilities::NpcSchool::Physical ? "Physical" : "Magical";
        // CalculateDamage and the source multipliers use the scaling
        // school; mitigation uses the tagged recipient school (146178C5C).
        // The aspect remains the hit's element even when scaling swaps.
        for (const auto* aspect : {"Slash", "Bleed", "Bludgeon", "Pierce"})
            if (abilities::has_tag(hit.tags, "Element.Physical." + std::string(aspect))) {
                if (!aspect_.empty()) throw stats::ExpressionError("Native damage: ambiguous damage aspect");
                aspect_ = aspect;
            }
    } else if (!abilities::has_tag(hit.tags, "Element.Magical")
        || abilities::has_tag(hit.tags, "Element.Physical")
        || abilities::has_tag(hit.tags, "ability.SwapStatScaling")
        || abilities::has_tag(hit.tags, "ability.PhysicalScalingOverride"))
        throw stats::ExpressionError("Native damage: unreviewed damage school");
    for (const auto* aspect : {"Arcane", "Fire", "Ice", "Lightning", "Necrotic", "Radiant", "Spirit"})
        if (abilities::has_tag(hit.tags, "Element.Magical." + std::string(aspect))) {
            if (!aspect_.empty()) throw stats::ExpressionError("Native damage: ambiguous damage aspect");
            aspect_ = aspect;
        }
}

float NativeDamageContext::caster(std::string_view name) const {
    const auto* definition = design_.definition_named(name);
    const auto value = definition && use_.caster_stat ? use_.caster_stat(definition->id) : std::nullopt;
    if (!value || !std::isfinite(*value))
        throw stats::ExpressionError("Native damage: missing caster " + std::string(name));
    return *value;
}

float NativeDamageContext::recipient(std::string_view name) const {
    if (!design_.definition_named(name))
        throw stats::ExpressionError("Native damage: missing target definition " + std::string(name));
    const float value = target_.stat_of(std::string(name));
    if (!std::isfinite(value)) throw stats::ExpressionError("Native damage: invalid target " + std::string(name));
    return value;
}

float NativeDamageContext::native(std::string_view function) const {
    // Installed DefaultCombat.ini Stats.DamageProfile maps these exact
    // stat names; AspectedDamageStats maps the selected element's four
    // similarly named stats. Native functions read/fold float32 values
    // before returning them to the double expression bridge.
    const auto own_aspect = [&](const char* suffix, float absent) {
        return aspect_.empty() ? absent : caster(aspect_ + suffix);
    };
    const auto target_aspect = [&](const char* suffix, float absent) {
        return aspect_.empty() ? absent : recipient(aspect_ + suffix);
    };
    if (function == "CalculateDamage") // 146178250, addss at 146178484.
        return caster(power_school_ + "Power") + own_aspect("Damage", 0);
    if (function == "CalculateDamageMultiplier") { // 146178DE0..146179017.
        float value = caster("DamageMult") * caster("PowerMult");
        value *= caster(power_school_ + "PowerMult");
        return value * own_aspect("DamageMult", 1);
    }
    if (function == "CalculateDamageAdditiveMultiplier") { // 1461784B0..1461786DF.
        float value = caster("PowerAddMult") + 1.0f;
        value += caster("DamageAddMult");
        value += caster(power_school_ + "PowerAddMult");
        return value + own_aspect("DamageAddMult", 0);
    }
    const auto flags = hit_.hit_flags.value_or(0);
    if (function == "CalculateDamageCritical") // 146178700..14617887B.
        return flags & protocol::emit::kHitCrit ? caster(power_school_ + "CriticalPower") : 1;
    if (function == "CalculateDamageMitigation") { // 146178B10..146178DD5.
        const float critical = flags & protocol::emit::kHitCrit ? recipient(defence_school_ + "CriticalMitigation") : 1;
        float remaining = critical * recipient(defence_school_ + "Mitigation");
        remaining *= target_aspect("Mitigation", 1);
        // Native flags & 0x44 == 4: passive block only; active Guard has
        // its own route. Keep actual zero shares rather than defaulting 1.
        remaining *= (flags & (protocol::emit::kHitBlock | protocol::emit::kHitActiveBlock))
            == protocol::emit::kHitBlock ? recipient(defence_school_ + "BlockMitigation") : 1;
        return 1.0f - remaining;
    }
    if (function == "CalculateDamagePenetration") // 146179030..14617917E.
        return 1.0f - caster(power_school_ + "Penetration");
    if (function == "CalculateDamageDampening") { // 146178890..146178AFC.
        const float corruption = caster("Corruption_Tier");
        if (!(corruption > 0)) return 1;
        if (recipient("CharacterType") < 0) return 1;
        if (!relationships_ || !target_.alignments)
            throw stats::ExpressionError("Native damage: unknown corruption target alignments");
        const auto aligned = [&](const char* name) {
            const auto* record = relationships_->alignment(name);
            if (!record) throw stats::ExpressionError("Native damage: missing corruption alignment");
            return std::find(target_.alignments->begin(), target_.alignments->end(), record->id)
                != target_.alignments->end();
        };
        // Every class's damage on a NonCombatant is dampened by the same
        // function (features/pvp/data/corruption_rules.h), which reads the design's CorruptionTier->Dampening curve. Their
        // amount is priced here, so it is dampened here; every other amount is dampened where it is priced
        // (features/pvp/net/corruption_dampening.h), never again by what lands it.
        const bool non_combatant = aligned("NonCombatant") && !aligned("Combatant") && !aligned("Corrupted");
        const auto multiplier = pvp::corruption_rules::damage_multiplier(design_, static_cast<int>(corruption), non_combatant);
        if (!multiplier) throw stats::ExpressionError("Native damage: missing corruption dampening curve");
        return *multiplier;
    }
    throw stats::ExpressionError("Native damage: unknown native formula call");
}

float NativeDamageContext::call(std::string_view function, const std::vector<stats::Argument>& arguments) {
    if ((function == "EvalE" || function == "EvalFormula" || function == "EvalF")
        && arguments.size() == 1 && arguments[0].record) {
        const auto* formula = function == "EvalE" ? nullptr : design_.formula(arguments[0].record->guid);
        const auto* equation = function == "EvalE" ? design_.equation(arguments[0].record->guid)
            : formula ? design_.equation(formula->equation) : nullptr;
        if (equation && equation->name == "WeaponCombo_TargetCountScaling") {
            if (!hit_.hit_primary || hit_.num_targets <= 0)
                throw stats::ExpressionError("Native damage: missing actual primary/count");
            // The gather already resolved the active-target/closest-target
            // choice. Bind that answer only in this exact native equation;
            // its authored secondary-target math still runs unchanged.
            std::string source = equation->equation;
            source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());
            constexpr std::string_view actors =
                "const activeTarg = GetActiveTarget(GetInstigator(), ETargetingIntention::Harm);\n"
                "var primary = activetarg == GetTarget();\n"
                "if(!DoesHitContainActor(hit,activeTarg)){ // if active target isnt in the hit then use closest target\n"
                "    set primary = GetClosestTargetToActorInHit(hit, GetInstigator()) == GetTarget();\n"
                "}\n";
            const auto begin = source.find(actors);
            if (begin == std::string::npos)
                throw stats::ExpressionError("Native damage: unreviewed primary-target script");
            source.replace(begin, actors.size(), *hit_.hit_primary ? "const primary = 1;\n" : "const primary = 0;\n");
            return stats::evaluate(source, *this);
        }
        if (function == "EvalE" && equation
            && (equation->name == "NPC_LevelPenalty_Dmg" || equation->name == "NPC_LevelPenalty_Mit")) {
            // These two shipped scripts finish with `return mult;`, while
            // the expression bridge returns its final expression. Convert
            // only that terminal statement, keeping their actual branches,
            // level difference and curve reads in this native evaluator.
            std::string source = equation->equation;
            const auto terminal = source.rfind("return mult;");
            if (terminal == std::string::npos
                || source.find_first_not_of(" \t\r\n", terminal + 12) != std::string::npos)
                throw stats::ExpressionError("Native damage: unreviewed NPC level penalty script");
            source.erase(terminal, 7);
            return stats::evaluate(source, *this);
        }
    }
    // The shipped NPC_LevelPenalty equations use these lower-case names.
    // Keep support local to the newly evaluated full DamageMod formula.
    if (function == "getStat") return world::EffectContext::call("GetStat", arguments);
    if (function == "getInstigator") return world::EffectContext::call("GetInstigator", arguments);
    if (function == "getTarget") return world::EffectContext::call("GetTarget", arguments);
    if (function == "getCharacterLevel") return world::EffectContext::call("GetCharacterLevel", arguments);
    if (function == "evalCurve") return world::EffectContext::call("EvalCurve", arguments);
    if (function.starts_with("CalculateDamage")) return native(function);
    // FTermRecord DamageMult merges Multiply. An authored Taunt HitMod
    // contributes its exported term to the original formula/bound value,
    // rather than replacing its native source and aspect multipliers.
    if (function == "GetTerm" && arguments.size() == 1 && arguments[0].record
        && design_.damage_mult_term_id() != 0 && arguments[0].record->guid == design_.damage_mult_term_id())
        return world::EffectContext::call(function, arguments) * hit_damage_multiplier_;
    // CriticalDamage merges Add, clamped at 0 (CacheDB FTermRecordBase): the hit mods' rows go onto
    // CalculateDamageCritical(), crit or not (EffectEngine::hit_mod_critical_damage).
    if (function == "GetTerm" && arguments.size() == 1 && arguments[0].record
        && design_.critical_damage_term_id() != 0 && arguments[0].record->guid == design_.critical_damage_term_id())
        return std::max(0.0f, world::EffectContext::call(function, arguments) + hit_critical_damage_);
    // Penetration merges Multiply, clamped to 0..0.999: the rows go into CalculateDamagePenetration()'s value.
    if (function == "GetTerm" && arguments.size() == 1 && arguments[0].record
        && design_.penetration_term_id() != 0 && arguments[0].record->guid == design_.penetration_term_id())
        return std::clamp(world::EffectContext::call(function, arguments) * hit_penetration_, 0.0f, 0.999f);
    // DamageMod's shipped debt term obtains its own instigator GUID and
    // immediately asks that actor's current authoritative debt ratio.
    if (function == "GetActorGuid" && arguments.size() == 1 && !arguments[0].record
        && arguments[0].number == kInstigator) return kInstigator;
    if (function == "GetXPDebtRatio" && arguments.size() == 1 && !arguments[0].record
        && arguments[0].number == kInstigator) return static_cast<float>(use_.caster_xp_debt_ratio);
    // The archive Term BaseValue defaults to 1. The magnitude may bind it
    // explicitly, including 0; keep that distinct from an omitted term.
    if (function == "GetTerm" && arguments.size() == 1 && arguments[0].record
        && arguments[0].record->guid == abilities::EffectMagnitude::kBaseTerm
        && (!bindings_ || std::none_of(bindings_->begin(), bindings_->end(), [](const auto& bound) {
            return bound.first == abilities::EffectMagnitude::kBaseTerm;
        }))) return 1;
    return world::EffectContext::call(function, arguments);
}

}  // namespace aoc::combat
