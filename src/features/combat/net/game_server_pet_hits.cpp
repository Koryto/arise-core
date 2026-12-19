#include "net/game_server/game_server.h"  // first: winsock order on Windows
#include "abilities/summoner_bond.h"
#include "features/combat/net/companion_effect_defense.h"
#include "features/combat/net/native_field_hit.h"
#include "features/combat/net/hit_pricing.h"
#include "abilities/guard_block.h"
#include "features/combat/data/brace_redirect.h"
#include "features/combat/data/hostile_hit_target.h"
#include "features/combat/data/item_hit_tags.h"
#include "world/npc_teleport.h"
#include "world/npc_effect_owner.h"
#include "world/pet_kit.h"

#include <algorithm>
#include <cmath>
#include <memory>

std::vector<aoc::world::StatusEffect> GameServer::pet_redirect_effects(const std::string& owner_key, uint64_t actor,
    std::chrono::steady_clock::time_point now) {
    auto effects = pet_effects_.held_effects(actor);
    std::erase_if(effects, [&](const auto& effect) {
        return effect.removed || (effect.expires.time_since_epoch().count() && effect.expires <= now);
    });
    const auto* client = clients_.find(owner_key);
    const auto* bond = effect_records().find(aoc::abilities::kSummonerBondPet);
    if (!client || !client->active_pet || client->active_pet->actor.ObjectId != actor || !bond) return effects;
    const auto standing = aoc::abilities::standing_kit_effects(client->active_pet->kit_effects,
                                                               client->active_pet->kit_effect_until, now);
    if (std::find(standing.begin(), standing.end(), bond->id) == standing.end()) return effects;
    aoc::world::StatusEffect shared;
    shared.name = std::string(aoc::abilities::kSummonerBondPet);
    shared.record = bond->id;
    shared.instigator = owner_key;
    effects.push_back(std::move(shared));
    return effects;
}

std::optional<aoc::combat::NativeHitTarget> GameServer::land_redirect_on_pet(const std::string& owner_key, const aoc::abilities::RedirectTransferInfo& transfer,
    double share_amount, const std::string& struck_name, uint64_t striker, const aoc::world::ReactionEvent& blow) {
    auto* const client = clients_.find(owner_key);
    if (!client || !client->active_pet) return std::nullopt;
    auto& pet = *client->active_pet;
    if (!(pet.pools.health > 0)) return std::nullopt;
    const auto actor = pet.actor.ObjectId;
    const auto generation = pet_effects_.generation(actor);
    aoc::combat::NativeHitTarget target;
    target.actor = actor;
    target.valid = true;
    target.view = effect_world_.view(actor);
    const auto share = static_cast<float>(share_amount);
    // The share is the blow's own hit with Redirect appended (retail keeps the hit). Identity only:
    // strike_pet_pools sets Health and ORs the lethal flags (the held shields judge lethal), and the
    // blow's targets and stat mods are not copied.
    aoc::world::ReactionEvent event;
    event.hit_record = blow.hit_record;
    event.hit_name = blow.hit_name;
    event.tags = blow.tags;
    event.source_type = blow.source_type;
    event.source_record = blow.source_record;
    event.hit_flags = aoc::abilities::redirect_share_flags(false);
    event.stat_mods = {{aoc::world::kHealthStat, -share}};
    const auto receipt = strike_pet_pools(*client, share, striker, std::move(event));
    target.flags = static_cast<uint8_t>(aoc::abilities::redirect_share_flags(false)
        | aoc::abilities::creature_blow_flags(receipt.would_kill));
    target.stat_mods = {{aoc::world::kHealthStat, -share}};
    target.effective_stat_mods = {{aoc::world::kHealthStat, -receipt.health_damage}};
    if (!client->active_pet || client->active_pet->actor.ObjectId != actor
        || pet_effects_.generation(actor) != generation) return target;
    const auto& living = *client->active_pet;
    spdlog::info("[Pet] {} redirects {:g} damage from {} to {} ({:.0f} of {:.0f} left)", transfer.redirect_name,
                 share_amount, struck_name, living.name, living.pools.health, living.pools.max_health);
    send_pet_pools(*client, owner_key);
    put_away_spent_pet(*client, owner_key, transfer.redirect_name);
    return target;
}

double GameServer::pet_incoming_damage(ClientState& cs, const aoc::world::NpcCombatant& npc,
                                           double dealt, const HitRecords& records, bool native_damage) {
    if (!cs.active_pet || !(dealt > 0)) return dealt;
    const auto& pet = *cs.active_pet;
    if (!(pet.pools.health > 0)) return dealt;
    const auto now = aoc::world::EffectClock::now();
    const auto* hit = effect_records().hit_by_id(records.hit);
    ensure_stat_design();
    const auto* sheet = stat_design_ ? npc_attacker_sheet(npc) : nullptr;
    static const std::vector<std::string> kNoTags;
    auto school = aoc::abilities::npc_hit_school(hit ? hit->tags : kNoTags,
        sheet ? sheet->physical.power : 0, sheet ? sheet->magical.power : 0).defence;
    if (!creature_ai().damage.school_by_element && sheet)
        school = sheet->magical.power >= sheet->physical.power
            ? aoc::abilities::NpcSchool::Magical : aoc::abilities::NpcSchool::Physical;
    // DefensiveScalingSwap changes the owner's borrowed defenses. This
    // pet's own effect mitigation still belongs to the incoming hit's school,
    // as the existing Shielding Flare path in npc_attacks.inl already does.
    const auto mitigated = native_damage ? dealt
        : pet_effects_.mitigated_damage(pet.actor.ObjectId, dealt,
            school == aoc::abilities::NpcSchool::Magical, now);

    // Reuse the character redirect rules with the actual pet's pools and
    // effects. Empty target_key keeps the owner's character out of this
    // health path. Snapshot storage stays off the Windows thread stack.
    auto struck = std::make_unique<aoc::world::CharacterSnapshot>();
    struck->identity.id = aoc::world::npc_owner_key(pet.actor.ObjectId);
    struck->identity.name = pet.name;
    struck->health = {pet.pools.health, pet.pools.max_health};
    struck->mana = {pet.pools.mana, pet.pools.max_mana};
    struck->status_effects = pet_redirect_effects(pet_owner_of(pet.actor.ObjectId).value_or(std::string{}),
                                                  pet.actor.ObjectId, now);
    aoc::world::ReactionEvent event;
    event.hit_record = records.hit;
    event.source_record = records.source;
    event.source_type = records.source_type;
    if (hit) {
        event.hit_name = hit->name;
        event.tags = hit->tags;
    }
    event.hit_flags = records.heal_flags;
    event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(mitigated)}};
    // Shared redirects notify the actual recipients. The existing
    // companion defense path then spends the combined shields exactly once.
    return process_damage_redirects({}, *struck, mitigated, event, npc.actor_guid).amount;
}

std::optional<GameServer::EffectDamage> GameServer::native_field_damage(
    const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied, uint64_t actor,
    const aoc::world::CharacterSnapshot&, const aoc::world::EffectUse& use,
    std::chrono::steady_clock::time_point now, double level_factor, std::optional<size_t> targets) {
    const auto* hit = effect_records().hit(applied.hit);
    const auto* magnitude = effect_records().magnitude(applied.damage);
    const auto view = effect_world_.view(actor);
    ensure_stat_design();
    if (!hit || !magnitude || !view || !stat_design_) return std::nullopt;
    aoc::world::ReactionEvent event;
    event.hit_record = hit->id;
    event.hit_name = hit->name;
    event.tags = hit->tags;
    event.source_type = aoc::abilities::kAbilityRecordType;
    event.source_record = use.consumed_ability;
    if (targets) event.num_targets = static_cast<int>(*targets);
    const auto character = character_effects_.character_of(actor);
    const auto target_key = character ? caster_of(*character) : std::nullopt;
    const auto* target_client = target_key ? clients_.find(*target_key) : nullptr;
    // The Source of a field's hit is the zone actor: the zone's own position and radius 0
    // (docs/guard-arc-native.md). Facing is the actor yaw standing in for native's mesh rotation.
    const bool in_arc = !target_client || !target_client->position_current
        || aoc::abilities::guard_in_arc(target_client->facing_deg,
            *target_client->position_current, {tick.x, tick.y, tick.z}, 0.0);
    if (target_client && in_arc && (hit->targets & aoc::world::affected_target::kEnemy)
        && aoc::abilities::guard_blocks(target_client->drains))
        event.hit_flags = aoc::protocol::emit::kHitBlock | aoc::protocol::emit::kHitActiveBlock;
    // Full DamageMod already reads both actors' levels; applying the old
    // caller's level factor again would charge that penalty twice.
    (void)level_factor;
    return aoc::net::native_field_hit(effects(), *hit, *magnitude, actor, use, now, std::move(event));
}

void GameServer::confirm_field_miss(const aoc::world::ZoneTick& tick,
    const aoc::abilities::LingeringHit& applied, uint64_t actor) {
    const auto caster_key = caster_of(tick.owner);
    const auto body = combat_sight_body(actor);
    if (!caster_key || !body) return;
    const auto caster = character_actor(*caster_key);
    auto records = zone_records(tick, applied);
    records.actor_instigator = caster;
    records.moves_nothing = true;
    records.heal_flags = aoc::protocol::emit::kHitMiss;
    records.requested_health.reset();
    records.predicted = false;
    for (auto& [key, viewer] : clients_) {
        if (viewer.phase < ClientState::CONNECTED || !combat_actor_reference(key, caster)) continue;
        const auto primitive = hit_target_primitive(key, actor);
        if (!primitive) continue;
        send_hit_confirmation(viewer, viewer.addr, key, records, *primitive, body->centre,
            0, 0, applied.hit, 0);
    }
}

bool GameServer::land_field_on_pet(const aoc::world::ZoneTick& tick,
    const aoc::abilities::LingeringHit& applied, uint64_t actor, const std::string& caster_key,
    const aoc::world::CharacterSnapshot& caster, const aoc::world::EffectUse& use,
    std::chrono::steady_clock::time_point now, std::optional<size_t> targets) {
    const auto owner = pet_owner_of(actor);
    auto* client = owner ? clients_.find(*owner) : nullptr;
    const auto* hit = effect_records().hit(applied.hit);
    if (!client || !client->active_pet || !hit) return false;
    auto current_use = use;
    current_use.owner_key = caster_key;
    const auto priced = native_field_damage(tick, applied, actor, caster, current_use, now, 1, targets);
    if (!priced) return false;
    if (priced->heal_flags & aoc::protocol::emit::kHitMiss) {
        confirm_field_miss(tick, applied, actor);
        return false;
    }
    const double amount = priced->coefficient;
    auto records = zone_records(tick, applied);
    records.heal_flags = priced->heal_flags;
    records.actor_instigator = character_actor(caster_key);
    records.requested_health = -static_cast<float>(amount);
    records.predicted = false;
    aoc::world::ReactionEvent event;
    event.hit_record = hit->id; event.hit_name = hit->name; event.tags = hit->tags;
    event.source_record = records.source; event.source_type = records.source_type;
    event.landing_ability = tick.left_by; event.hit_flags = records.heal_flags;
    event.pvp_force = tick.pvp_force;
    if (targets) event.num_targets = static_cast<int>(*targets);
    return commit_pet_hit(caster_key, actor, amount, records, std::move(event));
}

bool GameServer::land_hit_on_pet(ClientState& cs, const sockaddr_in& addr, const std::string& caster_key,
    const std::optional<aoc::world::CharacterSnapshot>& caster, const ClientState::PendingHit& hit) {
    const auto owner = pet_owner_of(hit.target);
    const auto* ability = ability_catalog().find(hit.ability_id);
    if (!owner || !ability) return false;
    const bool item_hit = caster && aoc::combat::reviewed_item_hit(ability);
    auto* victim = clients_.find(*owner);
    const auto* record = effect_records().hit_by_id(hit_record_of(hit));
    const auto* magnitude = effect_records().magnitude(effect_records().magnitude_name(ability_records(hit).damage));
    const bool item_aware = record && record->critical && record->critical->uses_item_tags;
    const bool tagged = caster && record && aoc::abilities::npc_hit_school(record->tags,
        aoc::abilities::DamageMath::sheet_stat(*caster, aoc::world::kPhysicalPowerStat),
        aoc::abilities::DamageMath::sheet_stat(*caster, aoc::world::kMagicalPowerStat)).tagged;
    const bool native = caster && record && magnitude && magnitude->damages() && (tagged || item_aware);
    const auto recipient = hit_recipient_of(cs, caster_key, hit.target, hit.pvp_force, false, hit.targeted);
    auto body = pet_body(hit.target);
    // Each way out says which it was, as `land_hit`'s do for a creature.
    const auto gives_up = [&](const char* why) {
        spdlog::info("[Combat] {} of {} from {} does not land on pet {:#x}: {}", hit.shot + 1, hit.shots,
                     ability->name, hit.target, why);
        return true;
    };
    // Identity belongs to the queued use, including the pet lifetime. A
    // dismissed/replaced pet must never inherit a projectile already flying.
    if (!caster || caster->dead || !victim || !victim->active_pet || !queued_pet_valid(hit)
        || !record || !recipient || !body || !combat_actor_reference(caster_key, hit.target))
        return gives_up("the caster or the pet is gone");
    // Re-asked at the commit, not when the hit was queued: a flag may have come down while the shot was in the air.
    if (!aoc::world::selection_is_hostile(recipient->candidate.permissions, recipient->candidate.party))
        return gives_up("it may not be harmed");
    if (!aoc::combat::hostile_hit_target(ability, record, recipient->candidate,
            direct_hit_in_sight(cs, caster_key, hit, hit.target))
        || (hit.depth == 0 && !ability_hit_visible(cs, caster_key, hit.ability_id, hit_targeting_of(hit),
            hit.target, character_actor(caster_key))))
        return gives_up("it is not for this target, or is out of sight");
    if (!hit.weapon_admitted && !extra_passes(hit, record->id, caster, false, body->id, hit.target))
        return gives_up("its requirement");
    if (!hit_admitted(cs, caster_key, caster, hit, record->id)) return gives_up("its hit cap");
    if (locked_out(*caster, hit)) return gives_up("its own lockout stands");

    const auto now = aoc::world::EffectClock::now();
    const auto attacker = character_actor(caster_key);
    const auto summon_effect = victim->active_pet->effect_id;
    const auto generation = *hit.pet_generation;
    const auto pet_name = victim->active_pet->name;
    const auto before_effects = aoc::world::effect_names(effect_world_, hit.target);
    auto records = ability_records(hit);
    auto event = hit_event_of(hit, 0);
    double amount = 0;
    if (!hit.moves_nothing && !native) {
        // A blow as `land_hit` prices one on a creature: the amount queued on the pet's stand-in and the
        // striker's crit, then what the pet's own effects and the pair's Corruption take off it.
        const auto crit = roll_player_crit(*caster, *body, school_of_hit(record->id), record, hit.target);
        const auto blow = instigator_hit_mod_legacy_amount(*caster, caster_key, hit.target, records.damage,
            hit.damage * crit.multiplier);
        if (!blow) return gives_up("it could not be priced");
        const auto school = aoc::abilities::npc_hit_school(record->tags,
            aoc::abilities::DamageMath::sheet_stat(*caster, aoc::world::kPhysicalPowerStat),
            aoc::abilities::DamageMath::sheet_stat(*caster, aoc::world::kMagicalPowerStat));
        amount = pet_effects_.mitigated_damage(hit.target, *blow,
            school.defence == aoc::abilities::NpcSchool::Magical, now)
            * corruption_dampening_of(cs.char_id, victim->char_id);
        event.hit_flags = aoc::abilities::creature_blow_flags(false, crit.hit);
        records.heal_flags = *event.hit_flags;
    } else if (!hit.moves_nothing) {
        auto use = effects().use_of(*caster, hit.charge, false);
        bind_hit_history(cs, hit, use);
        use.reviewed_item_hit = item_hit;
        if (item_hit && hit.source_actor) use.target_is_source = hit.source_actor == hit.target;
        use.owner_key = caster_key;
        use.pvp_force = hit.pvp_force;
        use.caster_at = cs.position_current;
        use.target_at = recipient->at;
        use.target_facing_deg = recipient->facing_deg;
        use.target_candidate = recipient->candidate;
        const auto miss = effects().hit_roll(*record, hit.target, use, event, /*block=*/false, now);
        if (!miss) return gives_up("its miss roll could not be read");
        if (*miss) {
            auto missed = records;
            missed.moves_nothing = true;
            missed.heal_flags = aoc::protocol::emit::kHitMiss;
            missed.requested_health.reset();
            const auto pet_actor = victim->active_pet->actor;
            // Miss resolves before Block/Crit/DamageMod and never enters
            // the original hit's pool/effect commit. Its confirmation has no mods.
            for (auto& [key, viewer] : clients_) {
                const auto view = viewer.pet_actor_views.find(hit.target);
                if (key != *owner && (view == viewer.pet_actor_views.end() || !view->second.known(generation)))
                    continue;
                if (!combat_actor_reference(key, attacker)) continue;
                auto shown = missed;
                shown.actor_instigator = attacker;
                shown.predicted = key == caster_key && missed.predicted;
                send_hit_confirmation(viewer, viewer.addr, key, shown, pet_part(pet_actor, kPetCapsule),
                    recipient->at, 0, 0, pet_name, 0);
            }
            log_miss_event(cs, caster_key, hit.ability_id, pet_name, "miss roll");
            event.hit_flags = aoc::protocol::emit::kHitMiss;
            event.stat_mods.clear();
            event.effective_stat_mods.clear();
            applying_hit_groups_.add(caster_key, hit.ability_id, hit.instance, hit.shot,
                hit.projectile, event, hit.target);
            effects().owner_hits(caster_key, attacker, event, {hit.target}, /*defer_tank_courage=*/true);
            effects().applying_hit_reactions(caster_key, attacker, event, {hit.target},
                aoc::net::EffectEngine::HitReactionPhase::Settled);
            if (queued_pet_valid(hit))
                if (const auto origin = pet_body(hit.target))
                    recurse_landing(cs, addr, caster_key, caster, hit, *origin);
            return true;
        }
        const auto block = effects().hit_roll(*record, hit.target, use, event, /*block=*/true, now);
        if (!block) return gives_up("its block roll could not be read");
        uint8_t flags = *block ? aoc::protocol::emit::kHitBlock : 0;
        const auto critical = effects().native_damage_critical(*record, hit.target, use, now, {},
                                                              event.source_record, event.source_type);
        flags |= critical.flags;
        event.hit_flags = flags;
        records.heal_flags = flags;
        const auto priced = magnitude ? effects().native_damage_amount(*magnitude, hit.target, use, now, event)
                                      : std::nullopt;
        if (!priced) return gives_up("it could not be priced");
        amount = *priced;
    }
    event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(amount)}};

    const float health_before = victim->active_pet->pools.health;
    if (!commit_pet_hit(caster_key, hit.target, amount, records, event, &hit)) return true;
    victim = clients_.find(*owner);
    if (!victim || !victim->active_pet || victim->active_pet->actor.ObjectId != hit.target
        || pet_effects_.generation(hit.target) != generation) return true;
    const auto taken = std::max(0.0f, health_before - victim->active_pet->pools.health);
    const bool killed = !(victim->active_pet->pools.health > 0);

    // Effects/recursion still belong to a bare hit, and caster-facing
    // effects still apply when a damaging hit killed its recipient.
    const auto landing_now = aoc::world::EffectClock::now();
    land_effects(cs, addr, caster_key, caster, hit.target, hit.ability_id, record->id, hit.charge,
        0, /*requirement_passed=*/true, killed, {}, hit.pvp_force, true, nullptr, landing_now, false, hit.targeted);
    if (!killed && carried(hit)) land_carried_hits(cs, addr, caster_key, caster, hit, *body);
    trace_hit(caster_key, hit, pet_name, static_cast<int32_t>(std::lround(taken)), before_effects,
        aoc::world::effect_names(effect_world_, hit.target));
    if (hit.depth == 0 && !record->caps.any()) {
        auto& tally = cs.hit_tallies[{hit.ability_id, hit.instance}][record->id];
        ++tally.per_actor[hit.target];
        ++tally.total;
    }
    recurse_landing(cs, addr, caster_key, caster, hit, *body, landing_now);
    if (killed) {
        effects().owner_dies(aoc::world::npc_owner_key(hit.target), hit.target, attacker);
        if (pet_effects_.generation(hit.target) == generation) {
            pet_effects_.unbind(hit.target);
            take_pet_summon_off(*owner, summon_effect);
        }
        return true;
    }

    // Grapple's native TeleportId is separate from Charge's AddImpulse.
    // Reuse the proven InFrontOfInstigator script and pet movement codec;
    // restart its brain at the new location so a stale route cannot undo it.
    victim = clients_.find(*owner);
    if (aoc::world::teleports_in_front_of_instigator(record->id) && cs.position_current
        && queued_pet_valid(hit) && victim && victim->active_pet) {
        auto& living = *victim->active_pet;
        const auto& at = *cs.position_current;
        const aoc::world::TeleportAnchor anchor{at[0], at[1], at[2], cs.facing_deg,
            aoc::world::kPlayerCapsuleRadiusCm};
        const auto to = aoc::world::in_front_of_instigator(anchor, body->body_radius_cm,
            aoc::world::standing_height_of(body->monster_definition), terrain());
        living.where = {to.x_cm, to.y_cm, to.z_cm};
        living.facing = to.yaw_deg;
        living.go_to.reset();
        living.course = {};
        living.brain.emplace(aoc::world::NpcPoint{to.x_cm, to.y_cm, to.z_cm}, living.facing, pet_brain_config());
        living.run_sent = living.told_moving = false;
        send_on_mount_channel(*victim, *owner, living.channel, aoc::net::NpcEmitter::movement_update(
            to.x_cm, to.y_cm, to.z_cm, to.yaw_deg, 0, 0, 0, false, victim->movement_stamp(), 0));
    }
    for (auto& [key, viewer] : clients_) sync_pet_actor_views(viewer, key);
    return true;
}

bool GameServer::commit_pet_hit(const std::string& caster_key, uint64_t actor, double amount,
    HitRecords records, aoc::world::ReactionEvent event, const ClientState::PendingHit* source_hit) {
    const auto owner = pet_owner_of(actor);
    auto* victim = owner ? clients_.find(*owner) : nullptr;
    const auto generation = pet_effects_.generation(actor);
    if (!victim || !victim->active_pet || !generation || !pet_effects_.alive(actor)
        || !std::isfinite(amount) || amount < 0) return false;
    const auto attacker = character_actor(caster_key);
    const auto pet_actor = victim->active_pet->actor;
    const auto summon_effect = victim->active_pet->effect_id;
    const auto pet_name = victim->active_pet->name;
    const auto pet_at = victim->active_pet->where;
    const auto now = aoc::world::EffectClock::now();
    const auto current_pet = [&]() -> ClientState::ActivePet* {
        victim = clients_.find(*owner);
        if (!victim || !victim->active_pet || victim->active_pet->actor.ObjectId != actor
            || pet_effects_.generation(actor) != generation) return nullptr;
        return &*victim->active_pet;
    };
    auto before = std::make_unique<aoc::world::CharacterSnapshot>();
    before->identity.id = aoc::world::npc_owner_key(actor);
    before->identity.name = pet_name;
    before->health = {victim->active_pet->pools.health, victim->active_pet->pools.max_health};
    before->status_effects = pet_redirect_effects(*owner, actor, now);
    const auto source_state = character_states_.snapshot(caster_key);
    std::optional<aoc::net::HitPricingSource> native_source;
    if (source_state) {
        native_source.emplace();
        auto& source = *native_source;
        source.use = effects().use_of(*source_state, source_hit ? source_hit->charge : 1.0f, false);
        source.use.owner_key = caster_key;
        source.use.consumed_ability = event.landing_ability;
        source.use.reviewed_item_hit = aoc::combat::reviewed_item_hit(ability_catalog().find(event.landing_ability));
        source.use.pvp_force = event.pvp_force;
        if (const auto* caster = clients_.find(caster_key)) {
            if (source_hit) bind_hit_history(*caster, *source_hit, source.use);
            source.use.caster_at = caster->position_current;
        }
        source.event = event;
        source.instigator_actor = attacker;
        source.source_actor = source_hit && source_hit->source_actor ? source_hit->source_actor : attacker;
        source.hit_primary_actor = source_hit ? source_hit->hit_primary : 0;
    }
    const auto redirected = process_damage_redirects({}, *before, amount, event, attacker, false,
        native_source ? &*native_source : nullptr);
    if (!source_hit) event.num_targets += static_cast<int>(redirected.redirect_entries);
    auto* living = current_pet();
    if (!living || !(living->pools.health > 0)) return false;
    const float health_before = living->pools.health;
    const auto defended = records.moves_nothing ? std::optional<aoc::net::CompanionDamageResult>{}
        : aoc::net::apply_pet_effect_defenses(pet_effects_, effects(), living->pools, actor,
            static_cast<float>(redirected.amount), attacker, event, now);
    living = current_pet();
    if (!living) return false;
    if (!records.moves_nothing && !defended) {
        const auto rest = pet_effects_.absorb(actor, static_cast<float>(redirected.amount), now);
        living = current_pet();
        if (!living) return false;
        living->pools.health = std::max(0.0f, living->pools.health - rest);
    }
    // Defiant's callback can heal after its floor was applied. Effective
    // damage remains the loss recorded before that separate healing hit.
    const float taken = defended ? defended->health_damage : health_before - living->pools.health;
    const bool killed = !(living->pools.health > 0);
    const bool lethal = defended ? defended->would_kill : killed;
    event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0) | aoc::abilities::creature_blow_flags(lethal));
    event.stat_mods = {{aoc::world::kHealthStat, records.moves_nothing ? 0.0f : -static_cast<float>(redirected.amount)}};
    event.effective_stat_mods = {{aoc::world::kHealthStat, -taken}};
    event.target_views = {effect_world_.view(actor)};
    records.heal_flags = event.hit_flags.value_or(0);
    if (!records.moves_nothing && (!records.requested_health || redirected.amount != amount))
        records.requested_health = -static_cast<float>(redirected.amount);
    send_pet_pools(*victim, *owner);

    // The same confirmation codec and existing pet component identities as
    // a field hit. Resolve the attacking caster independently on each view.
    for (auto& [key, viewer] : clients_) {
        const bool own_view = key == *owner;
        const auto view = viewer.pet_actor_views.find(actor);
        if (!own_view && (view == viewer.pet_actor_views.end() || !view->second.known(generation))) continue;
        if (!combat_actor_reference(key, attacker)) continue;
        auto shown = records;
        if (!shown.actor_instigator) shown.actor_instigator = attacker;
        shown.predicted = key == caster_key && records.predicted;
        send_hit_confirmation(viewer, viewer.addr, key, shown, pet_part(pet_actor, kPetCapsule), pet_at,
            records.moves_nothing ? 0.0f : -static_cast<float>(redirected.amount), -taken, pet_name,
            static_cast<int32_t>(std::lround(redirected.amount)));
    }
    if (source_hit)
        applying_hit_groups_.add(caster_key, source_hit->ability_id, source_hit->instance,
            source_hit->shot, source_hit->projectile, event, actor, redirected.redirect_entries);
    effects().owner_hits(caster_key, attacker, event, {actor}, source_hit != nullptr);
    effects().applying_hit_reactions(caster_key, attacker, event, {actor}, source_hit
        ? aoc::net::EffectEngine::HitReactionPhase::Settled : aoc::net::EffectEngine::HitReactionPhase::Both);
    effects().settled_body_and_spirit_reactions(caster_key, attacker, actor, event);
    if ((!defended || !defended->incoming_notified) && current_pet())
        effects().owner_is_hit(aoc::world::npc_owner_key(actor), actor, event, attacker);

    if (!records.moves_nothing) {
        if (auto* living_after = current_pet(); living_after && living_after->pools.health > 0)
            brace_redirect_on_player(*victim, *owner, *living_after, caster_key, attacker,
                redirected.amount, records.source_type);
    }

    if (killed && !source_hit) {
        effects().owner_dies(aoc::world::npc_owner_key(actor), actor, attacker);
        if (pet_effects_.generation(actor) == generation) {
            pet_effects_.unbind(actor);
            take_pet_summon_off(*owner, summon_effect);
        }
    }
    return true;
}

void GameServer::brace_redirect_on_player(ClientState& owner_client, const std::string& owner_key,
    const ClientState::ActivePet& pet, const std::string& striker_key, uint64_t striker_actor,
    double requested_damage, uint64_t source_type) {
    // Brace's reflect (#1610, features/combat/data/brace_redirect.h): half the blow asked of the
    // braced pet goes back to the player that struck it, capped at the pet's own 2.5 x DamageMod
    // blow on that player. Never self-reflect, and tag the returned hit as a reaction
    // (`kReactionType` / `kBraceReflectReaction`) so two reflects never answer each other.
    if (striker_key == owner_key || !striker_actor || striker_actor == character_actor(owner_key)) return;
    const auto standing = aoc::abilities::standing_kit_effects(pet.kit_effects, pet.kit_effect_until,
        aoc::world::EffectClock::now());
    const bool braced = std::find(standing.begin(), standing.end(),
        aoc::world::kGuardianBraceEffect) != standing.end();
    if (!aoc::combat::brace_redirects(braced, requested_damage, source_type)) return;
    const auto* redirect = effect_records().hit_by_id(aoc::combat::kBraceRedirectHit);
    if (!redirect) return;
    auto* striker = clients_.find(striker_key);
    const auto striker_state = character_states_.snapshot(striker_key);
    const auto owner_state = character_states_.snapshot(owner_key);
    if (!striker || striker->phase < ClientState::CONNECTED || !striker_state || striker_state->dead
        || striker->player_death.shown_dead() || !owner_state
        || character_actor(striker_key) != striker_actor) return;
    if (striker->invulnerable) {
        spdlog::info("[Pet] {}'s Brace redirect on {} dropped under !god", pet.name, striker_key);
        return;
    }
    const auto permissions = pair_permissions(aoc::world::npc_owner_key(pet.actor.ObjectId),
        striker_actor, false, {}, true).value_or(0);
    if (!(permissions & aoc::world::combat_action::kHarm)) return;

    const aoc::abilities::EffectMagnitude* health = nullptr;
    for (const auto* magnitude : effect_records().moved_by(redirect->name))
        if (magnitude->stat == "Health" && magnitude->damages()) health = magnitude;
    const double max = health ? aoc::world::leading_number(health->amount()).value_or(0.0) : 0.0;
    const auto at = striker->position_current ? *striker->position_current : std::array<double, 3>{};
    const ZonePlayer foe{striker_key, striker->char_id, striker_actor, at[0], at[1], at[2]};
    const auto priced = pet_blow_on_player(pet, max, redirect->id, foe, *striker_state, aoc::combat::kBraceAbility);
    if (!priced || priced->unread) return;
    const auto owner_actor = character_actor(owner_key);
    const auto make_records = [&](bool missed) {
        return HitRecords{aoc::abilities::kReactionType, aoc::combat::kBraceReflectReaction,
            redirect->id, health ? health->id : 0, missed, false};
    };
    if (priced->roll.miss) {
        auto missed = make_records(true);
        missed.actor_instigator = owner_actor;
        send_hit_confirmation(*striker, striker->addr, striker_key, missed,
            player_guid(allocate_player_block(striker_key).pawn), at, 0, 0,
            striker_state->identity.name, 0, nullptr, aoc::protocol::emit::kHitMiss);
        effects().owner_evaded(striker_actor);
        return;
    }
    const double reflected = aoc::combat::brace_redirect_damage(requested_damage, priced->amount);
    if (!(reflected > 0)) return;
    const auto damage = aoc::world::pet_priced_damage(reflected);
    const double landed = damage * corruption_dampening_of(owner_client.char_id, striker->char_id);
    if (!(landed > 0)) return;
    const uint8_t flags = aoc::abilities::npc_hit_flags(priced->roll, false);
    aoc::world::ReactionEvent reflect_event;
    reflect_event.hit_record = redirect->id;
    reflect_event.hit_name = redirect->name;
    reflect_event.tags = redirect->tags;
    reflect_event.source_type = aoc::abilities::kReactionType;
    reflect_event.source_record = aoc::combat::kBraceReflectReaction;
    reflect_event.landing_ability = aoc::combat::kBraceAbility;
    reflect_event.hit_flags = flags;
    reflect_event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(landed)}};
    spdlog::info("[Pet] {}'s Brace sends {:.0f} of {}'s {:.0f} back at them (half the blow, at most {:.0f})",
                 pet.name, landed, striker_key, requested_damage, priced->amount);
    land_on_player(*striker, striker_key, striker_actor, *striker_state, landed, make_records(false),
        std::move(reflect_event), owner_actor, owner_state->identity.name, redirect->name, at, &owner_key);
}

bool GameServer::land_effect_on_pet(const std::string& owner_key, uint64_t actor,
    const EffectDamage& one, const HitRecords& confirmed, uint64_t ability) {
    if (!pet_owner_of(actor)) return false;
    const auto caster = character_states_.snapshot(owner_key);
    auto* client = clients_.find(owner_key);
    if (!caster || !client) return false;
    const auto* hit = effect_records().hit_by_id(one.hit_id);
    const auto recipient = hit_recipient_of(*client, owner_key, actor);
    const auto body = pet_body(actor);
    // Native damage is already priced for this recipient; coefficients use the same path as a direct pet hit.
    if (!hit || !recipient || !body
        || !std::isfinite(one.coefficient) || one.coefficient < 0
        || !hit->applicable_types || !hit->life_states) return true;
    auto candidate = recipient->candidate;
    const auto permissions = pair_permissions(client->char_id, actor, false, one.pvp_force, true);
    if (!permissions || !(*permissions & aoc::world::combat_action::kHarm)) return true;
    candidate.permissions = *permissions & aoc::world::combat_action::kHarm;
    if (!aoc::world::hit_is_for(hit->targets, *hit->applicable_types, *hit->life_states, candidate)) return true;
    auto records = confirmed;
    records.heal_flags |= one.heal_flags;
    records.requested_health = one.requested_health;
    double amount = one.coefficient;
    if (!one.flat && !one.native_damage) {
        const auto* magnitude = effect_records().magnitude(effect_records().magnitude_name(one.damage_id));
        if (!magnitude || !magnitude->damages()) return true;
        const auto school = hit_schools(one.hit_id, *caster);
        uint8_t flags = records.heal_flags;
        amount = crit_blow(*caster, *body, one.hit_id, actor,
            scaled_damage(*caster, one.coefficient, &*body, school), flags, client->position_current);
        records.heal_flags = flags;
        amount = pet_effects_.mitigated_damage(actor, amount,
            school.defence == aoc::abilities::DamageMath::School::Magical, aoc::world::EffectClock::now());
    }
    if (!one.native_damage)
        if (const auto pet_owner = pet_owner_of(actor))
            if (const auto* target = clients_.find(*pet_owner))
                amount *= corruption_dampening_of(client->char_id, target->char_id);
    if (!(amount > 0) || !std::isfinite(amount)) return true;
    aoc::world::ReactionEvent event;
    event.hit_record = hit->id; event.hit_name = hit->name; event.tags = hit->tags;
    event.source_record = records.source; event.source_type = records.source_type;
    event.landing_ability = ability;
    event.hit_flags = records.heal_flags;
    event.pvp_force = one.pvp_force;
    event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(amount)}};
    commit_pet_hit(owner_key, actor, amount, records, std::move(event));
    return true;
}
