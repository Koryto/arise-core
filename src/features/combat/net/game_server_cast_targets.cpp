#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include "features/combat/data/unit_cast_target_rule.h"
#include "features/combat/data/step_to_target.h"
#include "features/combat/data/mount_healing.h"
#include "features/combat/data/friendly_hit_target.h"
#include "features/combat/data/defiant_owner_rescue.h"
#include "world/npc_effect_owner.h"
#include "abilities/notify_hits.h"
#include "net/npc/player_body.h"

#include <cmath>

bool GameServer::send_cast_capsule_export(const std::string& key,
                                      const aoc::protocol::emit::BunchWriter& exports) {
    auto* viewer = clients_.find(key);
    return viewer && !viewer->bot && viewer->phase >= ClientState::CONNECTED
        && send_export_bunch(*viewer, viewer->addr, key, kPawnChannel, exports);
}

uint64_t GameServer::cast_target_actor(ClientState& cs, const std::string& key,
                                             uint64_t ability, int step) {
    const auto* definition = ability_catalog().find(ability);
    if (!definition) return 0;
    const auto rule = aoc::combat::unit_cast_target_rule(*definition, targeting_catalog());
    if (!rule.handled) return 0;
    if (aoc::combat::steps_to_cast_target(definition->name)) {
        // Whatever the ability's own mask admits (Shadowstep: Enemy, Ally, Party, Raid), friend or foe, creature, player,
        // pet or mount, as long as it stands within the ability's reach: the caster steps to it, it is struck by nothing
        // here. `unit_use_recipient` resolves the selection, `run_admitted_trigger` asks this before the price (#1623).
        const auto selected = unit_use_recipient(cs, key, *definition);
        if (!selected || selected->candidate.is_source) return 0;
        if (const auto* npc = npc_combat().find(selected->actor))
            return target_in_reach(cs, ability, *npc) ? selected->actor : 0;
        // A player or a companion, measured the way the admission measures a unit recipient (`run_admitted_trigger`).
        aoc::world::NpcCombatant body;
        body.actor_guid = selected->actor;
        body.x = selected->at[0]; body.y = selected->at[1]; body.z = selected->at[2];
        return target_in_reach(cs, ability, body) ? selected->actor : 0;
    }
    const auto* timing = timing_catalog().find(definition->name);
    const auto played = timing ? timing->for_step(step) : aoc::abilities::AbilityTiming{};
    bool projectile_enemy = false;
    for (const int key : played.launches())
        if (const auto* carried = ability_hits().projectile_hits(ability_hits().projectile_of(ability, key)))
            for (const auto hit : *carried)
                if (const auto* record = effect_records().hit_by_id(hit);
                    record && (record->targets & aoc::world::affected_target::kEnemy)) projectile_enemy = true;
    const bool harms = rule.enemy && (projectile_enemy || !timing || !aoc::abilities::every_key_excludes_enemy(
        ability, played, ability_hits(), effect_records()));
    if (harms) {
        if (const auto player = hostile_selected_player(cs, key, ability)) return player->actor;
        if (const auto& harm = cs.harm_target(); harm.is_valid())
            if (const auto* npc = npc_combat().find(harm.ObjectId);
                npc && npc->alive() && !npc->untouchable && npc_observed(cs, npc->actor_guid)
                && player_may_harm(cs, *npc) && target_in_reach(cs, ability, *npc))
                return npc->actor_guid;
    }
    if (rule.friendly) {
        // The ability admits its cast target; an enemy-only landed grant must not erase an admitted ally's capsule.
        if (const auto selected = unit_use_recipient(cs, key, *definition);
            selected && !selected->candidate.is_source
                && (selected->candidate.permissions & aoc::world::combat_action::kHelp)) return selected->actor;
        // Use the same hit and recipient selector as strike_self. Mend's
        // selected enemy is not its heal target; Judgment's friendly step
        // likewise must retain its own hit instead of key 1's enemy hit.
        const auto recipient = [&](uint64_t hit) -> uint64_t {
            const auto* record = effect_records().hit_by_id(hit);
            if (!record || !(record->targets & (aoc::world::affected_target::kAlly
                | aoc::world::affected_target::kParty | aoc::world::affected_target::kRaid
                | aoc::world::affected_target::kEventParticipant))) return 0;
            const auto selected = !record->resurrect.empty()
                ? selected_dead_player(cs, key, ability)
                : selected_friendly_target(cs, key, ability, hit);
            return selected ? selected->actor : 0;
        };
        for (const auto& impact : self_impacts(key, *definition, step, 0))
            if (const auto* landing = damage_catalog().help_landing(ability, impact.key, impact.projectile))
                if (const auto actor = recipient(landing->hit_id)) return actor;
        // Effect-only unit casts (Barrier, Bless Weapon, Purify) are queued
        // from HitsIds, including ones with no health landing row.
        if (const auto* keys = ability_hits().find(ability))
            for (const auto& [hit_key, hit] : keys->hits)
                if (const auto actor = recipient(hit)) return actor;
    }
    return rule.self ? character_actor(key) : 0;
}

bool GameServer::cast_target_references(ClientState& viewer, const std::string& key,
                                    const std::string& ability, uint64_t actor,
                                    std::vector<aoc::protocol::emit::ObjectReference>& targets) {
    const auto* definition = ability_catalog().find_by_name(ability);
    if (!definition || !aoc::combat::unit_cast_target_rule(*definition, targeting_catalog()).handled)
        return false;
    targets.clear();
    if (!actor) return true;
    // UAbilityInst::Targets is TArray<UPrimitiveComponent*> (SDK classes
    // :681). Retail Mend f1168 names a component even on Self. Healing hit
    // confirmations are separate and keep their captured actor references.
    if (actor == character_actor(key)) {
        if (const auto capsule = cast_target_capsules_.own_capsule(key, pawn_reference(key)))
            targets.push_back(*capsule);
        return true;
    }
    if (const auto* npc = npc_combat().find(actor)) {
        if (npc->capsule_guid && watching(viewer, *npc))
            targets.push_back({npc->capsule_guid, npc->server_id, npc->randomizer});
        return true;
    }
    // combat_actor_reference checks the current summon generation and an
    // opened view, or a remote player's fully delivered body.
    const auto reference = combat_actor_reference(key, actor);
    if (!reference) return true;
    const auto capsule = mount_owner_of(actor)
        ? aoc::net::MountLayout::at(*reference, aoc::net::MountLayout::kCapsule)
        : pet_owner_of(actor) ? pet_part(*reference, kPetCapsule)
        : aoc::net::PlayerBody::at(*reference, aoc::net::PlayerBody::kCollisionCylinder);
    targets.push_back({capsule.ObjectId, capsule.ServerId, capsule.Randomizer});
    return true;
}

std::vector<GameServer::ZonePlayer> GameServer::zone_companions() {
    auto out = zone_pets();
    const auto mounts = zone_mounts();
    out.insert(out.end(), mounts.begin(), mounts.end());
    return out;
}

uint64_t GameServer::companion_effect_generation(uint64_t actor) const {
    const auto pet = pet_effects_.generation(actor);
    return pet ? pet : mount_effects_.generation(actor);
}

bool GameServer::friendly_recipient(const aoc::abilities::AbilityDefinition& ability,
        const aoc::abilities::EffectHit& hit, const aoc::world::HitCandidate& candidate, uint64_t actor) {
    return mount_owner_of(actor) ? aoc::combat::friendly_mount_target(ability, hit, candidate)
        : aoc::combat::friendly_hit_target(ability, hit, candidate);
}

void GameServer::confirm_companion_heal(const std::string& caster, uint64_t actor,
                                             const HitRecords& records, float amount) {
    if (mount_owner_of(actor)) confirm_mount_heal(caster, actor, records, amount);
    else confirm_pet_heal(caster, actor, records, amount);
}

void GameServer::confirm_mount_heal(const std::string& caster, uint64_t actor,
                                         const HitRecords& records, float amount) {
    const auto healer = character_states_.snapshot(caster);
    const auto owner = mount_owner_of(actor);
    const auto* rider = owner ? clients_.find(*owner) : nullptr;
    const auto creature = aoc::world::npc_owner_actor(caster);
    if ((!healer && !creature) || !rider || !rider->active_mount
        || (!records.moves_nothing && !(amount > 0) && !(records.requested_health.value_or(0) > 0))) return;
    const auto& mount = *rider->active_mount;
    auto confirmed = records;
    if (!confirmed.actor_instigator) confirmed.actor_instigator = creature.value_or(character_actor(caster));
    const auto& rule = creature_ai().guards;
    const auto radius = std::max(0.0, rule.third_party_radius_cm);
    for (auto& [key, viewer] : clients_) {
        if (viewer.bot || viewer.phase < ClientState::CONNECTED || !viewer.position_current) continue;
        if (key != caster && key != *owner) {
            const auto& where = *viewer.position_current;
            const double dx = where[0] - mount.where[0], dy = where[1] - mount.where[1], dz = where[2] - mount.where[2];
            if (!rule.third_party_hits || dx * dx + dy * dy + dz * dz > radius * radius) continue;
        }
        const auto body = mount_actor_reference(key, actor);
        if (!body) continue;
        auto shown = confirmed;
        if (!hit_source_for_viewer(caster, viewer, shown)) continue;
        send_hit_confirmation(viewer, viewer.addr, key, shown, *body,
            {mount.where[0], mount.where[1], mount.where[2]}, amount, amount,
            *owner + " mount", static_cast<int32_t>(std::lround(amount)));
    }
}

void GameServer::tell_heal_viewers(const std::string& caster, uint64_t target,
        const HitRecords& records, const std::array<double, 3>& at, float restored) {
    const auto healer = character_states_.snapshot(caster);
    const auto creature = aoc::world::npc_owner_actor(caster);
    if (!healer && !creature) return;
    const auto& rule = creature_ai().guards;
    const auto radius = std::max(0.0, rule.third_party_radius_cm);
    auto confirmed = records;
    if (!confirmed.actor_instigator) confirmed.actor_instigator = creature.value_or(character_actor(caster));
    for (auto& [key, viewer] : clients_) {
        if (key == caster || viewer.bot || viewer.phase < ClientState::CONNECTED || !viewer.position_current) continue;
        const bool recipient = target == character_actor(key);
        const auto& where = *viewer.position_current;
        const double dx = where[0] - at[0], dy = where[1] - at[1], dz = where[2] - at[2];
        if (!recipient && (!rule.third_party_hits || dx * dx + dy * dy + dz * dz > radius * radius)) continue;
        auto body = combat_actor_reference(key, target);
        if (const auto* npc = npc_combat().find(target)) {
            if (!body || !npc->capsule_guid) continue;
            body = aoc::protocol::emit::FIntrepidNetworkGUID{npc->capsule_guid, npc->server_id, npc->randomizer};
        }
        if (!body) continue;
        // Each connection resolves the original healer and (for Beam) the
        // previous recipient. Its own pawn must never replace either one.
        // send_hit_confirmation rejects unavailable source/instigator views.
        auto shown = confirmed;
        if (!hit_source_for_viewer(caster, viewer, shown)) continue;
        send_hit_confirmation(viewer, viewer.addr, key, shown, *body, at,
            restored, restored, healer ? healer->identity.name : caster, static_cast<int32_t>(std::lround(restored)));
    }
}

bool GameServer::hit_source_for_viewer(const std::string& caster,
                                             const ClientState& viewer, HitRecords& records) {
    const auto* healer = records.actor_source ? clients_.find(caster) : nullptr;
    if (!healer) return true;
    for (const auto& [instance, actor] : healer->lingering_actor) {
        if (actor != records.actor_source) continue;
        const auto source = viewer.lingering_actor.find(instance);
        if (source == viewer.lingering_actor.end() || !viewer.lingering_shown.count(instance)) return false;
        records.actor_source = source->second;
        return true;
    }
    return true;  // canonical player/pet/owner sources retain their actor identity
}
