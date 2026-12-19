#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include "features/combat/data/hostile_hit_target.h"
#include "features/combat/data/mount_healing.h"
#include "features/combat/data/item_hit_tags.h"
#include "world/npc_effect_owner.h"

#include <algorithm>
#include <cmath>

namespace {
using MountEffectView = ClientState::MountStatusEffectView;
using MountGuid = aoc::protocol::emit::FIntrepidNetworkGUID;

bool same_mount_actor(const MountGuid& first, const MountGuid& second) {
    return first.ObjectId == second.ObjectId && first.ServerId == second.ServerId
        && first.Randomizer == second.Randomizer;
}

template <typename Clients, typename Visit>
void visit_mount_effect_views(Clients& clients, const aoc::net::RemotePlayers& remotes,
        ClientState::ActiveMount& mount, const std::string& owner_key, const std::string& owner_character,
        uint64_t generation, Visit&& visit) {
    if (!generation || !mount.summon || !same_mount_actor(mount.actor, mount.summon->actor)) return;
    const auto* body = remotes.body_of(owner_character);
    for (auto& [key, viewer] : clients) {
        if (viewer.bot || viewer.phase < ClientState::CONNECTED) continue;
        if (key == owner_key) {
            mount.status_effect_view.bind(mount.actor, generation, owner_key);
            visit(viewer, key, mount.channel, mount.status_effect_view);
            continue;
        }
        const auto receipt = viewer.remote_mount_views.find(mount.actor.ObjectId);
        if (!body || receipt == viewer.remote_mount_views.end() || !receipt->second.opened
            || receipt->second.subject_actor != body->ObjectId) continue;
        const auto channel = viewer.population_channels.channel_of(mount.actor.ObjectId);
        if (!channel) continue;
        auto& shadow = viewer.mount_status_effect_views[mount.actor.ObjectId];
        shadow.bind(mount.actor, generation, owner_key);
        visit(viewer, key, channel, shadow);
    }
}
}  // namespace

std::optional<aoc::world::EffectUse> GameServer::mount_effect_use(uint64_t actor, bool include_status) {
    const auto owner = mount_owner_of(actor);
    const auto* client = owner ? clients_.find(*owner) : nullptr;
    if (!client || !client->active_mount || !mount_strikable(*client->active_mount)) return std::nullopt;
    ensure_stat_design();
    if (!stat_design_) return std::nullopt;
    const auto& mount = *client->active_mount;
    const auto now = aoc::world::EffectClock::now();
    struct Held {
        std::shared_ptr<aoc::stats::StatSheet> sheet;
        aoc::world::MountVitals vitals;
        std::vector<aoc::world::StatusEffect> effects;
    };
    auto held = std::make_shared<Held>();
    held->vitals = mount.vitals;
    held->effects = mount_effects_.held_effects(actor);
    // The protected Owner in Defiant's saving reaction is the mount. Its
    // own class level/lists supply the stats; no Summoner/rider scaling.
    auto input = aoc::world::mount_sheet_input(*mount.sheet);
    input.in_combat = mount.struck_until && now < *mount.struck_until;
    for (const auto& effect : held->effects) {
        if (effect.removed || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        input.standing_effects.push_back(effect.record);
        if (include_status)
            for (const auto& [name, amount] : effect.moved)
                if (const auto* definition = stat_design_->definition_named(name))
                    input.effects.emplace_back(definition->id, amount);
    }
    held->sheet = std::make_shared<aoc::stats::StatSheet>(*stat_design_, std::move(input));
    aoc::world::EffectUse use;
    use.caster_stat = [held](uint64_t stat) -> std::optional<float> {
        if (stat == aoc::world::kHealthStat) return held->vitals.health;
        if (stat == aoc::world::kMaxHealthStat) return held->vitals.max;
        return held->sheet->value(stat);
    };
    use.skill_purchased = [](uint64_t, uint64_t) { return false; };
    use.caster_level = static_cast<int>(mount.sheet->level);
    use.creature_caster = true;
    use.caster_elite_rank = 0;
    use.caster_at = std::array<double, 3>{mount.where[0], mount.where[1], mount.where[2]};
    use.caster_facing_deg = mount.facing;
    use.caster_in_combat = mount.struck_until && now < *mount.struck_until;
    use.caster_alignments.emplace();
    for (const auto& alignment : pawn_alignments(*owner)) use.caster_alignments->push_back(alignment.record_id);
    use.caster_effects = &held->effects;
    use.owner_key = aoc::world::npc_owner_key(actor);
    use.permissions_for = [this, source = *use.owner_key](uint64_t target, bool reverse, std::optional<bool> force) {
        return pair_permissions(source, target, reverse, force, true);
    };
    use.keep_alive = held;
    return use;
}

std::optional<std::string> GameServer::mount_owner_of(uint64_t actor) const {
    // As pet_owner_of: a player's own pawn is no mount, and the walk below is over every connection.
    if (!actor || character_effects_.character_of(actor)) return std::nullopt;
    if (npc_combat_.find(actor)) return std::nullopt;   // nor a creature, never a mount (pet_owner_of)
    for (const auto& [key, client] : clients_)
        if (client.active_mount && client.active_mount->actor.ObjectId == actor) return key;
    return std::nullopt;
}

std::vector<GameServer::ZonePlayer> GameServer::zone_mounts() {
    std::vector<ZonePlayer> out;
    for (const auto& [key, client] : clients_) {
        if (client.phase < ClientState::CONNECTED || !client.active_mount) continue;
        const auto& mount = *client.active_mount;
        if (!mount_strikable(mount) || !mount_effects_.generation(mount.actor.ObjectId)) continue;
        out.push_back({key, {}, mount.actor.ObjectId, mount.where[0], mount.where[1], mount.where[2]});
    }
    return out;
}

// `mount_effect_view`'s mount and its health, without the sheet and alignments the view also builds.
std::optional<float> GameServer::mount_health(uint64_t actor) {
    const auto owner = mount_owner_of(actor);
    const auto* client = owner ? clients_.find(*owner) : nullptr;
    if (!client || client->phase < ClientState::CONNECTED || !client->active_mount
        || !mount_strikable(*client->active_mount)) return std::nullopt;
    return client->active_mount->vitals.health;
}

std::optional<aoc::world::EffectTargetView> GameServer::mount_effect_view(uint64_t actor) {
    const auto owner = mount_owner_of(actor);
    const auto* client = owner ? clients_.find(*owner) : nullptr;
    if (!client || client->phase < ClientState::CONNECTED || !client->active_mount
        || !mount_strikable(*client->active_mount)) return std::nullopt;
    const auto& mount = *client->active_mount;
    aoc::world::EffectTargetView out;
    out.health = mount.vitals.health;
    out.max_health = mount.vitals.max;
    out.level = static_cast<int>(mount.sheet->level);
    out.alignments.emplace();
    for (const auto& alignment : pawn_alignments(*owner)) out.alignments->push_back(alignment.record_id);
    // Health belongs to the mount, not its rider. Other base stats come
    // from the same class sheet used by mount damage and regeneration.
    out.stat = [sheet = mount.sheet, design = stat_design_, vitals = mount.vitals](const std::string& name) {
        if (name == "Health") return vitals.health;
        if (name == "MaxHealth") return vitals.max;
        if (design)
            if (const auto* definition = design->definition_named(name)) {
                const auto found = sheet->values.find(definition->id);
                if (found != sheet->values.end()) return found->second;
            }
        return 0.0f;
    };
    return out;
}

float GameServer::restore_mount_health(uint64_t actor, float amount) {
    const auto owner = mount_owner_of(actor);
    auto* client = owner ? clients_.find(*owner) : nullptr;
    if (!client || client->phase < ClientState::CONNECTED || !client->active_mount
        || !mount_strikable(*client->active_mount)) return 0;
    auto& mount = *client->active_mount;
    const float restored = aoc::combat::restore_mount_vitals(mount.vitals, amount);
    if (restored > 0) {
        store_mount_vitals(mount);
        send_mount_vitals(*client, *owner, mount);
        // RemotePlayers::mount_pass already publishes health changes to
        // every opened mount view, using that viewer's own stat-array key.
    }
    return restored;
}

float GameServer::move_mount_effect_stat(uint64_t actor, const std::string& name, float,
                                       std::optional<float>, std::optional<float>) {
    // Mounts expose no writable Mana pool. Status modifiers live in the
    // separate mount_effects_ adapter; never write the rider's vitals.
    const auto current = mount_effect_view(actor);
    return current ? current->stat_of(name) : 0;
}

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GameServer::mount_actor_reference(
        const std::string& viewer, uint64_t actor) {
    const auto owner = mount_owner_of(actor);
    const auto* source = owner ? clients_.find(*owner) : nullptr;
    const auto* client = clients_.find(viewer);
    if (!source || !source->active_mount || !client || client->phase < ClientState::CONNECTED)
        return std::nullopt;
    const auto& mount = *source->active_mount;
    if (mount.actor.ObjectId != actor || !mount.summon
        || mount.summon->actor.ObjectId != actor
        || mount.summon->actor.ServerId != mount.actor.ServerId
        || mount.summon->actor.Randomizer != mount.actor.Randomizer) return std::nullopt;
    if (*owner == viewer) return mount.actor;
    const auto receipt = client->remote_mount_views.find(actor);
    const auto* body = remote_players_.body_of(source->char_id);
    if (receipt == client->remote_mount_views.end() || !receipt->second.opened
        || !body || receipt->second.subject_actor != body->ObjectId) return std::nullopt;
    return mount.actor;
}

void GameServer::show_mount_effect(uint64_t actor, const aoc::world::StatusEffect& effect, double) {
    const auto owner = mount_owner_of(actor);
    auto* client = owner ? clients_.find(*owner) : nullptr;
    if (!client || !client->active_mount || !effect.item) return;
    auto held = mount_effects_.held_effects(actor);
    // Keep the just-published state even if a caller is still finishing
    // its holder update; periodic sync reconciles the complete holder.
    const auto current = std::find_if(held.begin(), held.end(), [&](const auto& on) { return on.item == effect.item; });
    if (current == held.end()) held.push_back(effect);
    else *current = effect;
    const auto now = aoc::world::EffectClock::now();
    visit_mount_effect_views(clients_, remote_players_, *client->active_mount, *owner, client->char_id,
        mount_effects_.generation(actor), [&](ClientState& viewer, const std::string& key,
                                           uint32_t channel, MountEffectView& shadow) {
            shadow.sync(held, now, effect_records(),
                [this](const auto& on, double lifetime) { return effect_entry(on, lifetime); },
                [&](const auto& block) { return send_on_mount_channel(viewer, key, channel, block); });
        });
}

void GameServer::hide_mount_effect(uint64_t actor, const aoc::world::StatusEffect& effect) {
    const auto owner = mount_owner_of(actor);
    auto* client = owner ? clients_.find(*owner) : nullptr;
    if (!client || !client->active_mount || !effect.item) return;
    visit_mount_effect_views(clients_, remote_players_, *client->active_mount, *owner, client->char_id,
        mount_effects_.generation(actor), [&](ClientState& viewer, const std::string& key,
                                           uint32_t channel, MountEffectView& shadow) {
            shadow.end(effect.item,
                [&](const auto& block) { return send_on_mount_channel(viewer, key, channel, block); });
        });
}

bool GameServer::ride_holds(const ClientState::ActiveMount& mount, std::chrono::steady_clock::time_point now) {
    // Only a mount on the field carries effects of its own (`mount_strikable`); a stun or root among them locks it as
    // one locks a player, through the same records (Gregory, 2026-10-13: a stunned or rooted mount stops and keeps
    // its rider seated -- a design decision, not a capture).
    // Only on a floor (its newest move walks, `MountFooting`): what a stun or root does to a mount in flight or in the
    // air is not settled by retail (docs/mounts.md "Mount effects and the rider hold"), and a hold there would freeze
    // it in mid-air and drop it when the effect ends. A ground mount stunned mid-jump is held once it lands.
    // Read in place, not copied: it is asked once a packet of the rider's moves.
    if (!mount_strikable(mount) || !aoc::world::grounded_movement_mode(mount.footing.movement_mode)) return false;
    const auto* held = mount_effects_.holder(mount.actor.ObjectId);
    return held && aoc::world::locks_movement(*held, now, effect_records(), crowd_control_records());
}

void GameServer::sync_mount_effects(ClientState& viewer, const std::string& viewer_key) {
    if (viewer.bot || viewer.phase < ClientState::CONNECTED) return;
    const auto now = aoc::world::EffectClock::now();
    if (viewer.active_mount) {
        auto& mount = *viewer.active_mount;
        const auto generation = mount_effects_.generation(mount.actor.ObjectId);
        if (generation && mount.summon && same_mount_actor(mount.actor, mount.summon->actor)) {
            mount.status_effect_view.bind(mount.actor, generation, viewer_key);
            mount.status_effect_view.sync(mount_effects_.held_effects(mount.actor.ObjectId), now, effect_records(),
                [this](const auto& on, double lifetime) { return effect_entry(on, lifetime); },
                [&](const auto& block) { return send_on_mount_channel(viewer, viewer_key, mount.channel, block); });
        }
    }
    std::erase_if(viewer.mount_status_effect_views, [&](const auto& entry) {
        const auto receipt = viewer.remote_mount_views.find(entry.first);
        return receipt == viewer.remote_mount_views.end() || !receipt->second.opened;
    });
    for (const auto& [actor, receipt] : viewer.remote_mount_views) {
        if (!receipt.opened) continue;
        auto& shadow = viewer.mount_status_effect_views[actor];
        if (shadow.owner_key.empty()) {
            const auto owner = mount_owner_of(actor);
            if (!owner) { viewer.mount_status_effect_views.erase(actor); continue; }
            shadow.owner_key = *owner;
        }
        const auto* owner = clients_.find(shadow.owner_key);
        const auto* body = owner ? remote_players_.body_of(owner->char_id) : nullptr;
        if (!owner || !owner->active_mount || owner->active_mount->actor.ObjectId != actor
            || !body || receipt.subject_actor != body->ObjectId) {
            viewer.mount_status_effect_views.erase(actor);
            continue;
        }
        const auto& mount = *owner->active_mount;
        const auto generation = mount_effects_.generation(actor);
        const auto channel = viewer.population_channels.channel_of(actor);
        if (!generation || !channel || !mount.summon || !same_mount_actor(mount.actor, mount.summon->actor)) continue;
        // The owner key aliases shadow's storage; retain it across reset.
        const std::string owner_key = shadow.owner_key;
        shadow.bind(mount.actor, generation, owner_key);
        shadow.sync(mount_effects_.held_effects(actor), now, effect_records(),
            [this](const auto& on, double lifetime) { return effect_entry(on, lifetime); },
            [&](const auto& block) { return send_on_mount_channel(viewer, viewer_key, channel, block); });
    }
}

std::optional<aoc::world::NpcCombatant> GameServer::mount_body(uint64_t actor) {
    const auto owner = mount_owner_of(actor);
    const auto* client = owner ? clients_.find(*owner) : nullptr;
    const auto dimensions = mount_capsule(actor);
    if (!client || !client->active_mount || !dimensions || !mount_strikable(*client->active_mount)) return std::nullopt;
    const auto& mount = *client->active_mount;
    aoc::world::NpcCombatant body;
    body.actor_guid = actor;
    body.id = mount.name;
    body.x = mount.where[0]; body.y = mount.where[1]; body.z = mount.where[2];
    body.health = static_cast<int32_t>(std::ceil(mount.vitals.health));
    body.max_health = static_cast<int32_t>(std::ceil(mount.vitals.max));
    body.body_radius_cm = (*dimensions)[0];
    auto shape = std::make_shared<aoc::world::MonsterDefinition>();
    shape->body_radius_cm = (*dimensions)[0];
    shape->standing_height_cm = (*dimensions)[1] + aoc::world::kGroundClearanceCm;
    body.monster_definition = std::move(shape);
    return body;
}

std::optional<GameServer::HitRecipient> GameServer::mount_recipient_of(
    const ClientState& cs, const std::string& key, uint64_t actor, std::optional<bool> pvp_force, bool targeted) {
    const auto owner = mount_owner_of(actor);
    const auto* client = owner ? clients_.find(*owner) : nullptr;
    const auto view = effect_world_.view(actor);
    const auto body = combat_sight_body(actor);
    if (!client || !client->active_mount || !view || !body || !effect_world_.alive(actor)
        || !mount_effects_.generation(actor)) return std::nullopt;
    const auto permissions = pair_permissions(cs.char_id, actor, false, pvp_force, targeted);
    if (!permissions) return std::nullopt;
    HitRecipient target{actor, body->centre, client->active_mount->facing, {}, *view};
    target.candidate.alive = true;
    target.candidate.permissions = *permissions;
    target.candidate.party = shares_party(cs, key, {*owner, client->char_id, character_actor(*owner)});
    return target;
}

std::optional<aoc::world::NpcCombatant> GameServer::hostile_mount(
    const ClientState& cs, const std::string& client_key, uint64_t actor, std::optional<bool> pvp_force,
    bool targeted) {
    if (!mount_owner_of(actor) || !combat_actor_reference(client_key, actor)) return std::nullopt;
    const auto recipient = mount_recipient_of(cs, client_key, actor, pvp_force, targeted);
    if (!recipient || !aoc::world::selection_is_hostile(recipient->candidate.permissions, recipient->candidate.party))
        return std::nullopt;
    return mount_body(actor);
}

bool GameServer::land_hit_on_mount(ClientState& cs, const sockaddr_in& addr, const std::string& caster_key,
    const std::optional<aoc::world::CharacterSnapshot>& caster, const ClientState::PendingHit& hit) {
    const auto owner = mount_owner_of(hit.target);
    const auto* ability = ability_catalog().find(hit.ability_id);
    if (!owner || !ability || hit.helped) return false;
    const bool item_hit = caster && aoc::combat::reviewed_item_hit(ability);
    auto* victim = clients_.find(*owner);
    const auto* record = effect_records().hit_by_id(hit_record_of(hit));
    const auto recipient = mount_recipient_of(cs, caster_key, hit.target, hit.pvp_force, hit.targeted);
    const auto body = mount_body(hit.target);
    // Each way out says which it was, as `land_hit`'s do for a creature.
    const auto gives_up = [&](const char* why) {
        spdlog::info("[Combat] {} of {} from {} does not land on mount {:#x}: {}", hit.shot + 1, hit.shots,
                     ability->name, hit.target, why);
        return true;
    };
    // The queued use names the mount's lifetime: a mount put away or replaced while the shot was in the air
    // is another actor, and the hit is not for it.
    if (!caster || caster->dead || !victim || !victim->active_mount || !queued_pet_valid(hit)
        || !record || !recipient || !body || !combat_actor_reference(caster_key, hit.target))
        return gives_up("the caster or the mount is gone");
    // A hit typed for players, creatures or vehicles never strikes a mount (`mount_takes_hit`, world/mount_vitals.h).
    if (mount_stats_catalog().switches().applicable_types
        && !aoc::world::hit_applies_to_mount(mount_stats_catalog().applicable_types(record->id)))
        return gives_up("its ApplicableTypes name players, creatures or vehicles, and a mount is none of them");
    // Asked again at the commit, not when the hit was queued: a flag may have come down while the shot was flying.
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

    auto records = ability_records(hit);
    const auto attacker = character_actor(caster_key);
    const auto generation = mount_effects_.generation(hit.target);
    const auto* magnitude = effect_records().magnitude(effect_records().magnitude_name(records.damage));
    const bool item_aware = record->critical && record->critical->uses_item_tags;
    const bool tagged = aoc::abilities::npc_hit_school(record->tags,
        aoc::abilities::DamageMath::sheet_stat(*caster, aoc::world::kPhysicalPowerStat),
        aoc::abilities::DamageMath::sheet_stat(*caster, aoc::world::kMagicalPowerStat)).tagged;
    const bool native = magnitude && magnitude->damages() && (tagged || item_aware);
    auto event = hit_event_of(hit, 0);
    double dealt = 0;
    if (!hit.moves_nothing && native) {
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
        const auto now = aoc::world::EffectClock::now();
        const auto miss = effects().hit_roll(*record, hit.target, use, event, false, now);
        if (!miss) return gives_up("its miss roll could not be read");
        if (*miss) {
            auto missed = records;
            missed.moves_nothing = true;
            missed.heal_flags = aoc::protocol::emit::kHitMiss;
            missed.requested_health.reset();
            missed.actor_instigator = attacker;
            for (auto& [key, viewer] : clients_) {
                const auto reference = mount_actor_reference(key, hit.target);
                if (!reference || !combat_actor_reference(key, attacker)) continue;
                auto shown = missed;
                shown.predicted = key == caster_key && missed.predicted;
                send_hit_confirmation(viewer, viewer.addr, key, shown, *reference, recipient->at,
                    0, 0, body->id, 0);
            }
            event.hit_flags = aoc::protocol::emit::kHitMiss;
            event.stat_mods.clear();
            event.effective_stat_mods.clear();
            applying_hit_groups_.add(caster_key, hit.ability_id, hit.instance, hit.shot,
                hit.projectile, event, hit.target);
            effects().owner_hits(caster_key, attacker, event, {hit.target}, true);
            effects().applying_hit_reactions(caster_key, attacker, event, {hit.target},
                aoc::net::EffectEngine::HitReactionPhase::Settled);
            effects().owner_evaded(hit.target);
            return true;
        }
        const auto blocked = effects().hit_roll(*record, hit.target, use, event, true, now);
        if (!blocked) return gives_up("its block roll could not be read");
        const auto critical = effects().native_damage_critical(*record, hit.target, use, now, {},
            event.source_record, event.source_type);
        event.hit_flags = static_cast<uint8_t>(critical.flags | (*blocked ? aoc::protocol::emit::kHitBlock : 0));
        const auto priced = effects().native_damage_amount(*magnitude, hit.target, use, now, event);
        if (!priced) return gives_up("it could not be priced");
        dealt = *priced;
    } else if (!hit.moves_nothing) {
        const auto raw = instigator_hit_mod_legacy_amount(*caster, caster_key, hit.target, records.damage, hit.damage);
        if (!raw) return gives_up("it could not be priced");
        // The mount's own sheet takes its share off, on the side of the hit's school; Corruption dampens it as it
        // does a blow on the owner.
        const auto schools = hit_schools(record->id, *caster);
        // The striker's crit is rolled as for a pet (`land_hit_on_pet`).
        const auto crit = roll_player_crit(*caster, *body, school_of_hit(record->id), record, hit.target);
        dealt = aoc::abilities::DamageMath::player_blow_on_player(stat_design_.get(),
                *caster, mount_target(*victim->active_mount),
                static_cast<int32_t>(std::lround(*raw * crit.multiplier)), schools)
            * corruption_dampening_of(cs.char_id, victim->char_id);
        if (!(dealt > 0)) return gives_up("nothing of it reaches the mount");
        event.hit_flags = aoc::abilities::creature_blow_flags(false, crit.hit);
    }
    event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(dealt)}};
    records.heal_flags = event.hit_flags.value_or(0);
    records.actor_instigator = attacker;
    records.requested_health = -static_cast<float>(dealt);
    if (!commit_mount_hit(caster_key, hit.target, dealt, records, event, &hit, native)) return true;
    victim = clients_.find(*owner);
    if (!victim || !victim->active_mount || victim->active_mount->actor.ObjectId != hit.target
        || mount_effects_.generation(hit.target) != generation) return true;
    const auto& mount = *victim->active_mount;
    const bool killed = !(mount.vitals.health > 0);
    const auto landing_now = aoc::world::EffectClock::now();
    land_effects(cs, addr, caster_key, caster, hit.target, hit.ability_id, record->id, hit.charge,
        attacker, /*requirement_passed=*/true, killed, {}, hit.pvp_force, true, &hit, landing_now);
    if (!killed && carried(hit)) land_carried_hits(cs, addr, caster_key, caster, hit, *body);
    if (hit.depth == 0 && !record->caps.any()) {
        auto& tally = cs.hit_tallies[{hit.ability_id, hit.instance}][record->id];
        ++tally.per_actor[hit.target];
        ++tally.total;
    }
    recurse_landing(cs, addr, caster_key, caster, hit, *body, landing_now);
    return true;
}

bool GameServer::commit_mount_hit(const std::string& caster_key, uint64_t actor, double amount,
    HitRecords records, aoc::world::ReactionEvent event, const ClientState::PendingHit* source_hit,
    bool native_damage) {
    const auto owner = mount_owner_of(actor);
    auto* victim = owner ? clients_.find(*owner) : nullptr;
    const auto caster = character_states_.snapshot(caster_key);
    const auto generation = mount_effects_.generation(actor);
    if (!victim || !victim->active_mount || !caster || !generation
        || !mount_strikable(*victim->active_mount) || !std::isfinite(amount) || amount < 0) return false;
    const auto current = [&]() -> ClientState::ActiveMount* {
        victim = clients_.find(*owner);
        return victim && victim->active_mount && victim->active_mount->actor.ObjectId == actor
            && mount_effects_.generation(actor) == generation ? &*victim->active_mount : nullptr;
    };
    const auto attacker = character_actor(caster_key);
    const auto now = aoc::world::EffectClock::now();
    const auto school = hit_schools(records.hit, *caster);
    const auto received = native_damage ? amount : mount_effects_.mitigated_damage(actor, amount,
        school.defence == aoc::abilities::DamageMath::School::Magical, now);
    const double priced = creature_ai().damage.fractional ? received : std::round(received);
    auto* mount = current();
    if (!mount) return false;
    const auto name = mount->name;
    const auto at = mount->where;
    const auto defended = records.moves_nothing ? std::optional<aoc::net::CompanionDamageResult>{}
        : aoc::net::apply_companion_effect_defenses(mount_effects_, effects(), mount->vitals.health,
            actor, static_cast<float>(priced), attacker, event, now);
    mount = current();
    if (!mount) return false;
    const float taken = records.moves_nothing ? 0.0f : defended ? defended->health_damage
        : mount->vitals.take(priced);
    const bool killed = !(mount->vitals.health > 0);
    event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0)
        | aoc::abilities::creature_blow_flags(defended ? defended->would_kill : killed));
    event.stat_mods = {{aoc::world::kHealthStat, records.moves_nothing ? 0.0f : -static_cast<float>(amount)}};
    event.effective_stat_mods = {{aoc::world::kHealthStat, -taken}};
    event.target_views = {effect_world_.view(actor)};
    records.heal_flags = event.hit_flags.value_or(0);
    if (!records.moves_nothing && !records.requested_health) records.requested_health = -static_cast<float>(amount);
    if (!records.moves_nothing) {
        mount->struck_until = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(static_cast<int>(aoc::world::kMountStruckSeconds * 1000));
        store_mount_vitals(*mount);
        send_mount_vitals(*victim, *owner, *mount);
    }
    // Resolve the current body independently for each viewer, as the direct mount hit already does.
    for (auto& [key, viewer] : clients_) {
        if (viewer.bot || viewer.phase < ClientState::CONNECTED) continue;
        const auto reference = mount_actor_reference(key, actor);
        if (!reference || !combat_actor_reference(key, attacker)) continue;
        auto shown = records;
        shown.actor_instigator = attacker;
        shown.predicted = key == caster_key && records.predicted;
        send_hit_confirmation(viewer, viewer.addr, key, shown, *reference, at,
            records.moves_nothing ? 0.0f : -static_cast<float>(amount), -taken, name,
            static_cast<int32_t>(std::lround(amount)));
    }
    if (source_hit)
        applying_hit_groups_.add(caster_key, source_hit->ability_id, source_hit->instance,
            source_hit->shot, source_hit->projectile, event, actor);
    // A blow on a player's mount is harm done to its owner (#1306): the striker turns Combatant as for a blow on the
    // owner, and is told whom they harmed (`note_player_harm`, docs/pvp-flag.md). A blow that came to nothing does not.
    if (!records.moves_nothing && amount > 0) note_player_harm(attacker, *owner);
    effects().owner_hits(caster_key, attacker, event, {actor}, source_hit != nullptr);
    effects().applying_hit_reactions(caster_key, attacker, event, {actor}, source_hit
        ? aoc::net::EffectEngine::HitReactionPhase::Settled : aoc::net::EffectEngine::HitReactionPhase::Both);
    effects().settled_body_and_spirit_reactions(caster_key, attacker, actor, event);
    if ((!defended || !defended->incoming_notified) && current())
        effects().owner_is_hit(aoc::world::npc_owner_key(actor), actor, event, attacker);
    mount = current();
    if (!mount) return true;
    if (killed) {
        effects().owner_dies(aoc::world::npc_owner_key(actor), actor, attacker);
        if (current()) {
            // The kill of a NonCombatant's mount corrupts the killer (CorruptionAddedOnKill's owned-creature branch),
            // read before `mount_dies` puts the owner on foot.
            note_mount_kill(attacker, *owner, actor);
            if (current()) mount_dies(*victim, *owner, caster->identity.name);
        }
    } else if (!records.moves_nothing) show_mount_in_combat(*victim, *owner, *mount, true);
    return true;
}

void GameServer::note_mount_kill(uint64_t killer_actor, const std::string& owner_key, uint64_t mount_actor) {
    const auto character = killer_actor ? character_effects_.character_of(killer_actor) : std::nullopt;
    const auto killer_key = character ? caster_of(*character) : std::nullopt;
    if (!killer_key || *killer_key == owner_key) return;
    const auto* killer = clients_.find(*killer_key);
    const auto* owner = clients_.find(owner_key);
    if (!killer || !owner) return;
    const auto killer_state = character_states_.snapshot(*killer_key);
    if (!killer_state) return;
    // The two sides of one event, of a node war and of an active duel spare each other's mounts as they spare each
    // other (`kill_is_sanctioned`); a mount is no point of the war.
    pvp_flags_.killed_mount(*killer_key, killer->char_id, killer_state->identity.name,
                            pvp_flags_.state(owner->char_id).tier, mount_actor_reference(*killer_key, mount_actor),
                            kill_is_sanctioned(*killer_key, owner_key));
}

bool GameServer::land_effect_on_mount(const std::string& owner_key, uint64_t actor,
    const EffectDamage& one, const HitRecords& confirmed, uint64_t ability) {
    const auto owner = mount_owner_of(actor);
    if (!owner) return false;
    auto* source = clients_.find(owner_key);
    auto* victim = clients_.find(*owner);
    const auto caster = character_states_.snapshot(owner_key);
    const auto* hit = effect_records().hit_by_id(one.hit_id);
    if (!source || !caster || !victim || !victim->active_mount || !hit
        || !mount_strikable(*victim->active_mount) || !std::isfinite(one.coefficient) || !(one.coefficient > 0)) return true;
    const auto recipient = mount_recipient_of(*source, owner_key, actor);
    const auto permissions = pair_permissions(source->char_id, actor, false, one.pvp_force, true);
    if (!recipient || !permissions || !(*permissions & aoc::world::combat_action::kHarm)) return true;
    auto candidate = recipient->candidate;
    candidate.permissions = *permissions;
    if (!hit->applicable_types || !hit->life_states
        || !aoc::world::hit_is_for(hit->targets, *hit->applicable_types, *hit->life_states, candidate)
        || (mount_stats_catalog().switches().applicable_types
            && !aoc::world::hit_applies_to_mount(mount_stats_catalog().applicable_types(hit->id)))) return true;
    auto records = confirmed;
    records.heal_flags |= one.heal_flags;
    records.requested_health = one.requested_health;
    double amount = one.coefficient;
    if (!one.flat && !one.native_damage) {
        const auto* magnitude = effect_records().magnitude(effect_records().magnitude_name(one.damage_id));
        if (!magnitude || !magnitude->damages()) return true;
        const auto schools = hit_schools(hit->id, *caster);
        const auto raw = scaled_damage(*caster, one.coefficient, nullptr, schools);
        amount = aoc::abilities::DamageMath::player_blow_on_player(stat_design_.get(), *caster,
            mount_target(*victim->active_mount), raw, schools);
        amount = crit_blow(*caster, mount_target(*victim->active_mount), hit->id, actor, amount,
            records.heal_flags, source->position_current, victim->active_mount->where);
    }
    if (!one.native_damage) amount *= corruption_dampening_of(source->char_id, victim->char_id);
    aoc::world::ReactionEvent event;
    event.hit_record = hit->id; event.hit_name = hit->name; event.tags = hit->tags;
    event.source_record = records.source; event.source_type = records.source_type;
    event.landing_ability = ability; event.hit_flags = records.heal_flags; event.pvp_force = one.pvp_force;
    commit_mount_hit(owner_key, actor, amount, records, std::move(event), nullptr, one.native_damage);
    return true;
}
