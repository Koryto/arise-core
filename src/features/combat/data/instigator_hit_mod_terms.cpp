#include "features/combat/data/instigator_hit_mod_terms.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string_view>

namespace aoc::combat {
namespace {

class HitModContext final : public world::EffectContext {
public:
    HitModContext(const world::EffectTargetView& target, const stats::StatDesignData& design,
        const world::EffectUse& use, const world::StatusEffect& entry,
        uint64_t instigator, uint64_t struck, uint64_t donor,
        std::chrono::steady_clock::time_point now)
        : EffectContext(target, &design, now, &use), same_(instigator == struck),
          donor_is_target_(donor == struck), donor_is_owner_(donor == instigator) { set_instance(&entry); }

    float call(std::string_view function, const std::vector<stats::Argument>& arguments) override {
        if (arguments.empty()) {
            if (function == "GetOwner" || function == "GetInstigator") return kInstigator;
            if (function == "GetTarget") return same_ ? kInstigator : kTarget;
            if (function == "GetEffectInstigator")
                return donor_is_owner_ ? kInstigator : donor_is_target_ ? kTarget : kOtherInstigator;
        }
        return EffectContext::call(function, arguments);
    }
private:
    bool same_, donor_is_target_, donor_is_owner_;
};

// HitMods whose trigger references GetEffectInstigator() and bind DamageMod's DamageMult term
// scale damage dealt to targets other than whoever applied the standing effect.
bool is_instigator_gated_damage_mult_mod(const abilities::HitMod& mod, uint64_t damage_mult_term_id) {
    if (!damage_mult_term_id) return false;
    return mod.trigger.find("GetEffectInstigator") != std::string::npos
        && std::any_of(mod.terms.begin(), mod.terms.end(),
                       [damage_mult_term_id](const auto& t) { return t.term_id == damage_mult_term_id; });
}

} // namespace

std::optional<float> instigator_hit_mod_damage_multiplier(
    const abilities::ReactionCatalog& reactions, const stats::StatDesignData& design,
    const world::EffectUse& source, const world::EffectTargetView& target,
    uint64_t instigator_actor, uint64_t target_actor,
    const std::function<uint64_t(const std::string&)>& actor_of,
    std::chrono::steady_clock::time_point now) {
    if (!source.caster_effects) return 1.0f;
    const uint64_t damage_mult_term_id = design.damage_mult_term_id();
    if (!damage_mult_term_id) return 1.0f;
    float multiplier = 1;
    for (const auto& entry : *source.caster_effects) {
        if (entry.removed || (entry.expires.time_since_epoch().count() && entry.expires <= now)) continue;
        const auto& mods = reactions.hit_mods_of(entry.record);
        const bool has_instigator_mod = std::any_of(mods.begin(), mods.end(),
            [damage_mult_term_id](const auto& m) { return is_instigator_gated_damage_mult_mod(m, damage_mult_term_id); });
        if (!has_instigator_mod) continue;
        if (!instigator_actor || !target_actor || !actor_of || entry.instigator.empty()) return std::nullopt;
        const auto donor = actor_of(entry.instigator);
        if (!donor) return std::nullopt;
        for (const auto& mod : mods) {
            if (!is_instigator_gated_damage_mult_mod(mod, damage_mult_term_id)) continue;
            if (mod.terms.empty()) return std::nullopt;
            HitModContext context(target, design, source, entry, instigator_actor, target_actor, donor, now);
            try {
                if (!mod.trigger.empty() && !stats::evaluate(mod.trigger, context)) continue;
                for (const auto& term : mod.terms) {
                    if (term.term_id != damage_mult_term_id) continue;
                    if (term.expression.empty()
                        || (!term.merge.empty() && term.merge != "Merge_Default"
                            && term.merge != "EMergeRuleOverride::Merge_Default")) return std::nullopt;
                    if (term.optional && !term.filter.empty() && !stats::evaluate(term.filter, context)) continue;
                    const auto value = stats::evaluate(term.expression, context);
                    if (!std::isfinite(value)) return std::nullopt;
                    multiplier *= value; // DamageMult FTermRecord.Merge_Multiply.
                    multiplier = std::max(0.0f, multiplier); // bClampMin / Min0.
                }
            } catch (const stats::ExpressionError&) { return std::nullopt; }
        }
    }
    return std::isfinite(multiplier) ? std::optional(multiplier) : std::nullopt;
}

} // namespace aoc::combat
