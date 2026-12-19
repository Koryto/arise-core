#include "net/game_server/game_server.h"  // first: winsock order on Windows
#include "world/dimensional_bolt.h"
#include "features/combat/data/unit_recipient.h"
#include "features/combat/data/friendly_hit_target.h"
#include "features/combat/data/step_to_target.h"
#include "net/npc/player_body.h"

#include <algorithm>
#include <utility>

namespace {

// A huntable creature (`NpcCombatant::untouchable`) standing alive: what an ability that only steps its caster to its
// target (`aoc::combat::steps_to_cast_target`: Shadowstep) may name although nothing may strike it (#1636).
bool steppable_huntable(const aoc::world::NpcCombatant* npc) { return npc && npc->untouchable && npc->alive(); }

}  // namespace

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GameServer::hit_target_primitive(
    const std::string& viewer_key, uint64_t actor) {
    const auto* viewer = clients_.find(viewer_key);
    if (!viewer || !actor) return std::nullopt;
    if (const auto* npc = npc_combat().find(actor)) {
        if (!npc->capsule_guid || !watching(*viewer, *npc)) return std::nullopt;
        return aoc::protocol::emit::FIntrepidNetworkGUID{npc->capsule_guid, npc->server_id, npc->randomizer};
    }
    if (const auto owner = pet_owner_of(actor)) {
        const auto* client = clients_.find(*owner);
        if (!client || !client->active_pet || !pet_effects_.generation(actor)) return std::nullopt;
        if (*owner != viewer_key) {
            const auto view = viewer->pet_actor_views.find(actor);
            if (view == viewer->pet_actor_views.end() || !view->second.known(pet_effects_.generation(actor)))
                return std::nullopt;
        }
        return pet_part(client->active_pet->actor, kPetCapsule);
    }
    // A mount the viewer was shown (its owner's own, or one the owner's open view carries): its capsule.
    if (mount_owner_of(actor)) {
        const auto mount = mount_actor_reference(viewer_key, actor);
        return mount ? std::optional(mount_part(*mount, kMountCapsule)) : std::nullopt;
    }
    const auto character = character_effects_.character_of(actor);
    const auto* body = character ? remote_players_.body_of(*character) : nullptr;
    if (!body) return std::nullopt;
    const auto open = viewer->remote_player_views.find(body->ObjectId);
    if (open == viewer->remote_player_views.end() || !open->second.opened) return std::nullopt;
    // PlayerBody::build_open exports this named CollisionCylinder. The
    // existing Mystic heal target uses the same successful body export
    // (game_server_inventory.cpp, P284); a bare pawn is not a primitive.
    return aoc::net::PlayerBody::at(*body, aoc::net::PlayerBody::kCollisionCylinder);
}

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GameServer::resolve_trigger_target(
    const ClientState& cs, const std::string& client_key,
    const std::vector<aoc::protocol::emit::FIntrepidNetworkGUID>& targets) {
    using Guid = aoc::protocol::emit::FIntrepidNetworkGUID;
    const auto same = [](const Guid& a, const Guid& b) {
        return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
    };
    const auto own_ref = pawn_reference(client_key);
    const Guid own_pawn{own_ref.object_id, own_ref.server_id, own_ref.randomizer};
    const auto own_cap_ref = cast_target_capsules_.find_own_capsule(client_key);
    const std::optional<Guid> own_capsule = own_cap_ref
        ? std::optional<Guid>{Guid{own_cap_ref->object_id, own_cap_ref->server_id, own_cap_ref->randomizer}}
        : std::nullopt;
    for (const auto& target : targets) {
        if (!target.is_valid()) continue;
        // 1. Own pawn or own exported CollisionCylinder (self raid-frame mouseover).
        if ((own_pawn.is_valid() && same(target, own_pawn))
            || (own_capsule && same(target, *own_capsule)))
            return own_pawn;
        // 2. Watching NPC actor or its capsule: looked up by the object id. Walking every creature of the world and asking
        // `watching` of each was 35 % of the combat thread at 131 players (one walk per target of every ability, live 2026-11-22). Asked
        // before the players' bodies: a creature is the usual target, and the walk over this connection's player views is not O(1).
        if (const auto* npc = npc_combat().find_by_object(target.ObjectId);
            npc && target.ServerId == npc->server_id && target.Randomizer == npc->randomizer && watching(cs, *npc))
            return Guid{npc->actor_guid, npc->server_id, npc->randomizer};
        // 3. Open remote player body or its CollisionCylinder (`PlayerBody::components`).
        for (const auto& [body_id, view] : cs.remote_player_views) {
            if (!view.opened) continue;
            const auto character = remote_players_.character_at(body_id);
            const auto* body = character ? remote_players_.body_of(*character) : nullptr;
            if (!body || target.ServerId != body->ServerId || target.Randomizer != body->Randomizer) continue;
            if (target.ObjectId == body->ObjectId
                || target.ObjectId == body->ObjectId + aoc::net::PlayerBody::kCollisionCylinder)
                return *body;
        }
        // 4. Open pet actor or its capsule.
        for (const auto& pet : zone_pets()) {
            const auto owner = pet_owner_of(pet.actor);
            const auto* owner_client = owner ? clients_.find(*owner) : nullptr;
            const auto generation = pet_effects_.generation(pet.actor);
            if (!owner_client || !owner_client->active_pet || !generation) continue;
            if (*owner != client_key) {
                const auto view = cs.pet_actor_views.find(pet.actor);
                if (view == cs.pet_actor_views.end() || !view->second.known(generation)) continue;
            }
            const auto& pet_guid = owner_client->active_pet->actor;
            if (same(target, pet_guid) || same(target, pet_part(pet_guid, kPetCapsule)))
                return pet_guid;
        }
        // 5. Open mount actor, capsule, or mesh.
        for (const auto& mount : zone_mounts()) {
            const auto ref = mount_actor_reference(client_key, mount.actor);
            if (!ref) continue;
            if (same(target, *ref) || same(target, mount_part(*ref, kMountCapsule))
                || same(target, mount_part(*ref, kMountMesh)))
                return *ref;
        }
        // 6. A part of a ship this connection holds whole: its hull (docs/boats.md 4.15). The ship actor itself is step 2's.
        if (const auto hull = ship_hull_for_target(cs, target)) return hull;
    }
    return std::nullopt;
}

void GameServer::bind_hit_history(const ClientState& cs, const ClientState::PendingHit& hit,
    aoc::world::EffectUse& use) {
    use.ability_hit_count = {};
    const auto history = cs.hit_tallies.find({hit.ability_id, hit.instance});
    if (history == cs.hit_tallies.end()) return;
    std::map<uint64_t, int> totals;
    for (const auto& [record, tally] : history->second) totals.emplace(record, tally.total);
    use.ability_hit_count = [totals = std::move(totals)](uint64_t record) -> std::optional<int> {
        const auto found = totals.find(record);
        return found == totals.end() ? 0 : found->second;
    };
}

void GameServer::prune_hit_tallies(ClientState& cs) {
    for (auto history = cs.hit_tallies.begin(); history != cs.hit_tallies.end();) {
        const auto [ability, instance] = history->first;
        const auto belongs = [&](const auto& pending) {
            return pending.ability_id == ability && pending.instance == instance;
        };
        const bool live = cs.last_trigger_live && cs.last_trigger_ability == ability
            && cs.last_trigger_instance == instance;
        if (live || aoc::abilities::receipt_of(cs.use_receipts, ability, instance)
            || std::any_of(cs.pending_hits.begin(), cs.pending_hits.end(), belongs)
            || std::any_of(cs.pending_sweeps.begin(), cs.pending_sweeps.end(), belongs)) ++history;
        else history = cs.hit_tallies.erase(history);
    }
}

std::optional<GameServer::HitRecipient> GameServer::hit_recipient_of(
    const ClientState& cs, const std::string& key, uint64_t actor, std::optional<bool> pvp_force, bool step_only,
    bool targeted) {
    // Resolve RemotePlayers body aliases (e.g. from `resolve_trigger_target` or `active_target`) to
    // the seated character's canonical effect actor before checking liveness.
    if (!effect_world_.alive(actor)) {
        if (const auto character = remote_players_.character_at(actor)) {
            if (const auto owner = caster_of(*character)) actor = character_actor(*owner);
        }
    }
    // Alive first: it says the actor is held as well (CompositeEffectWorld::alive), and costs no view. The view is built
    // once, for a recipient that is one. A huntable answers not alive there (`NpcCombatWorld::alive` is `attackable`);
    // a use that only steps to it asks its own body's life instead.
    if (!effect_world_.alive(actor) && !(step_only && steppable_huntable(npc_combat().find(actor)))) return std::nullopt;
    const auto body = combat_sight_body(actor);
    if (!body) return std::nullopt;
    const auto view = effect_world_.view(actor);
    if (!view) return std::nullopt;
    HitRecipient target{actor, body->centre, 0, {}, *view};
    target.candidate.alive = true;
    target.candidate.is_source = actor == character_actor(key);
    if (target.candidate.is_source) {
        target.candidate.player = true;
        target.facing_deg = cs.facing_deg;
        return target;
    }
    const auto permissions = pair_permissions(cs.char_id, actor, false, pvp_force, targeted);
    if (!permissions) return std::nullopt;
    target.candidate.permissions = *permissions;
    if (const auto character = character_effects_.character_of(actor)) {
        const auto owner = caster_of(*character);
        const auto* client = owner ? clients_.find(*owner) : nullptr;
        if (!client) return std::nullopt;
        target.candidate.player = true;
        target.candidate.party = shares_party(cs, key, {*owner, *character, actor});
        target.facing_deg = client->facing_deg;
    } else if (const auto owner = pet_owner_of(actor)) {
        const auto* client = clients_.find(*owner);
        if (!client || !client->active_pet || !pet_effects_.generation(actor)) return std::nullopt;
        target.candidate.party = shares_party(cs, key, {*owner, client->char_id, character_actor(*owner)});
        target.facing_deg = client->active_pet->facing;
    } else if (const auto owner = mount_owner_of(actor)) {
        const auto* client = clients_.find(*owner);
        if (!client || !client->active_mount || !mount_effects_.generation(actor)) return std::nullopt;
        target.candidate.party = shares_party(cs, key, {*owner, client->char_id, character_actor(*owner)});
        target.facing_deg = client->active_mount->facing;
    } else if (const auto* npc = npc_combat().find(actor)) {
        // A huntable may be stepped to (Shadowstep, #1636), never struck: a hit queued on it anyway is dropped in
        // `land_hit` as untouchable.
        if (npc->untouchable && !step_only) return std::nullopt;
        target.candidate.party = bots_.in_party(npc->id);
        target.facing_deg = npc_facing(*npc);
    } else return std::nullopt;
    return target;
}

std::optional<GameServer::HitRecipient> GameServer::unit_use_recipient(
    ClientState& cs, const std::string& key, const aoc::abilities::AbilityDefinition& definition,
    const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& trigger_target) {
    const auto& targeting = targeting_catalog();
    if (targeting.aim_mode(definition.id) != "unit"
        || targeting.target_requirement(definition.id) != "Always" || !cs.position_current) return std::nullopt;
    const auto self = hit_recipient_of(cs, key, character_actor(key));
    if (!self) return std::nullopt;
    const auto mask = targeting.applicable_targets(definition.id);
    if (!mask) return std::nullopt;
    const auto& effective_trigger = trigger_target && trigger_target->is_valid()
        ? trigger_target : cs.trigger_target_override;
    std::optional<HitRecipient> selected;
    if ((*mask & (aoc::world::affected_target::kAlly | aoc::world::affected_target::kParty
                  | aoc::world::affected_target::kRaid | aoc::world::affected_target::kEventParticipant)) && !(*mask & aoc::world::affected_target::kEnemy)) {
        // The reviewed friendly selector already resolves player aliases,
        // observed creatures and live pet bodies with type/life checks. The
        // raw choice selects cancel before admission asks animated-use range.
        const auto hit = aoc::abilities::hit_record_id_for(definition.id, 1, ability_hits());
        const bool swap_override = trigger_target && trigger_target->is_valid()
            && &trigger_target != &cs.trigger_target_override;
        auto saved_override = swap_override ? cs.trigger_target_override : std::nullopt;
        if (swap_override) cs.trigger_target_override = trigger_target;
        const auto friendly = selected_friendly_target(cs, key, definition.id, hit, false);
        if (swap_override) cs.trigger_target_override = std::move(saved_override);
        if (friendly)
            selected = hit_recipient_of(cs, key, friendly->actor);
    } else {
        const auto& aimed = effective_trigger && effective_trigger->is_valid()
            ? *effective_trigger : (cs.active_target.is_valid() ? cs.active_target : cs.defensive_target);
        if (aimed.is_valid()) {
            uint64_t actor = aimed.ObjectId;
            // The bolt's first press with the own pet selected goes to the creature the pet fights
            // (world/dimensional_bolt.h `bolt_victim`); refused here, the press did nothing "while your pet was selected".
            if (definition.id == aoc::world::kDimensionalBolt && cs.active_pet)
                actor = aoc::world::bolt_victim(actor, cs.active_pet->actor.ObjectId, cs.active_pet->orders.target);
            const auto own = pawn_reference(key);
            if (actor == own.object_id && aimed.ServerId == own.server_id && aimed.Randomizer == own.randomizer) {
                actor = character_actor(key);
            } else if (const auto character = remote_players_.character_at(actor)) {
                const auto owner = caster_of(*character);
                actor = owner ? character_actor(*owner) : 0;
            }
            const auto* npc = npc_combat().find(actor);
            if (npc && !npc_observed(cs, actor)) return std::nullopt;
            if (pet_owner_of(actor) && !combat_actor_reference(key, actor)) return std::nullopt;
            if (mount_owner_of(actor) && !mount_actor_reference(key, actor)) return std::nullopt;
            if (actor) selected = hit_recipient_of(cs, key, actor, std::nullopt,
                aoc::combat::steps_to_cast_target(definition.name));
        }
    }
    const auto choice = aoc::abilities::unit_recipient(mask, targeting.fallback_target(definition.id),
        selected ? &selected->candidate : nullptr, self->candidate);
    if (choice == aoc::abilities::UnitRecipient::Selected) return selected;
    if (choice == aoc::abilities::UnitRecipient::Self) return self;
    return std::nullopt;
}

aoc::abilities::MontageChoiceResult GameServer::select_instant_use_choice(
    ClientState& cs, const std::string& key, const aoc::world::CharacterSnapshot& state,
    const aoc::abilities::AbilityDefinition& definition, const HitRecipient* recipient) {
    const auto& choices = catalogs_.montage_choices(config_.design_directory);
    // Animated variants retain the existing validated client animation
    // selection. This resolver adds the choices that have no montage.
    if (!choices.has_instant(definition.name, definition.id)) return {};
    const bool unit = targeting_catalog().aim_mode(definition.id) == "unit";
    if (unit && targeting_catalog().target_requirement(definition.id) != "Always") return {};
    const auto resolved = unit && !recipient ? unit_use_recipient(cs, key, definition) : std::nullopt;
    if (unit && !recipient) recipient = resolved ? &*resolved : nullptr;
    if (unit && !recipient) return {nullptr, true, true};
    const auto actor = recipient ? recipient->actor : character_actor(key);
    const auto now = aoc::world::EffectClock::now();
    auto use = effects().use_of(state, 1.0f, actor == character_actor(key));
    use.owner_key = key;
    use.target_is_instigator = actor == character_actor(key);
    use.caster_at = cs.position_current;
    use.target_at = recipient ? std::optional{recipient->at} : cs.position_current;
    use.target_facing_deg = recipient ? recipient->facing_deg : cs.facing_deg;
    use.target_candidate = recipient ? recipient->candidate : aoc::world::HitCandidate{};
    if (!recipient) {
        use.target_candidate->is_source = true;
        use.target_candidate->player = true;
        use.target_candidate->alive = !state.dead;
    }
    return choices.select(definition.name, [&](const std::string& expression) {
        return effects().number_of(expression, actor, now, definition.name + " montage choice", &use);
    }, definition.id);
}

const aoc::abilities::MontageChoice* GameServer::instant_use_choice(const std::string& key,
    const aoc::abilities::AbilityDefinition& definition) {
    const auto* client = clients_.find(key);
    if (!client) return nullptr;
    if (client->pending_use_choice && client->pending_use_choice->ability == definition.id)
        return aoc::abilities::instant_montage(&client->pending_use_choice->choice);
    if (client->last_trigger_ability != definition.id) return nullptr;
    return aoc::abilities::instant_montage(aoc::abilities::receipt_use_choice(
        client->use_receipts, definition.id, client->last_trigger_instance));
}

const aoc::abilities::MontageChoice* GameServer::instant_use_choice(const std::string& key,
    const aoc::abilities::AbilityDefinition& definition, int32_t instance) {
    const auto* client = clients_.find(key);
    return !client ? nullptr : aoc::abilities::instant_montage(
        aoc::abilities::admitted_use_choice(client->pending_use_choice, client->use_receipts, definition.id, instance));
}

bool GameServer::freeze_admitted_use(ClientState& cs, const aoc::abilities::AbilityDefinition& definition,
    int32_t instance, const aoc::abilities::MontageChoiceResult& choice, const HitRecipient* recipient) {
    std::optional<aoc::abilities::AdmittedUnitRecipient> unit;
    if (recipient) {
        const auto generation = pet_effects_.generation(recipient->actor);
        unit = aoc::abilities::AdmittedUnitRecipient{recipient->actor,
            generation ? std::optional<uint64_t>(generation) : std::nullopt};
    }
    return aoc::abilities::freeze_use_choice(cs.pending_use_choice, definition.id, instance, choice, unit);
}

std::optional<GameServer::HitRecipient> GameServer::admitted_hit_recipient(
    const ClientState& cs, const std::string& key, uint64_t ability, int32_t instance) {
    const auto* choice = aoc::abilities::admitted_use_choice(cs.pending_use_choice, cs.use_receipts, ability, instance);
    if (!choice || !choice->recipient) return std::nullopt;
    const auto& frozen = *choice->recipient;
    const auto generation = pet_effects_.generation(frozen.actor);
    const auto* definition = ability_catalog().find(ability);
    const bool step_only = definition && aoc::combat::steps_to_cast_target(definition->name);
    const bool live = effect_world_.alive(frozen.actor)
        || (step_only && steppable_huntable(npc_combat().find(frozen.actor)));
    if (!aoc::abilities::admitted_recipient_live(frozen, live,
            generation ? std::optional<uint64_t>(generation) : std::nullopt)) return std::nullopt;
    auto recipient = hit_recipient_of(cs, key, frozen.actor, std::nullopt, step_only);
    const auto mask = targeting_catalog().applicable_targets(ability);
    // Revalidate the original actor. An invalidated old recipient never
    // falls back to self or to whoever is selected now.
    if (!recipient || !mask || !aoc::world::hit_is_for(static_cast<uint8_t>(*mask), 0,
            aoc::world::applicable_life_state::kAlive, recipient->candidate)) return std::nullopt;
    return recipient;
}

bool GameServer::friendly_hit_admitted(ClientState& cs, const std::string& key,
    const std::optional<aoc::world::CharacterSnapshot>& state, const ClientState::PendingHit& hit,
    uint64_t record_id) {
    const auto* definition = ability_catalog().find(hit.ability_id);
    if (!definition) return false;
    const auto* record = effect_records().hit_by_id(record_id);
    const auto recipient = hit_recipient_of(cs, key, hit.target);
    if (!record || !record->applicable_types || !record->life_states || !recipient
        || (hit.pet_generation && !queued_pet_valid(hit))) return false;
    if (mount_owner_of(hit.target) && !aoc::world::hit_applies_to_mount(*record->applicable_types)) return false;
    if (!aoc::world::hit_is_for(record->targets, *record->applicable_types, *record->life_states,
                              recipient->candidate)) return false;
    if (hit.helped && !aoc::combat::friendly_hit_target(*definition, *record, recipient->candidate)) return false;
    if (targeting_catalog().aim_mode(hit.ability_id) == "unit" && !hit.admitted_instant
        && !recipient->candidate.is_source) {
        if (const auto* npc = npc_combat().find(hit.target)) {
            if (!target_in_reach(cs, hit.ability_id, *npc)) return false;
        } else {
            aoc::world::NpcCombatant body;
            body.x = recipient->at[0]; body.y = recipient->at[1]; body.z = recipient->at[2];
            body.body_radius_cm = aoc::world::kDefaultNpcBodyRadiusCm;
            if (const auto owner = pet_owner_of(hit.target)) {
                const auto* client = clients_.find(*owner);
                if (!client || !client->active_pet) return false;
                auto dimensions = std::make_shared<aoc::world::MonsterDefinition>();
                dimensions->standing_height_cm = client->active_pet->standing_cm;
                body.monster_definition = std::move(dimensions);
            }
            if (!target_in_reach(cs, hit.ability_id, body)) return false;
        }
    }
    return direct_hit_in_sight(cs, key, hit, hit.target)
        && hit_admitted(cs, key, state, hit, record_id);
}
