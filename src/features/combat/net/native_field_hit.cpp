#include "features/combat/net/native_field_hit.h"
#include "protocol/emit/hit_confirmation_codec.h"

namespace aoc::net {

std::optional<EffectDamage> native_field_hit(EffectEngine& engine,
    const abilities::EffectHit& hit, const abilities::EffectMagnitude& magnitude, uint64_t actor,
    const world::EffectUse& use, EffectEngine::Clock::time_point now, world::ReactionEvent event,
    const FieldHitRolls& rolls) {
    if (magnitude.stat != "Health" || !magnitude.damages())
        return std::nullopt;
    event.hit_record = hit.id;
    event.hit_name = hit.name;
    event.tags = hit.tags;
    const auto missed = engine.hit_roll(hit, actor, use, event, false, now, rolls.miss);
    if (!missed) return std::nullopt;
    EffectDamage out{hit.name, hit.id, magnitude.id, 0, true};
    out.native_damage = true;
    if (*missed) {
        out.heal_flags = protocol::emit::kHitMiss;
        return out;
    }
    const auto held_flags = event.hit_flags.value_or(0)
        & (protocol::emit::kHitBlock | protocol::emit::kHitActiveBlock);
    const auto blocked = held_flags ? std::optional(false)
        : engine.hit_roll(hit, actor, use, event, true, now, rolls.block);
    if (!blocked) return std::nullopt;
    const auto critical = engine.native_damage_critical(hit, actor, use, now, rolls.critical,
        event.source_record, event.source_type);
    out.heal_flags = held_flags | critical.flags | (*blocked ? protocol::emit::kHitBlock : 0);
    event.hit_flags = out.heal_flags;
    const auto amount = engine.native_damage_amount(magnitude, actor, use, now, event);
    if (!amount) return std::nullopt;
    out.coefficient = *amount;
    out.requested_health = -static_cast<float>(*amount);
    return out;
}

}  // namespace aoc::net
