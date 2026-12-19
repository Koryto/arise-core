#include "features/combat/data/native_guard.h"

#include "abilities/effect_record_catalog.h"
#include "world/character.h"
#include "world/npc_effect_context.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::combat {
namespace {

class GuardContext final : public world::EffectContext {
public:
    GuardContext(world::EffectTargetView target, const stats::StatDesignData& design,
        std::chrono::steady_clock::time_point now, const world::EffectUse& use,
        const world::ReactionEvent& event, float incoming)
        : EffectContext(std::move(target), &design, now, &use, nullptr, nullptr, &event), incoming_(incoming) {}

    float call(std::string_view function, const std::vector<stats::Argument>& arguments) override {
        if (function != "GetCalculatedStatModValue") return EffectContext::call(function, arguments);
        if (arguments.size() != 1 || !arguments[0].record
            || arguments[0].record->type != stats::kStatTypeDefType
            || arguments[0].record->guid != world::kHealthStat)
            throw stats::ExpressionError("Guard: no calculated value for that stat");
        return incoming_;
    }

private:
    float incoming_;
};

}  // namespace

std::optional<abilities::GuardedBlow> native_guard_blow(
    const abilities::HeldDrains& drains, double unblocked, const std::vector<std::string>& hit_tags,
    const world::CharacterSnapshot& victim, const world::EffectUse& victim_use,
    const stats::StatDesignData& design, const abilities::ReactionCatalog& reactions,
    const abilities::EffectRecordCatalog& records, std::chrono::steady_clock::time_point now,
    bool fractional) {
    if (!std::isfinite(unblocked) || unblocked < 0) return std::nullopt;
    abilities::GuardedBlow result;
    result.guarded = abilities::guard_blocks(drains);
    result.amount = unblocked;
    if (!result.guarded) return result;
    if (!(victim.health.maximum > 0) || !std::isfinite(victim.health.maximum)
        || !std::isfinite(victim.stamina.current) || victim.stamina.current < 0
        || !victim_use.skill_purchased) return std::nullopt;

    const auto* guard = records.find("General_Guard");
    if (!guard) return std::nullopt;
    const abilities::HitModPostProcess* health = nullptr;
    const abilities::EffectMagnitude* stamina = nullptr;
    for (const auto& mod : reactions.hit_mods_of(guard->id)) {
        // Installed FHitModRecordBase names it Block; the older live export
        // spells the same GUID bLock. The recovery preserves that old label.
        if (mod.name != "bLock" && mod.name != "Block") continue;
        for (const auto& process : mod.stat_mod_post_process) {
            if (process.target_stat != world::kHealthStat) continue;
            if (health) return std::nullopt;
            health = &process;
        }
        for (const auto& name : mod.stat_mods) {
            const auto* magnitude = records.magnitude(name);
            if (!magnitude || magnitude->stat != "Stamina") continue;
            if (stamina) return std::nullopt;
            stamina = magnitude;
        }
    }
    if (!health || health->expression.empty() || !stamina || stamina->value.empty()) return std::nullopt;

    world::EffectTargetView target;
    target.health = victim.health.current;
    target.max_health = victim.health.maximum;
    target.stat = [&](const std::string& name) -> float {
        if (name == "Stamina") return victim.stamina.current;
        const auto* definition = design.definition_named(name);
        if (definition) {
            const auto found = std::find_if(victim.sheet_stats.begin(), victim.sheet_stats.end(),
                [&](const auto& value) { return value.stat_id == definition->id; });
            if (found != victim.sheet_stats.end() && std::isfinite(found->value)) return found->value;
        }
        throw stats::ExpressionError("Guard: missing defender stat " + name);
    };
    auto use = victim_use;
    use.activation = false;
    use.target_is_instigator = true;
    world::ReactionEvent event;
    event.tags = hit_tags;
    event.owner_is_instigator = false;
    event.struck_is_instigator = true;
    event.hit_flags = protocol::emit::kHitBlock | protocol::emit::kHitActiveBlock;
    try {
        // FHitModRecordBase.StatModPostProcess and General_Guard_StaminaHit
        // both read the incoming calculated Health value, before this
        // postprocess. The raw Stamina script requests -(current+1) only
        // when the ordinary requested debit strictly exceeds current.
        GuardContext context(std::move(target), design, now, use, event, -static_cast<float>(unblocked));
        const float requested_health = stats::evaluate(health->expression, context);
        const float requested_stamina = stats::evaluate(stamina->value, context);
        if (!std::isfinite(requested_health) || requested_health > 0
            || !std::isfinite(requested_stamina) || requested_stamina > 0) return std::nullopt;
        result.amount = -static_cast<double>(requested_health);
        result.stamina_cost = -static_cast<double>(requested_stamina);
        result.mitigation = unblocked > 0 ? result.amount / unblocked : 1;
        if (!fractional && result.amount > 0) result.amount = std::max(1.0, std::round(result.amount));
        return result;
    } catch (const stats::ExpressionError&) {
        return std::nullopt;
    }
}

}  // namespace aoc::combat
