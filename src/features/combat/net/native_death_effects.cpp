#include "features/combat/net/native_player_death_batch.h"
#include "net/effect_engine.h"
#include "world/stealth_perception.h"

#include <algorithm>
#include <stdexcept>

namespace aoc::net {

bool native_player_death_supported(const world::CharacterSnapshot& snapshot,
    const abilities::EffectRecordCatalog& records, const abilities::ReactionCatalog& reactions,
    uint64_t guard_hit_mod, std::chrono::steady_clock::time_point now) {
    for (const auto& held : world::standing_effects(snapshot)) {
        if (held.expires.time_since_epoch().count() && held.expires <= now) continue;
        const auto* effect = records.find_by_id(held.record);
        if (!effect || (held.granted && !effect->persists_through_death)) return false;
        // Bound this adapter before any new random roll. Arbitrary foreign
        // death/End child pipelines and granted-effect bookkeeping require
        // separate adapters; their existing scalar route remains available.
        for (const auto& reaction : reactions.reactions_of(held.record))
            if (reaction.events.owner_dies) return false;
        for (const auto& mod : reactions.hit_mods_of(held.record))
            if (!guard_hit_mod || mod.id != guard_hit_mod) return false;
        if (!effect->persists_through_death && !effect->end.empty()) {
            if (effect->name != "General_Guard" && !effect->name.starts_with("Tank_")) return false;
            for (const auto& name : effect->end) {
                const auto* hit = records.hit(name);
                if (!hit || !hit->stat_mods.empty() || !hit->recursive.empty() || !hit->projectiles.empty())
                    return false;
            }
        }
    }
    return true;
}

void remove_native_death_effects(EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    world::IEffectWorld& effect_world,
    uint64_t actor, std::chrono::steady_clock::time_point now,
    const std::function<bool()>& still_current) {
    // Native OnDeathInternal's live iterator can see effects created by an
    // earlier EndHit in this same cleanup. A one-time copied removal list
    // would leave those effects standing on the newly dead character.
    for (;;) {
        if (!still_current()) return;
        const auto view = effect_world.view(actor);
        if (!view) return;
        const auto held = std::find_if(view->effects.begin(), view->effects.end(), [&](const auto& entry) {
            const auto* record = records.find_by_id(entry.record);
            return record && !record->persists_through_death
                && !(entry.expires.time_since_epoch().count() && entry.expires <= now);
        });
        if (held == view->effects.end()) return;
        const auto* named = records.find(held->name);
        if (!named || named->id != held->record)
            throw std::logic_error("native death effect name does not match its actual record");
        if (!engine.take_off(actor, *held, now, world::RemovalReason::NoApplyHits, true, still_current)) {
            if (!still_current()) return;
            throw std::logic_error("native death effect removal made no progress");
        }
    }
}

} // namespace aoc::net
