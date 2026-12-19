#include "features/combat/net/npc_effect_defense.h"

#include "abilities/npc_damage.h"
#include "features/combat/data/effect_shields.h"
#include "net/effect_engine.h"
#include "world/npc_effect_owner.h"
#include "world/npc_guards.h"

#include <algorithm>

namespace aoc::net {
namespace {
// Existing GameServer::health_floor, game_server.h:4165-4166, keeps an
// unkillable character at one Health. Reuse that same server policy here.
constexpr int32_t kUnkillableHealthFloor = 1;
}

std::optional<NpcDamageResult> apply_npc_effect_defenses(world::NpcCombatWorld& actors, EffectEngine& effects,
        uint64_t victim, double raw_amount, bool guard_lethal_floor, uint64_t attacker,
        world::ReactionEvent event, std::chrono::steady_clock::time_point now) {
    auto* target = actors.mutable_find(victim);
    if (!target || !target->attackable() || !(raw_amount > 0)) return std::nullopt;
    const auto live = [&](const auto& on) {
        return !on.removed && (!on.expires.time_since_epoch().count() || on.expires > now);
    };
    const bool defiant = effects.unkillable(victim, now);
    const bool shield = std::any_of(target->status.effects.begin(), target->status.effects.end(),
        [&](const auto& on) {
            return live(on) &&
                std::any_of(on.moved.begin(), on.moved.end(), [](const auto& moved) {
                    return moved.first == "TempHealth" && moved.second > 0;
                });
        });
    if (!shield && !defiant) return std::nullopt;

    NpcDamageResult result;
    const auto [computed, floored] = world::lethal_floor(raw_amount, target->health, guard_lethal_floor);
    result.computed = computed;
    result.floored = floored;
    const auto had = target->health;
    float remaining = static_cast<float>(computed);
    result.absorbed = aoc::combat::spend_effect_shields(target->status.effects, remaining, now);
    if (result.absorbed > 0)
        actors.move_stat(victim, "TempHealth", -result.absorbed, 0.0f, std::nullopt);
    // Keep the original double blow until the existing integer conversion;
    // in particular, Defiant without a shield must not add a float rounding.
    auto points = world::npc_blow_points(std::max(0.0, computed - static_cast<double>(result.absorbed)));
    // Keep the existing integer NPC health policy. Its actual rounded
    // health loss, after shields, is what would bring this actor down.
    result.would_kill = points >= had;
    if (defiant && result.would_kill && effects.unkillable(victim, now))
        points = std::max(0, had - kUnkillableHealthFloor);
    if (points > 0) result.strike = actors.strike(victim, points);
    else {
        // A fully shielded blow or a save at 1 HP still landed. strike(0)
        // deliberately refuses; retain this hit's confirmation and event.
        result.strike.hit = true;
        result.strike.remaining = had;
    }
    if (!result.strike.hit) return result;
    if (!result.strike.killed) {
        event.stat_mods = {{world::kHealthStat, -static_cast<float>(computed)}};
        event.effective_stat_mods = {{world::kHealthStat, -static_cast<float>(result.strike.damage)}};
        event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0)
            | aoc::abilities::creature_blow_flags(result.would_kill));
        effects.owner_is_hit_npc(world::npc_owner_key(victim), victim, std::move(event), attacker);
        result.incoming_notified = true;
        if (const auto* after = actors.find(victim)) result.strike.remaining = after->health;
    }
    return result;
}

}  // namespace aoc::net
