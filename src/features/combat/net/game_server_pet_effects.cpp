#include "net/game_server/game_server.h"  // first: winsock order on Windows
#include "features/combat/data/pet_effect_stats.h"
#include "features/combat/data/defiant_owner_rescue.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

std::optional<aoc::world::EffectUse> GameServer::pet_effect_use(uint64_t actor, bool include_status) {
    const auto owner = pet_owner_of(actor);
    auto* cs = owner ? clients_.find(*owner) : nullptr;
    const auto state = owner ? character_states_.snapshot(*owner) : std::nullopt;
    if (!cs || !cs->active_pet || !state || !state->sheet_declared) return std::nullopt;
    ensure_stat_design();
    if (!stat_design_) return std::nullopt;
    auto& pet = *cs->active_pet;
    const auto now = aoc::world::EffectClock::now();
    struct Held {
        std::shared_ptr<aoc::stats::StatSheet> sheet;
        std::vector<aoc::world::StatusEffect> effects;
        aoc::world::PetPools pools;
    };
    auto held = std::make_shared<Held>();
    held->effects = pet_effects_.held_effects(actor);
    aoc::combat::PetEffectStatsInput input;
    input.kind = pet.kind;
    input.level = input.owner.level = state->identity.level;
    // The pet's own IsInCombat (world/pet_vessel.h, `pet_in_combat`): what
    // HealthRegeneration's OutOfCombatBonus and every other IsInCombat term read.
    input.in_combat = aoc::world::pet_in_combat(pet.pools, player_in_combat(*owner), std::chrono::steady_clock::now());
    auto owner_stats = std::make_shared<std::map<uint64_t, float>>();
    for (const auto& value : state->sheet_stats) owner_stats->emplace(value.stat_id, value.value);
    (*owner_stats)[aoc::world::kHealthStat] = state->health.current;
    (*owner_stats)[aoc::world::kMaxHealthStat] = state->health.maximum;
    (*owner_stats)[aoc::world::kManaStat] = state->mana.current;
    (*owner_stats)[aoc::world::kMaxManaStat] = state->mana.maximum;
    input.owner.stat = [owner_stats](uint64_t id) -> std::optional<float> {
        const auto found = owner_stats->find(id);
        return found == owner_stats->end() ? std::nullopt : std::optional(found->second);
    };
    const auto& owner_effects = state->all_effects.empty() ? state->status_effects : state->all_effects;
    for (const auto& effect : owner_effects)
        if (!effect.removed && (!effect.expires.time_since_epoch().count() || effect.expires > now))
            input.owner.standing_effects.push_back(effect.record);
    for (const auto& effect : held->effects) {
        if (effect.removed || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        input.standing_effects.push_back(effect.record);
        if (include_status)
            for (const auto& [name, amount] : effect.moved)
                if (const auto* definition = stat_design_->definition_named(name))
                    input.effects.emplace_back(definition->id, amount);
    }
    // Legacy pet effects keep their own storage/clock. Read their current
    // modifiers for this Cleric caster context without changing their kit.
    std::vector<const aoc::abilities::EffectRecord*> legacy;
    const auto add_legacy = [&](uint64_t id) {
        const auto* record = effect_records().find_by_id(id);
        if (!record || std::find(input.standing_effects.begin(), input.standing_effects.end(), id)
            != input.standing_effects.end()) return;
        input.standing_effects.push_back(id);
        legacy.push_back(record);
    };
    if (pet.amplify_item && pet.amplified_until > now)
        if (const auto* record = effect_records().find("Summoner_Amplify")) add_legacy(record->id);
    for (const auto id : aoc::abilities::standing_kit_effects(pet.kit_effects, pet.kit_effect_until, now))
        add_legacy(id);
    auto bare = aoc::combat::pet_effect_stats(*stat_design_, input);
    if (!bare) return std::nullopt;
    for (const auto* record : legacy)
        for (const auto& name : record->stat_mods) {
            const auto* magnitude = effect_records().magnitude(name);
            const auto* definition = magnitude ? stat_design_->definition_named(magnitude->stat) : nullptr;
            if (!definition) continue;
            const auto value = bare->evaluate(magnitude->amount(), magnitude->name, magnitude->bindings());
            input.effects.emplace_back(definition->id, value);
        }
    if (!bare->errors().empty()) return std::nullopt;
    // Target views omit held modifiers because their effect world folds them in. Actual pools always include them.
    auto pool_input = input;
    if (!include_status)
        for (const auto& effect : held->effects) {
            if (effect.removed || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
            for (const auto& [name, amount] : effect.moved)
                if (const auto* definition = stat_design_->definition_named(name))
                    pool_input.effects.emplace_back(definition->id, amount);
        }
    auto computed = aoc::combat::pet_effect_stats(*stat_design_, std::move(input));
    if (!computed) return std::nullopt;
    auto pool_sheet = include_status ? std::optional<aoc::stats::StatSheet>{}
                                    : aoc::combat::pet_effect_stats(*stat_design_, std::move(pool_input));
    if (!include_status && !pool_sheet) return std::nullopt;
    auto& maxima = include_status ? *computed : *pool_sheet;
    const float max_health = maxima.value("MaxHealth"), max_mana = maxima.value("MaxMana");
    if (!maxima.errors().empty() || !std::isfinite(max_health) || !(max_health > 0)
        || !std::isfinite(max_mana) || max_mana < 0) return std::nullopt;
    const bool already_spawned = pet.pools.max_health > 0;
    if (aoc::combat::refresh_pet_pool_maxima(pet.pools, max_health, max_mana) && already_spawned)
        send_pet_pools(*cs, *owner);
    held->pools = pet.pools;
    held->sheet = std::make_shared<aoc::stats::StatSheet>(std::move(*computed));
    aoc::world::EffectUse use;
    use.caster_stat = [held, include_status](uint64_t id) -> std::optional<float> {
        if (id == aoc::world::kHealthStat) return held->pools.health;
        if (include_status && id == aoc::world::kMaxHealthStat) return held->pools.max_health;
        if (id == aoc::world::kManaStat) return held->pools.mana;
        if (include_status && id == aoc::world::kMaxManaStat) return held->pools.max_mana;
        return held->sheet->value(id);
    };
    use.skill_purchased = [](uint64_t, uint64_t) { return false; };
    use.caster_level = state->identity.level;
    use.creature_caster = true;
    use.caster_elite_rank = 0;
    use.caster_at = std::array<double, 3>{pet.where[0], pet.where[1], pet.where[2]};
    use.caster_facing_deg = pet.facing;
    use.caster_moving = pet.told_moving;
    use.caster_alignments.emplace();
    for (const auto& alignment : pawn_alignments(*owner)) use.caster_alignments->push_back(alignment.record_id);
    use.caster_effects = &held->effects;
    use.owner_key = aoc::world::npc_owner_key(actor);
    use.permissions_for = [this, owner = *use.owner_key](uint64_t target, bool reverse, std::optional<bool> force) {
        return pair_permissions(owner, target, reverse, force, true);
    };
    use.keep_alive = held;
    return use;
}

std::optional<std::string> GameServer::pet_owner_of(uint64_t actor) {
    // A player's own pawn is no pet: answered from the character index, not a walk over every connection, which made
    // each question about a player (a sight body, an effect's position) cost one walk per connection (load test 2026-11-20).
    if (!actor || character_effects_.character_of(actor)) return std::nullopt;
    // Nor is a creature: npc_combat_ holds the population, event, GM and fishing spawns, never a pet. Every hit on a creature
    // asked this (hit_recipient_of, the lingering zones) and walked every connection: with mount_owner_of 7.7 % of the combat
    // thread at 186 players (live 2026-11-22).
    if (npc_combat_.find(actor)) return std::nullopt;
    for (const auto& [key, cs] : clients_)
        if (cs.phase >= ClientState::CONNECTED && cs.active_pet && cs.active_pet->actor.ObjectId == actor)
            return key;
    return std::nullopt;
}

std::vector<GameServer::ZonePlayer> GameServer::zone_pets() {
    std::vector<ZonePlayer> out;
    for (const auto& [key, cs] : clients_)
        if (cs.phase >= ClientState::CONNECTED && cs.active_pet && cs.active_pet->pools.health > 0) {
            const auto& pet = *cs.active_pet;
            if (!pet_effects_.generation(pet.actor.ObjectId)) continue;
            out.push_back({key, {}, pet.actor.ObjectId, pet.where[0], pet.where[1], pet.where[2]});
        }
    return out;
}

std::optional<aoc::world::NpcCombatant> GameServer::hostile_companion(const ClientState& cs, const std::string& client_key,
                                                                uint64_t actor, std::optional<bool> pvp_force,
                                                                bool targeted) {
    if (mount_owner_of(actor)) return hostile_mount(cs, client_key, actor, pvp_force, targeted);
    if (!pet_owner_of(actor) || !combat_actor_reference(client_key, actor)) return std::nullopt;
    const auto recipient = hit_recipient_of(cs, client_key, actor, pvp_force, false, targeted);
    if (!recipient || !aoc::world::selection_is_hostile(recipient->candidate.permissions, recipient->candidate.party))
        return std::nullopt;
    return pet_body(actor);
}

std::vector<aoc::world::NpcCombatant> GameServer::hostile_companions(const ClientState& cs, const std::string& client_key,
    std::optional<bool> pvp_force, double x, double y, double reach_cm, uint64_t aimed_actor) {
    std::vector<aoc::world::NpcCombatant> out;
    const double reach = aoc::world::reach_with_body(reach_cm, widest_zone_body_cm());
    for (const auto& companion : zone_companions()) {
        if (aoc::world::beyond_reach(companion.x - x, companion.y - y, reach)) continue;
        const bool targeted = aimed_actor != 0 && companion.actor == aimed_actor;
        if (auto body = hostile_companion(cs, client_key, companion.actor, pvp_force, targeted))
            out.push_back(std::move(*body));
    }
    return out;
}

bool GameServer::queued_pet_valid(const ClientState::PendingHit& hit) {
    return hit.pet_generation && *hit.pet_generation == companion_effect_generation(hit.target)
        && effect_world_.alive(hit.target);
}

// `pet_view`'s pet and its health, without the owner's sheet and alignments the view also builds.
std::optional<float> GameServer::PetEffectRelay::pet_health(uint64_t actor) const {
    const auto owner = server.pet_owner_of(actor);
    const auto* cs = owner ? server.clients_.find(*owner) : nullptr;
    if (!cs || !cs->active_pet) return std::nullopt;
    return cs->active_pet->pools.health;
}

std::optional<aoc::world::EffectTargetView> GameServer::PetEffectRelay::pet_view(uint64_t actor) const {
    const auto owner = server.pet_owner_of(actor);
    const auto* cs = owner ? server.clients_.find(*owner) : nullptr;
    if (!cs || !cs->active_pet) return std::nullopt;
    const auto use = server.pet_effect_use(actor, false);
    const auto& pet = *cs->active_pet;
    aoc::world::EffectTargetView out;
    out.health = pet.pools.health;
    out.max_health = pet.pools.max_health;
    // The owner's level is all this reads of the character: not a copy of its whole snapshot (perf on the live server,
    // 2026-11-02).
    if (const auto level = server.character_states_.read(*owner, [](const aoc::world::Character& character) {
            return character.identity().level;
        })) out.level = *level;
    out.moving = pet.told_moving;
    // The pet open already inherits this list from its owner
    // (game_server_inventory.cpp: pet_alignment_block). Keep that policy.
    std::vector<uint64_t> alignments;
    for (const auto& alignment : server.pawn_alignments(*owner)) alignments.push_back(alignment.record_id);
    out.alignments = std::move(alignments);
    const auto design = server.stat_design_;
    out.stat = [pools = pet.pools, use, design](const std::string& name) {
        if (name == "Health") return pools.health;
        if (name == "Mana") return pools.mana;
        if (name == "Summoner_Essence") return pools.essence;
        if (name == "TempHealth") return pools.temp_health;
        if (use && use->caster_stat && design)
            if (const auto* definition = design->definition_named(name))
                return use->caster_stat(definition->id).value_or(0.0f);
        if (name == "MaxHealth") return pools.max_health;
        if (name == "MaxMana") return pools.max_mana;
        return 0.0f;
    };
    return out;
}

float GameServer::PetEffectRelay::pet_restore(uint64_t actor, float amount) {
    const auto owner = server.pet_owner_of(actor);
    auto* cs = owner ? server.clients_.find(*owner) : nullptr;
    if (!cs || !cs->active_pet) return 0;
    const auto restored = aoc::world::heal_pet_pools(cs->active_pet->pools, amount);
    if (restored > 0) server.send_pet_pools(*cs, *owner);
    return restored;
}

float GameServer::PetEffectRelay::pet_move_stat(uint64_t actor, const std::string& name, float by,
        std::optional<float> low, std::optional<float> high) {
    const auto owner = server.pet_owner_of(actor);
    auto* cs = owner ? server.clients_.find(*owner) : nullptr;
    if (!cs || !cs->active_pet || name != "Mana") return 0;
    auto& pools = cs->active_pet->pools;
    const float before = pools.mana;
    pools.mana = std::clamp(pools.mana + by, std::max(0.0f, low.value_or(0)),
                            std::min(pools.max_mana, high.value_or(pools.max_mana)));
    if (pools.mana != before) server.send_pet_pools(*cs, *owner);
    return pools.mana;
}

void GameServer::show_pet_status_effect(uint64_t actor, const aoc::world::StatusEffect& effect, double seconds) {
    const auto owner = pet_owner_of(actor);
    auto* cs = owner ? clients_.find(*owner) : nullptr;
    if (!cs || !cs->active_pet || !effect.item) return;
    auto& pet = *cs->active_pet;
    auto found = pet.status_effect_items.find(effect.item);
    if (found == pet.status_effect_items.end()) {
        // Legacy pet entries use 1..4, kit entries from 5, and marker 40.
        // Allocate beyond every entry already used on this actual pet.
        uint32_t last = std::max(kPetMarkerItem, pet.next_status_effect_item);
        for (const auto& [record, item] : pet.kit_effects) last = std::max(last, item);
        for (const auto& [engine, item] : pet.status_effect_items) last = std::max(last, item);
        if (last == std::numeric_limits<uint32_t>::max()) return;
        pet.next_status_effect_item = last + 1;
        found = pet.status_effect_items.emplace(effect.item, pet.next_status_effect_item).first;
    }
    auto entry = effect_entry(effect, seconds);
    entry.instance_id = found->second;
    const auto stats = pet_part(pet.actor, kPetStats);
    send_on_mount_channel(*cs, *owner, pet.channel,
        aoc::protocol::emit::EffectInstanceCodec::current_effect_at(
            stats.ObjectId, stats.ServerId, stats.Randomizer, ++pet.effect_key, found->second, entry));
    for (auto& [key, viewer] : clients_) {
        const auto at = viewer.pet_actor_views.find(actor);
        if (at == viewer.pet_actor_views.end()) continue;
        auto& view = at->second;
        if (!view.known(pet_effects_.generation(actor))) continue;
        const auto next = view.effects_key + 1;
        if (send_on_mount_channel(viewer, key, viewer.population_channels.channel_of(actor),
            aoc::protocol::emit::EffectInstanceCodec::current_effect_at(
                stats.ObjectId, stats.ServerId, stats.Randomizer, next, found->second, entry))) {
            view.effects_key = next;
            view.effects_shown.insert(found->second);
            view.effect_deadlines[found->second] = effect.expires;
        }
    }
}

void GameServer::hide_pet_status_effect(uint64_t actor, const aoc::world::StatusEffect& effect) {
    const auto owner = pet_owner_of(actor);
    auto* cs = owner ? clients_.find(*owner) : nullptr;
    if (!cs || !cs->active_pet) return;
    auto& pet = *cs->active_pet;
    const auto found = pet.status_effect_items.find(effect.item);
    if (found == pet.status_effect_items.end()) return;
    const auto stats = pet_part(pet.actor, kPetStats);
    send_on_mount_channel(*cs, *owner, pet.channel,
        aoc::protocol::emit::EffectInstanceCodec::effect_ended_at(
            stats.ObjectId, stats.ServerId, stats.Randomizer, ++pet.effect_key, found->second));
    for (auto& [key, viewer] : clients_) {
        const auto at = viewer.pet_actor_views.find(actor);
        if (at == viewer.pet_actor_views.end()) continue;
        auto& view = at->second;
        if (!view.known(pet_effects_.generation(actor))
            || !view.effects_shown.contains(found->second)) continue;
        const auto next = view.effects_key + 1;
        if (send_on_mount_channel(viewer, key, viewer.population_channels.channel_of(actor),
            aoc::protocol::emit::EffectInstanceCodec::effect_ended_at(
                stats.ObjectId, stats.ServerId, stats.Randomizer, next, found->second))) {
            view.effects_key = next;
            view.effects_shown.erase(found->second);
            view.effect_deadlines.erase(found->second);
        }
    }
    // Keep the item reserved for the lifetime of this pet. A redraw of the
    // same engine entry must never collide with a legacy kit entry.
}

void GameServer::confirm_pet_heal(const std::string& caster, uint64_t actor,
        const HitRecords& records, float amount) {
    const auto state = character_states_.snapshot(caster);
    const auto creature = aoc::world::npc_owner_actor(caster);
    if (!state && !creature) return;
    const auto owner = pet_owner_of(actor);
    auto* cs = owner ? clients_.find(*owner) : nullptr;
    if (!cs || !cs->active_pet || (!records.moves_nothing && !(amount > 0)
        && !(records.requested_health.value_or(0) > 0))) return;
    const auto& pet = *cs->active_pet;
    auto confirmed = records;
    if (!confirmed.actor_instigator) confirmed.actor_instigator = creature.value_or(character_actor(caster));
    // Unknown remote bodies fail closed in send_hit_confirmation; the pet's
    // Summoner owner must never become the Cleric healer's Instigator.
    if (!confirmed.actor_instigator) return;
    auto owner_records = confirmed;
    if (hit_source_for_viewer(caster, *cs, owner_records))
        send_hit_confirmation(*cs, cs->addr, *owner, owner_records, pet_part(pet.actor, kPetCapsule),
            {pet.where[0], pet.where[1], pet.where[2]}, amount, amount, pet.name,
            static_cast<int32_t>(std::lround(amount)));
    const auto& rule = creature_ai().guards;
    const auto radius = std::max(0.0, rule.third_party_radius_cm);
    for (auto& [key, viewer] : clients_) {
        if (key == *owner || viewer.bot || viewer.phase < ClientState::CONNECTED) continue;
        const auto view = viewer.pet_actor_views.find(actor);
        if (view == viewer.pet_actor_views.end() || !view->second.known(pet_effects_.generation(actor))) continue;
        if (key != caster) {
            if (!rule.third_party_hits || !viewer.position_current) continue;
            const auto& at = *viewer.position_current;
            const double dx = at[0] - pet.where[0], dy = at[1] - pet.where[1], dz = at[2] - pet.where[2];
            if (dx * dx + dy * dy + dz * dz > radius * radius) continue;
        }
        auto shown = confirmed;
        if (!hit_source_for_viewer(caster, viewer, shown)) continue;
        send_hit_confirmation(viewer, viewer.addr, key, shown, pet_part(pet.actor, kPetCapsule),
            {pet.where[0], pet.where[1], pet.where[2]}, amount, amount, pet.name,
            static_cast<int32_t>(std::lround(amount)));
    }
}

void GameServer::sync_pet_status_effects(ClientState& viewer, const std::string& viewer_key,
        ClientState::PetActorView& view, const ClientState::ActivePet& pet) {
    if (!view.known(pet_effects_.generation(view.actor.ObjectId))) return;
    const auto channel = viewer.population_channels.channel_of(view.actor.ObjectId);
    if (!channel) return;
    const auto stats = pet_part(view.actor, kPetStats);
    const auto now = aoc::world::EffectClock::now();
    std::set<uint32_t> live;
    for (const auto& effect : pet_effects_.held_effects(view.actor.ObjectId)) {
        if (effect.removed || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        const auto item = pet.status_effect_items.find(effect.item);
        if (item == pet.status_effect_items.end()) continue;
        live.insert(item->second);
        const auto deadline = view.effect_deadlines.find(item->second);
        if (view.effects_shown.contains(item->second) && deadline != view.effect_deadlines.end()
            && deadline->second == effect.expires) continue;
        const double seconds = effect.expires.time_since_epoch().count()
            ? std::max(0.0, std::chrono::duration<double>(effect.expires - now).count()) : 0;
        auto entry = effect_entry(effect, seconds);
        entry.instance_id = item->second;
        const auto key = view.effects_key + 1;
        if (send_on_mount_channel(viewer, viewer_key, channel,
            aoc::protocol::emit::EffectInstanceCodec::current_effect_at(
                stats.ObjectId, stats.ServerId, stats.Randomizer, key, item->second, entry))) {
            view.effects_key = key;
            view.effects_shown.insert(item->second);
            view.effect_deadlines[item->second] = effect.expires;
        }
    }
    for (auto item = view.effects_shown.begin(); item != view.effects_shown.end();) {
        if (live.contains(*item)) { ++item; continue; }
        const auto key = view.effects_key + 1;
        if (!send_on_mount_channel(viewer, viewer_key, channel,
            aoc::protocol::emit::EffectInstanceCodec::effect_ended_at(
                stats.ObjectId, stats.ServerId, stats.Randomizer, key, *item))) { ++item; continue; }
        view.effects_key = key;
        view.effect_deadlines.erase(*item);
        item = view.effects_shown.erase(item);
    }
}

void GameServer::close_pet_actor_views(uint64_t actor) {
    for (auto& [key, viewer] : clients_) {
        const auto found = viewer.pet_actor_views.find(actor);
        if (found == viewer.pet_actor_views.end()) continue;
        auto& view = found->second;
        view.retiring = true;
        // An incomplete open keeps its original fragments and sequence.
        // Finish it on the next pass before sending its close, as population
        // actors do; never send a close to a channel with no completed actor.
        if (!view.opened) continue;
        const auto channel = viewer.population_channels.channel_of(actor);
        const bool closed = close_or_abandon_population_channel(viewer, key, channel, actor);
        spdlog::info("[Pet] actor {:#x} closed for {} on channel {}{}", actor, key, channel,
                     closed ? "" : " (abandoned: the close could not be sent)");
        viewer.pet_actor_views.erase(found);
    }
}

void GameServer::sync_pet_actor_views(ClientState& viewer, const std::string& viewer_key) {
    if (!config_.native_mode || is_relay_mode() || viewer.phase < ClientState::CONNECTED || viewer.bot
        || !viewer.world_bootstrap_complete) return;
    struct Desired {
        const ClientState::ActivePet* pet = nullptr;
        const aoc::world::PetClass* type = nullptr;
        const aoc::protocol::emit::FIntrepidNetworkGUID* owner_body = nullptr;
        std::string owner_key;
        uint64_t generation = 0;
    };
    std::map<uint64_t, Desired> wanted;
    if (viewer.position_current) {
        const auto radius = std::max(0.0, player_radius_cm());   // where its owner's body is shown
        const auto close_radius = radius * aoc::world::MonsterPopulation::kCloseRadiusScale;
        for (const auto& [owner_key, owner] : clients_) {
            if (owner_key == viewer_key || owner.phase < ClientState::CONNECTED || !owner.active_pet) continue;
            const auto* body = remote_players_.body_of(owner.char_id);
            if (!body) continue;
            const auto known = viewer.remote_player_views.find(body->ObjectId);
            if (known == viewer.remote_player_views.end() || !known->second.opened) continue;
            const auto& pet = *owner.active_pet;
            const auto& at = *viewer.position_current;
            const auto dx = pet.where[0] - at[0], dy = pet.where[1] - at[1], dz = pet.where[2] - at[2];
            const auto reach = viewer.pet_actor_views.contains(pet.actor.ObjectId) ? close_radius : radius;
            if (dx * dx + dy * dy + dz * dz > reach * reach) continue;
            const auto* type = standing_pet(owner_key);
            const auto generation = pet_effects_.generation(pet.actor.ObjectId);
            if (!type || type->effect_id != pet.effect_id || !generation) continue;
            wanted.emplace(pet.actor.ObjectId, Desired{&pet, type, body, owner_key, generation});
        }
    }
    // Every viewer passes here every tick, and most have no pet near.
    if (wanted.empty() && viewer.pet_actor_views.empty()) return;
    reclaim_channels(viewer);
    const auto opened = [&](uint64_t actor, uint32_t channel) {
        if (const auto desired = wanted.find(actor); desired != wanted.end())
            spdlog::info("[Pet] {}'s {} (actor {:#x}) opened for {} on channel {}", desired->second.owner_key,
                         desired->second.pet->name, actor, viewer_key, channel);
    };
    int attempted = 0;
    const auto limit = std::max(0, population_opens_per_tick_);
    for (auto it = viewer.pet_actor_views.begin(); it != viewer.pet_actor_views.end();) {
        auto& view = it->second;
        const auto desired = wanted.find(it->first);
        if (desired == wanted.end() || desired->second.generation != view.generation) view.retiring = true;
        const auto channel = viewer.population_channels.channel_of(it->first);
        if (!view.opened && attempted < limit) {
            ++attempted;
            if (deliver_open(viewer, viewer_key, channel, view) && !view.retiring) opened(it->first, channel);
        }
        if (view.opened && view.retiring) {
            const bool closed = close_or_abandon_population_channel(viewer, viewer_key, channel, it->first);
            spdlog::info("[Pet] actor {:#x} closed for {} on channel {}{}", it->first, viewer_key, channel,
                         closed ? "" : " (abandoned: the close could not be sent)");
            it = viewer.pet_actor_views.erase(it);
            continue;
        }
        ++it;
    }
    for (const auto& [actor, desired] : wanted) {
        auto found = viewer.pet_actor_views.find(actor);
        if (found == viewer.pet_actor_views.end()) {
            if (attempted >= limit || !viewer.population_channels.may_open(actor)) continue;
            const auto owner_state = character_states_.snapshot(desired.owner_key);
            if (!owner_state) continue;
            const auto channel = acquire_channel(viewer, actor);
            if (!channel) break;
            ++attempted;
            auto& view = viewer.pet_actor_views[actor];
            view.actor = desired.pet->actor;
            view.generation = desired.generation;
            view.stats_key = kPetStatArrayKey;
            view.owner_actor = desired.owner_body->ObjectId;
            auto stats = mount_stats();
            const auto actual_pools = aoc::world::pet_pool_stats(desired.pet->pools);
            // Same proven pet/mount component reader and item identities as
            // the owner open; replace only the four real current vital pools.
            for (auto& row : stats)
                for (const auto& pool : actual_pools)
                    if (row.record == pool.record) row.value = pool.value;
            try {
                auto options = pet_open_options(view.actor, desired.pet->owner, owner_state->identity.name,
                                                pawn_alignments(desired.owner_key), stats);
                const auto role = aoc::net::NpcEmitter::summoned_actor_state(
                    1, *desired.owner_body, *desired.owner_body);
                aoc::protocol::emit::BunchWriter payload;
                size_t split = 0;
                aoc::net::NpcEmitter::build_class_payload(desired.type->class_path, view.actor,
                    desired.pet->where[0], desired.pet->where[1], desired.pet->where[2], desired.pet->facing,
                    payload, &split, &role, &options);
                view.fragments = aoc::net::NpcEmitter::open_pieces(payload, split, channel,
                    next_open_sequence(viewer, channel, view.reopen), kPetOpenPieceBits, kPetOpenPieceBits);
            } catch (const std::exception& error) {
                spdlog::warn("[Pet] {} could not be opened for {}: {}", desired.pet->name, viewer_key, error.what());
                viewer.population_channels.abandon(actor);
                viewer.pet_actor_views.erase(actor);
                continue;
            }
            if (deliver_open(viewer, viewer_key, channel, view)) opened(actor, channel);
            found = viewer.pet_actor_views.find(actor);
        }
        if (found == viewer.pet_actor_views.end()) continue;
        auto& view = found->second;
        if (!view.known(desired.generation)) continue;
        const auto channel = viewer.population_channels.channel_of(actor);
        const auto& pet = *desired.pet;
        const auto shields = pet_shield_entry(pet);
        std::vector<std::pair<std::array<uint32_t, 4>, float>> shield_values;
        for (const auto& value : shields.values) shield_values.emplace_back(value.guid, value.value);
        if ((!view.shields_sent || *view.shields_sent != shield_values) && view.shields_key < 0x7fffffff) {
            const auto component = pet_part(view.actor, kPetStats);
            // StatRepFloatArrayEveryoneProxy is independent of the scalar pools.
            const auto block = aoc::protocol::emit::StatFloatArrayCodec::stat_values_at(
                component.ObjectId, component.ServerId, component.Randomizer, view.shields_key + 1, 1, shields,
                aoc::protocol::emit::StatFloatArrayCodec::kEveryoneProxyField);
            if (send_on_mount_channel(viewer, viewer_key, channel, block)) {
                ++view.shields_key;
                view.shields_sent = std::move(shield_values);
            }
        }
        const std::array<float, 4> pools{pet.pools.health, pet.pools.max_health, pet.pools.mana, pet.pools.max_mana};
        if (!view.pools_sent || *view.pools_sent != pools) {
            auto stats = aoc::world::pet_pool_stats(pet.pools);
            // Essence is an owner actionbar input, outside this Cleric view.
            stats.erase(std::remove_if(stats.begin(), stats.end(), [](const auto& row) {
                return row.record == aoc::world::kSummonerEssenceStat;
            }), stats.end());
            const auto component = pet_part(view.actor, kPetStats);
            if (send_on_mount_channel(viewer, viewer_key, channel,
                aoc::protocol::emit::CharacterReplicationCodec::stats_component_at(stats,
                    component.ObjectId, component.ServerId, component.Randomizer, view.stats_key + 1,
                    static_cast<int32_t>(view.stats_key), aoc::protocol::emit::CharacterReplicationCodec::kEveryoneStats))) {
                ++view.stats_key;
                view.pools_sent = pools;
            }
        }
        const bool wants_deck = pet.deck && pet_deck_known_to(viewer, *pet.deck);
        const bool wants_off = !wants_deck && view.deck_sent;
        const std::array<double, 5> movement{pet.where[0], pet.where[1], pet.where[2], pet.facing,
                                            pet.told_moving ? 1.0 : 0.0};
        if (wants_deck) {
            if (!view.deck_sent || view.base_id_sent != pet.base_id) {
                const uint16_t bid = pet.base_id ? pet.base_id : uint16_t{1};
                aoc::net::NpcEmitter::MovementBase on_deck{bid, {pet.deck->object, pet.deck->server, pet.deck->randomizer}};
                on_deck.relative = aoc::net::NpcEmitter::MovementBase::Relative{
                    pet.deck->root_bone, pet.deck->relative, pet.facing, pet.deck->hull_bone};
                if (send_on_mount_channel(viewer, viewer_key, channel, aoc::net::NpcEmitter::movement_update(
                    pet.where[0], pet.where[1], pet.where[2], pet.facing, 0, 0, 0, false,
                    viewer.movement_stamp(), uint8_t{0}, &on_deck))) {
                    view.movement_sent = movement;
                    view.deck_sent = true;
                    view.base_id_sent = pet.base_id;
                }
            }
        } else if (wants_off || !view.movement_sent || *view.movement_sent != movement) {
            const auto velocity = pet.brain ? pet.brain->velocity() : aoc::world::NpcPoint{};
            const uint16_t bid = pet.base_id ? pet.base_id : uint16_t{1};
            const aoc::net::NpcEmitter::MovementBase off_deck{bid, {}};
            if (send_on_mount_channel(viewer, viewer_key, channel, aoc::net::NpcEmitter::movement_update(
                pet.where[0], pet.where[1], pet.where[2], pet.facing, velocity.x, velocity.y, velocity.z, false,
                viewer.movement_stamp(), pet.told_moving ? 1 : 0, wants_off ? &off_deck : nullptr))) {
                view.movement_sent = movement;
                view.deck_sent = false;
                view.base_id_sent = pet.base_id;
            }
        }
        sync_pet_status_effects(viewer, viewer_key, view, pet);
    }
}

aoc::net::ClassSpawnOptions GameServer::pet_open_options(
    const aoc::protocol::emit::FIntrepidNetworkGUID& actor, const std::array<uint32_t, 4>& owner,
    const std::string& owner_name, const std::vector<aoc::protocol::emit::Alignment>& alignments,
    const std::vector<aoc::wire::StatArrayItem>& stats) {
    namespace emit = aoc::protocol::emit;
    aoc::net::ClassSpawnOptions options;
    // AlignmentComponent first (retail's order), then the three any
    // creature with an owner carries, and its ability component, which is
    // where its swings are played from. Without it the pet deals damage
    // the client never sees it throw.
    options.components = {
        {"AlignmentComponent", pet_part(actor, kPetAlignment)},
        {"InteractInfo", pet_part(actor, kPetInteractInfo)},
        {"BaseCharacterInfo", pet_part(actor, kPetCharacterInfo)},
        {"StatsComponent", pet_part(actor, kPetStats)},
        {"AbilityComponent", pet_part(actor, kPetAbilityComponent)},
        {"CombatInfo", pet_part(actor, kPetCombatInfo)},
        // ACharacter's capsule: a hit on the pet names it as its HitComp,
        // whose owner the client draws the number over (`heal_pet`).
        {"CollisionCylinder", pet_part(actor, kPetCapsule)},
    };
    const auto reference = [](const emit::FIntrepidNetworkGUID& guid) {
        return emit::MountLinkCodec::Reference{guid.ObjectId, guid.ServerId, guid.Randomizer};
    };
    const auto append = [&options](const emit::BunchWriter& written) {
        options.blocks.write_bit_range(written.data(), 0, written.bit_pos());
    };
    // AlignmentComponent: the owner's alignments inherited, and its own
    // `Instigator` naming the pet and then its owner -- retail's summoned
    // mount's shape (AlignmentCodec::inherited_and_own_properties doc).
    // Without the Instigator the client's relationship resolver never meets
    // the owner's own `Instigator` instance guid on the pet, so `MayHelp` is
    // undefined and Amplify/Reconstruct/Vessels (Ally-targeted) never get a
    // UseAbility sent for it at all (docs/world/relationships.h). Without the
    // inherited half the pet is nobody's enemy: the Mystic's bolt found no
    // target the client's MayHarm accepts and fired at NONE (P310).
    append(pet_alignment_block(actor, owner, alignments));
    // Whose it is, what it is called, and that it is alive -- the same
    // three blocks a summoned mount carries, for the same reasons.
    append(emit::MountLinkCodec::creature_owner(reference(pet_part(actor, kPetInteractInfo)), owner));
    append(emit::MountLinkCodec::creature_identity(reference(pet_part(actor, kPetCharacterInfo)),
                                                   creature_guid(actor), owner_name,
                                                   static_cast<int32_t>(actor.ServerId)));
    // Alive, and standing in the same alignment context a summoned mount
    // answers to (summoned_mount.h, `summoned_mount_options`): without this
    // block the client has no faction for the pet, so its nameplate carries
    // no colour and it cannot be Tab-targeted as an ally (Summoner pass
    // round 8, "pet bar doesnt spawn when pet does"; evidence: the pet's
    // open never reached `AlignmentComponent`/CombatInfo at all). No pet-
    // specific alignment record is in the export (character-alignments.json
    // has none named for a pet or a summon), so this reuses the mount's --
    // both are an owned, non-hostile creature at the owner's side -- until a
    // capture of a real pet open says otherwise.
    append(emit::MountLinkCodec::creature_combat(reference(pet_part(actor, kPetCombatInfo)), false, false, false,
                                                 emit::MountLinkCodec::kMountAlignmentContext));
    // Retain the owner's existing nine-row component shape. The supplied
    // pet opens independently decode the same vital stat records; a Cleric
    // observer substitutes current pools using these existing item ids.
    append(emit::CharacterReplicationCodec::stats_component_at(
        stats, pet_part(actor, kPetStats).ObjectId, actor.ServerId, actor.Randomizer,
        kPetStatArrayKey, -1, emit::CharacterReplicationCodec::kEveryoneStats));

    return options;
}
