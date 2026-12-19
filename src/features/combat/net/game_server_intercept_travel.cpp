#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include <algorithm>
#include <cmath>

namespace {
std::chrono::steady_clock::duration travel_seconds(double value) {
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(value));
}
}

void GameServer::start_intercept_travel(ClientState& cs, const std::string& key,
    const aoc::abilities::AbilityDefinition& definition, int32_t animation, int32_t instance) {
    if (definition.name != "Tank_Intercept") return;
    const auto* timing = timing_catalog().find(definition.name);
    if (!timing || instant_use_choice(key, definition, instance)) return;
    const auto step = timing->for_step(animation);
    const auto rate = montage_speed(key, &definition, animation);
    const auto plan = aoc::net::intercept_travel_plan(&definition, step, rate);
    const auto* choice = aoc::abilities::admitted_use_choice(cs.pending_use_choice, cs.use_receipts,
        definition.id, instance);
    if (!plan || !choice || !choice->recipient) return;
    const auto& target = *choice->recipient;
    if (!intercept_travel_.start(key, definition.id, instance, animation, target.actor,
            target.pet_generation.value_or(0), *plan, cs.ability_start)) return;
    // Loop completion can precede or follow the authored section time.
    // Keep admission/receipt lifetime open until the native maximum; the
    // actual arrival below replaces this deadline with the remaining tail.
    cs.animation_free_at = cs.ability_start + travel_seconds(plan->starts_after + plan->max_time
        + step.wall_from(plan->resume_montage, step.gate(), rate));
    if (auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, definition.id, instance))
        receipt->free_at = cs.animation_free_at;
    // Intercept has no projectile launches or deferred consumption notify.
    // Reuse its existing history entry with the new end, keeping its start.
    cs.ability_history.confirm(definition.id, cs.ability_start, cs.animation_free_at,
        nullptr, animation, rate, 0, false);
}

void GameServer::drain_intercept_travel(ClientState& cs, const sockaddr_in& addr, const std::string& key,
    bool /*client_branch*/) {
    if (!intercept_travel_.active(key)) return;
    const auto now = std::chrono::steady_clock::now();
    aoc::net::InterceptTravelObservation observed;
    const auto state = character_states_.snapshot(key);
    observed.caster_alive = state && !state->dead;
    const auto* choice = aoc::abilities::admitted_use_choice(cs.pending_use_choice, cs.use_receipts,
        cs.last_trigger_ability, cs.last_trigger_instance);
    const auto* target = choice && choice->recipient ? &*choice->recipient : nullptr;
    const auto recipient = target ? hit_recipient_of(cs, key, target->actor) : std::nullopt;
    observed.target_alive = recipient && recipient->candidate.alive;
    if (target) {
        observed.target = target->actor;
        observed.generation = pet_effects_.generation(target->actor);
    }
    if (recipient && cs.position_current) {
        observed.distance_xy = std::hypot(recipient->at[0] - (*cs.position_current)[0],
                                          recipient->at[1] - (*cs.position_current)[1]);
        if (const auto* npc = npc_combat().find(recipient->actor); npc && npc->body_radius_cm > 0)
            observed.capsule_radii = aoc::world::kPlayerCapsuleRadiusCm + npc->body_radius_cm;
        else if (const auto pet = pet_body(recipient->actor))
            observed.capsule_radii = aoc::world::kPlayerCapsuleRadiusCm + pet->body_radius_cm;
        else if (recipient->candidate.player)
            observed.capsule_radii = 2 * aoc::world::kPlayerCapsuleRadiusCm;
    }
    const auto released = intercept_travel_.update(key, observed, now);
    if (!released) return;
    const auto& release = *released;
    if (release.reason == aoc::net::InterceptTravelRelease::Reason::Cancelled) {
        std::erase_if(cs.pending_hits, [&](const auto& hit) {
            return hit.ability_id == release.ability && hit.instance == release.instance
                && hit.montage >= release.resume_montage;
        });
        std::erase_if(cs.pending_sweeps, [&](const auto& hit) {
            return hit.ability_id == release.ability && hit.instance == release.instance
                && hit.montage >= release.resume_montage;
        });
        cs.animation_free_at = now;
        end_ability(cs, addr, key, release.ability);
        return;
    }
    for (auto& hit : cs.pending_hits)
        if (hit.ability_id == release.ability && hit.instance == release.instance
            && hit.montage >= release.resume_montage) {
            hit.due += release.shift;
            hit.awaits_branch = false;
            hit.branched = true;
            hit.from_release = true;
        }
    for (auto& sweep : cs.pending_sweeps)
        if (sweep.ability_id == release.ability && sweep.instance == release.instance
            && sweep.montage >= release.resume_montage) sweep.due += release.shift;
    const auto* definition = ability_catalog().find(release.ability);
    const auto* timing = definition ? timing_catalog().find(definition->name) : nullptr;
    if (!definition || !timing) return;
    const auto step = timing->for_step(release.animation);
    const auto rate = montage_speed(key, definition, release.animation);
    cs.animation_free_at = now + travel_seconds(step.wall_from(release.resume_montage, step.gate(), rate));
    if (auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, release.ability, release.instance)) {
        receipt->free_at = cs.animation_free_at;
        receipt->moved = true;
    }
    cs.ability_history.confirm(release.ability, cs.ability_start, cs.animation_free_at,
        nullptr, release.animation, rate, 0, false);
    cs.cast_released = true;
    const auto item = cs.active_ability_items.find(release.ability);
    if (item == cs.active_ability_items.end()) return;
    // The native velocity loop jumps the autonomous montage directly;
    // it does not need ServerRequestBranchVerification. Retail Intercept
    // 20260208_194651 f171/175/204/314 has the trigger, start, requested
    // hit and final item, with no owner jump (docs/tank-fixes.md). Keep
    // the owner's counter and remembered start item for its final update.
    auto update = cast_jump_item(cs, key, definition, release.animation, release.resume_montage, item->second);
    if (cs.last_confirm_montage)
        update.montage = montage_reference(cs, addr, key, cast_sections().montage(definition->name, release.animation));
    remote_players_.cast_jumped(clients_, cs.char_id, definition->name, release.animation, update, release.target);
}

void GameServer::end_intercept_travel(ClientState& cs, const std::string& key, uint64_t ability, int32_t instance) {
    const auto* definition = ability ? ability_catalog().find(ability) : nullptr;
    if (!intercept_travel_.active(key) && ability && (!definition || definition->name != "Tank_Intercept")) return;
    const auto match = [&](uint64_t id, int32_t use) {
        if ((ability && id != ability) || (instance && use != instance)) return false;
        const auto* pending = ability_catalog().find(id);
        // Keep cleanup after arrival as well: cancelling in the small gap
        // before the rebased ally hit must still discard that pending hit.
        return pending && pending->name == "Tank_Intercept";
    };
    std::erase_if(cs.pending_hits, [&](const auto& hit) { return match(hit.ability_id, hit.instance); });
    std::erase_if(cs.pending_sweeps, [&](const auto& hit) { return match(hit.ability_id, hit.instance); });
    intercept_travel_.cancel(key, ability, instance);
}
