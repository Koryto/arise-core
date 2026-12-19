#include "features/combat/net/hit_pricing.h"

#include "abilities/guard_block.h"
#include "features/combat/data/player_hit_defense.h"
#include "features/combat/data/native_hit_event.h"
#include "features/combat/data/native_guard.h"
#include "net/effect_engine.h"
#include "stats/stat_design_data.h"
#include "world/character.h"

#include <algorithm>
#include <cmath>

namespace aoc::net {

double HitPrice::health_amount() const {
    double amount = 0;
    for (const auto& [stat, value] : event.stat_mods)
        if (stat == world::kHealthStat) amount -= value;
    return amount;
}

double HitPrice::stamina_cost() const {
    double amount = 0;
    for (const auto& [stat, value] : event.stat_mods)
        if (stat == world::kStaminaStat) amount -= value;
    return amount;
}

namespace {

std::optional<HitPrice> price_target(
    EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    const stats::StatDesignData& design, const abilities::ReactionCatalog& reactions,
    const HitPricingSource& source, const HitPricingTarget& target, float ratio,
    std::chrono::steady_clock::time_point now, HitPricingRolls rolls, bool redirect) {
    namespace emit = protocol::emit;
    if (!target.actor || (!target.state && !target.view) || target.dead || (target.state && target.state->dead)
        || !source.instigator_actor || !source.source_actor || !source.use.caster_stat
        || !std::isfinite(ratio) || !(ratio > 0) || ratio > 1) return std::nullopt;
    const auto* hit = records.hit_by_id(source.event.hit_record);
    if (!hit) return std::nullopt;
    const bool dual = source.causal_hit && hit->name == "Tank_Deflect_Reflect_Hit";
    if (source.causal_hit) {
        const auto& prior = *source.causal_hit;
        const auto& current = source.event;
        const auto* reflected = records.find("Tank_Reflect");
        if (!dual || !reflected || !current.native_hit || !current.native_header
            || !prior.native_hit || !prior.native_header
            || current.native_hit->targets.size() != 1 || prior.native_hit->targets.size() != 1
            || !prior.native_hit->targets.front().valid
            || prior.native_hit->targets.front().actor != source.instigator_actor
            || !prior.native_hit->instigator_actor || !prior.native_hit->source_actor
            || !current.native_hit->targets.front().valid
            || current.native_hit->targets.front().actor != prior.native_hit->source_actor
            || current.native_hit->instigator_actor != source.instigator_actor
            || current.native_hit->source_actor != source.source_actor
            || !current.native_header->hit_record || !current.native_header->source_record
            || !prior.native_header->hit_record || !prior.native_header->source_record
            || *current.native_header->hit_record != stats::RecordRef{world::EffectContext::kHitRecordType, hit->id}
            || *current.native_header->source_record != stats::RecordRef{abilities::kReactionType, current.source_record}
            || !current.source_record || current.source_type != abilities::kReactionType
            || !prior.native_header->source_record->type || !prior.native_header->source_record->guid
            || prior.native_header->source_record->type == abilities::kReactionType
            || (!redirect && current.native_hit->targets.front().actor != target.actor)
            || hit->stat_mods.size() != 1 || hit->stat_mods.front() != "Tank_Reflect_Damage")
            return std::nullopt;
        const auto& reflected_reactions = reactions.reactions_of(reflected->id);
        if (std::none_of(reflected_reactions.begin(), reflected_reactions.end(), [&](const auto& reaction) {
                return reaction.id == current.source_record && reaction.name == "Tank_Reflect_Trigger";
            })) return std::nullopt;
    }
    // Native expression slots 0x18 (GetHitEvent) and 0x19
    // (GetHitInProgress) are distinct (146A47220 / 146A47830). This
    // descriptor supplies only the current hit. Refuse a causal price
    // until the real causal event is provided rather than reading zero.
    const auto causal = [](const std::string& expression) {
        return expression.find("GetHitEvent") != std::string::npos;
    };
    for (const auto& term : hit->input_terms)
        if (!dual && (causal(term.value) || causal(term.filter))) return std::nullopt;
    for (const auto& name : hit->stat_mods) {
        const auto* magnitude = records.magnitude(name);
        if (!magnitude || (!dual && causal(magnitude->value))) return std::nullopt;
        for (const auto& binding : magnitude->bindings())
            if (!dual && causal(binding.second)) return std::nullopt;
    }

    auto use = source.use;
    use.target_is_source = target.actor == source.source_actor;
    use.target_is_instigator = target.actor == source.instigator_actor;
    use.target_at = target.at;
    use.target_facing_deg = target.facing_deg;
    HitPrice result;
    result.event = source.event;
    auto& event = result.event;
    // A freshly zeroed native target gets Redirect32 before per-target
    // pricing (14611926E..146119322), not the parent's roll flags/mods.
    const uint8_t initial_flags = redirect ? emit::kHitRedirect : 0;
    event.hit_flags = initial_flags;
    // This target is being priced before the complete hit exists. Retain
    // its explicit pre-redirect count/primary, not a stale assembled event.
    if (!dual) event.native_hit.reset();
    event.native_source_actor = 0;
    event.stat_mods.clear();
    event.effective_stat_mods.clear();
    event.target_views.clear();
    event.struck_is_instigator = target.actor == source.instigator_actor;
    if (use.reviewed_item_hit && hit->critical && hit->critical->uses_item_tags
        && (!source.hit_primary_actor || event.num_targets <= 0)) return std::nullopt;
    event.hit_primary = source.hit_primary_actor && event.num_targets > 0
        ? std::optional<bool>(target.actor == source.hit_primary_actor) : std::nullopt;
    const auto miss = engine.hit_roll(*hit, target.actor, use, event, false, now, rolls.miss);
    if (!miss) return std::nullopt;
    if (*miss) {
        event.hit_flags = initial_flags | emit::kHitMiss;
        event.native_hit.reset();
        return result; // The valid redirected entry still exists in the hit.
    }
    // Native passive block is rolled even when active Guard also applies.
    const auto block = engine.hit_roll(*hit, target.actor, use, event, true, now, rolls.block);
    if (!block || !hit->critical) return std::nullopt;
    event.hit_flags = combat::player_hit_block_flags(event.hit_flags.value(), false, *block);
    const auto critical = engine.native_damage_critical(*hit, target.actor, use, now, rolls.critical,
        event.source_record, event.source_type);
    event.hit_flags = static_cast<uint8_t>(event.hit_flags.value() | critical.flags);
    // Native146116C63 tests ApplicableTargets+0x51 Enemy2 before the
    // active defense-state check. ForceCantBlock controls the passive roll.
    // The Source is the caster: its position and capsule radius. A projectile is its own Source in native
    // (radius 0, its location); the redirect carries no projectile position, so the caster's stands in
    // (docs/guard-arc-native.md, "Not proven"). Facing is the actor yaw standing in for native's mesh rotation.
    bool in_arc = true;
    if (target.at && target.facing_deg && source.use.caster_at)
        in_arc = abilities::guard_in_arc(*target.facing_deg, *target.at,
            *source.use.caster_at, world::kPlayerCapsuleRadiusCm);
    result.guarded = in_arc && (hit->targets & world::affected_target::kEnemy)
        && target.drains && abilities::guard_blocks(*target.drains);
    event.hit_flags = combat::player_hit_block_flags(event.hit_flags.value(), result.guarded, false);
    if (dual && !redirect) {
        auto raw = std::make_shared<combat::NativeHitEvent>(*event.native_hit);
        raw->targets.front().flags = event.hit_flags.value();
        raw->targets.front().stat_mods.clear();
        raw->targets.front().effective_stat_mods.clear();
        event.native_hit = std::move(raw);
    }

    // Redirect32 skips the original nonstat payload (146116CD3..6CDF),
    // then retains the ordinary statmod/HitMod price at1461178B8 onwards.
    for (const auto& name : hit->stat_mods) {
        const auto* magnitude = records.magnitude(name);
        const auto* stat = magnitude ? design.definition_named(magnitude->stat) : nullptr;
        if (!magnitude || !stat) return std::nullopt;
        std::optional<double> value;
        if (magnitude->stat == "Health" && magnitude->damages()) {
            if (const auto amount = engine.native_damage_amount(*magnitude, target.actor, use, now, event,
                    dual ? source.causal_hit.get() : nullptr))
                value = -*amount;
        } else {
            // Read the entire authored expression, never its legacy
            // coefficient fallback, before treating this as a native price.
            value = engine.whole_value(*magnitude, target.actor, now, &use, &hit->tags, &event);
        }
        if (!value || !std::isfinite(*value)) return std::nullopt;
        const auto changed = static_cast<float>(*value);
        if (!std::isfinite(changed)) return std::nullopt;
        event.stat_mods.emplace_back(stat->id, changed);
    }
    if (result.guarded) {
        if (!target.state) return std::nullopt;
        const auto health = event.stat_mod(world::kHealthStat).value_or(0);
        if (health > 0) return std::nullopt;
        const auto guarded = combat::native_guard_blow(*target.drains, -static_cast<double>(health), hit->tags,
            *target.state, target.guard_use, design, reactions, records, now, true);
        if (!guarded) return std::nullopt;
        for (auto& [stat, value] : event.stat_mods)
            if (stat == world::kHealthStat) value = -static_cast<float>(guarded->amount);
        event.stat_mods.emplace_back(world::kStaminaStat, -static_cast<float>(guarded->stamina_cost));
    }
    // The native instruction is MULSS on each final StatMod.Value, AFTER
    // Guard postprocess and its insufficient-Stamina request,146119340..348.
    for (auto& [stat, value] : event.stat_mods) {
        value *= ratio;
        if (!std::isfinite(value)) return std::nullopt;
    }
    // This is the priced target result, not an incoming application event.
    // A protector's measured incoming row is built after its own commit.
    event.native_hit.reset();
    return result;
}

} // namespace

std::optional<HitPrice> price_redirect_hit(
    EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    const stats::StatDesignData& design, const abilities::ReactionCatalog& reactions,
    const HitPricingSource& source, const HitPricingTarget& target, float ratio,
    std::chrono::steady_clock::time_point now, HitPricingRolls rolls) {
    return price_target(engine, records, design, reactions, source, target, ratio, now, rolls, true);
}

std::optional<HitPrice> price_original_hit(
    EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    const stats::StatDesignData& design, const abilities::ReactionCatalog& reactions,
    const HitPricingSource& source, const HitPricingTarget& target,
    std::chrono::steady_clock::time_point now, HitPricingRolls rolls) {
    return price_target(engine, records, design, reactions, source, target, 1.0f, now, rolls, false);
}

} // namespace aoc::net
