#include "features/combat/net/companion_effect_defense.h"

#include "abilities/npc_damage.h"
#include "features/combat/net/pet_effect_world.h"
#include "net/effect_engine.h"
#include "world/npc_effect_owner.h"

#include <algorithm>
#include <utility>

namespace aoc::net {

std::optional<CompanionDamageResult> apply_companion_effect_defenses(PetEffectWorld& actors, EffectEngine& effects,
        float& health, uint64_t victim, float amount, uint64_t attacker,
        world::ReactionEvent event, std::chrono::steady_clock::time_point now,
        std::optional<float> requested_amount) {
    if (!actors.generation(victim) || !(health > 0) || !(amount > 0)) return std::nullopt;
    const bool defiant = effects.unkillable(victim, now);
    bool shield = false;
    for (const auto& on : actors.held_effects(victim)) {
        if (on.removed || (on.expires.time_since_epoch().count() && on.expires <= now)) continue;
        shield |= std::any_of(on.moved.begin(), on.moved.end(),
            [](const auto& moved) { return moved.first == "TempHealth" && moved.second > 0; });
    }
    if (!defiant && !shield) return std::nullopt;
    CompanionDamageResult result;
    result.requested_damage = requested_amount.value_or(amount);
    const float before = health;
    const float remaining = actors.absorb(victim, amount, now);
    result.absorbed = amount - remaining;
    result.would_kill = remaining >= before;
    float damage = remaining;
    if (defiant && result.would_kill && effects.unkillable(victim, now))
        // Same native Health minimum as the player's existing health_floor:
        // do not raise a pool already below the minimum by taking damage.
        damage = std::min(damage, std::max(0.0f, before - 1.0f));
    health = std::max(0.0f, before - damage);
    result.health_damage = before - health;
    if (health > 0) {
        event.stat_mods = {{world::kHealthStat, -result.requested_damage}};
        event.effective_stat_mods = {{world::kHealthStat, -result.health_damage}};
        event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0)
            | aoc::abilities::creature_blow_flags(result.would_kill));
        effects.owner_is_hit_npc(world::npc_owner_key(victim), victim, std::move(event), attacker);
        result.incoming_notified = true;
    }
    return result;
}

std::optional<CompanionDamageResult> apply_pet_effect_defenses(PetEffectWorld& actors, EffectEngine& effects,
        world::PetPools& pools, uint64_t victim, float amount, uint64_t attacker,
        world::ReactionEvent event, std::chrono::steady_clock::time_point now) {
    if (!(amount > 0) || !(pools.health > 0)) return std::nullopt;
    const auto requested = amount;
    // Brace's authored TempHealth belongs to this pet, including when a player
    // or a field strikes it. Every pet damage route already calls this adapter.
    const float braced = std::min(std::max(0.0f, pools.temp_health), amount);
    pools.temp_health -= braced;
    amount -= braced;
    auto defended = apply_companion_effect_defenses(actors, effects, pools.health, victim, amount, attacker, std::move(event), now, requested);
    if (defended) {
        defended->absorbed += braced;
        defended->requested_damage = requested;
        return defended;
    }
    if (!(braced > 0)) return std::nullopt;
    CompanionDamageResult result;
    result.requested_damage = requested;
    const float remaining = actors.absorb(victim, amount, now);
    result.absorbed = braced + amount - remaining;
    result.would_kill = remaining >= pools.health;
    const float before = pools.health;
    pools.health = std::max(0.0f, before - remaining);
    result.health_damage = before - pools.health;
    return result;
}

}  // namespace aoc::net
