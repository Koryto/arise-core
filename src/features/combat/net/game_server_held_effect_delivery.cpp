#include "net/game_server/game_server.h"  // first: winsock order on Windows

bool GameServer::cancel_capped_hold(ClientState& cs, const sockaddr_in& addr,
    const std::string& client_key, std::optional<int32_t> released_instance) {
    const auto* definition = ability_catalog().find(cs.last_trigger_ability);
    if (!definition || definition->name != "Tank_Charge" || !cs.last_trigger_live
        || definition->max_hold_seconds <= 0 || !definition->cancel_hold_branch_key) return false;
    if (released_instance && *released_instance != cs.last_trigger_instance) return false;
    auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, definition->id, cs.last_trigger_instance);
    if (!receipt) return false;
    // Native HeldInfo marks cancellation once. A later explicit release
    // naming that same use cannot fall through and retime its branch hits.
    if (receipt->cleanup_at) return released_instance.has_value();
    if (!aoc::abilities::held_by(cs.holding, definition->id)) return false;
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration<double>(now - receipt->started).count();
    // Native TickHeldAbilities cancels only after MaximumHoldTime, in wall
    // seconds. Charge's maximum is1.25; no movement/Courage guess is needed.
    const auto cancel_key = aoc::abilities::capped_hold_branch_key(*definition, elapsed);
    if (!cancel_key && !released_instance) return false;
    const auto* branches = cast_sections().branches().find(definition->name);
    const auto state = character_states_.snapshot(client_key);
    const auto item = cs.active_ability_items.find(definition->id);
    if (!branches || !state || state->dead || item == cs.active_ability_items.end()) return false;
    const auto branch = std::find_if(branches->anim.begin(), branches->anim.end(), [&](const auto& entry) {
        return entry.key == cancel_key.value_or(definition->cancel_hold_branch_key);
    });
    if (branch == branches->anim.end()) return false;
    const auto actor = character_actor(client_key);
    const auto use = effects().use_of(*state, 1.0f, true);
    const auto* variant = aoc::abilities::choose_variant(*branch, [&](const auto& candidate) {
        const auto result = effects().number_of(candidate.expression, actor, now, branch->record, &use);
        return result && *result != 0;
    });
    if (!variant || !variant->timed || variant->timing.length <= variant->start) return false;
    const auto plan = aoc::abilities::plan_branch(*variant, cast_speed_stat(client_key, definition));
    if (!take_branch(cs, addr, client_key, *definition, receipt->animation,
        static_cast<float>(elapsed), elapsed, *variant, item->second, nullptr, true)) return false;
    receipt->free_at = cs.animation_free_at;
    receipt->cleanup_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(plan.cleanup_after));
    receipt->held = false;
    cs.holding = {};
    cs.hold_cap = {};
    cs.cast_released = true;
    // The primary _2 montage has no key2. The capped branch's ORIGINAL
    // montage enters at1.7319, inside its self-check state ending1.7334.
    // Retail requests this exact Courage_Check on every cap, once; its
    // remaining span is shorter than the state's .3-second repeat interval.
    for (const auto& entered : plan.window_entries) {
        const auto id = aoc::abilities::hit_record_id_for(definition->id, entered.key, ability_hits());
        const auto* record = effect_records().hit_by_id(id);
        if (!record || !(record->targets & aoc::world::affected_target::kSelf)) continue;
        auto& hit = queue_hit(cs, definition->id, actor, {entered}, 0, entered.key, 0, 0,
            true, false, id, now);
        hit.on_self = true;
        hit.branched = true;
        hit.from_release = true;
    }
    return true;
}

bool GameServer::defers_effect_consumption(const aoc::abilities::AbilityDefinition* definition) const {
    return definition && definition->name == "Tank_Fortify" && definition->consumes_at(0).has_value();
}

bool GameServer::defers_ability_consumed(const aoc::abilities::AbilityDefinition* definition,
                                         int32_t animation_index) {
    if (!definition) return false;
    const auto at = definition->consumes_at(animation_index);
    if (!at || !(*at > 0.0f)) return false;
    const auto* timing = timing_catalog().find(definition->name);
    return timing && timing->for_step(animation_index).cast_end > 0.0f;
}

bool GameServer::start_held_effect_windows(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state,
                               const aoc::abilities::AbilityDefinition& definition, int32_t animation_index) {
    if (definition.name != "Tank_Reflect" && definition.name != "Tank_Fortify"
        && definition.name != "Tank_IndomitableSpirit") return false;
    const auto* timing = timing_catalog().find(definition.name);
    const auto* own = ability_effect_catalog().find(definition.id);
    if (!timing || !own || timing->steps.empty()) return false;
    const auto index = animation_index <= 0 || static_cast<size_t>(animation_index) >= timing->steps.size()
        ? size_t{0} : static_cast<size_t>(animation_index);
    const auto& step = timing->steps[index];
    const auto played = timing->for_step(animation_index);
    const auto rate = montage_speed(client_key, &definition, animation_index);
    std::vector<aoc::net::MontageEffectWindow> windows;
    std::vector<aoc::net::MontageEffectPoint> points;
    for (const auto& notify : step.effects) {
        const auto entry = std::find_if(own->effects.begin(), own->effects.end(),
            [&](const auto& effect) { return effect.key == notify.key; });
        if (entry == own->effects.end() || !entry->id) continue;
        if (!talent_allows(state, client_key, definition.id, entry->id, entry->name)) continue;
        if (notify.duration > 0)
            windows.push_back({entry->id, played.wall_from(0, notify.at, rate),
                               played.wall_from(0, notify.at + notify.duration, rate)});
        else
            points.push_back({entry->id, played.wall_from(0, notify.at, rate)});
    }
    if (windows.empty() && points.empty()) return false;
    end_held_effect_windows(cs, client_key, definition.id);
    const auto now = cs.ability_start.time_since_epoch().count() ? cs.ability_start
                                                                : std::chrono::steady_clock::now();
    held_effect_windows_.start(client_key, definition.id, windows, now);
    held_effect_windows_.start_points(client_key, definition.id, points, now);
    for (const auto& window : windows) cs.held_effects.add(definition.id, window.effect);
    drain_held_effect_windows(cs, addr, client_key);
    return true;
}

void GameServer::end_held_effect_windows(ClientState& cs, const std::string& client_key, uint64_t ability_id) {
    const auto now = std::chrono::steady_clock::now();
    const auto actor = character_actor(client_key);
    for (const auto& change : held_effect_windows_.cancel(client_key, ability_id))
        effects().release(actor, change.effect, client_key, now);
    (void)cs;
}

void GameServer::drain_held_effect_windows(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (!held_effect_windows_.holds(client_key, 0)) return;
    const auto now = std::chrono::steady_clock::now();
    const auto state = character_states_.snapshot(client_key);
    const auto actor = character_actor(client_key);
    if (!state || state->dead || !actor) {
        end_held_effect_windows(cs, client_key);
        return;
    }
    for (const auto& change : held_effect_windows_.due(client_key, now)) {
        // The state owns removal; its span does not rewrite the record's
        // infinite duration or the effect lifetime replicated to the client.
        if (change.apply)
            effects().put_on_caster(client_key, actor, change.ability, change.effect,
                                    {}, now);
        else
            effects().release(actor, change.effect, client_key, now);
    }
    (void)addr;
}

uint64_t GameServer::reflect_hit_branch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::world::ReactionEvent& event, uint64_t striker) {
    const auto* definition = ability_catalog().find(cs.last_trigger_ability);
    if (!definition || definition->name != "Tank_Reflect" || !cs.last_trigger_live
        || !aoc::abilities::held_by(cs.holding, definition->id)
        || !held_effect_windows_.holds(client_key, definition->id)) return false;
    const auto* timing = timing_catalog().find(definition->name);
    const auto* branches = cast_sections().branches().find(definition->name);
    const auto state = character_states_.snapshot(client_key);
    const auto item = cs.active_ability_items.find(definition->id);
    if (!timing || timing->steps.empty() || !branches || !state || state->dead
        || item == cs.active_ability_items.end()) return false;
    const auto index = cs.last_trigger_animation <= 0
        || static_cast<size_t>(cs.last_trigger_animation) >= timing->steps.size()
        ? size_t{0} : static_cast<size_t>(cs.last_trigger_animation);
    const auto& step = timing->steps[index];
    const auto played = timing->for_step(cs.last_trigger_animation);
    const auto rate = montage_speed(client_key, definition, cs.last_trigger_animation);
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration<double>(now - cs.ability_start).count();
    const auto actor = character_actor(client_key);
    // Only branch into ReflectSuccess (which ends held effect windows) while Tank_Reflect itself
    // is still standing (~1.0 s retail reflect window); after it expires, keep blocking cleanly
    // under Tank_Reflect_BlockMitigation + General_Block_FX_Reaction (#1976).
    if (const auto* reflect_effect = effect_records().find("Tank_Reflect");
        reflect_effect && !effects().holds(actor, reflect_effect->id)) {
        return 0;
    }
    auto incoming = event;
    incoming.owner_is_instigator = incoming.struck_is_instigator = actor == striker;
    const auto use = effects().use_of(*state, 1.0f, true);
    for (const auto& notify : step.conditional_branches) {
        const auto starts = played.wall_from(0, notify.at, rate);
        const auto ends = played.wall_from(0, notify.at + notify.duration, rate);
        if (elapsed < starts || elapsed >= ends) continue;
        for (const auto& conditional : branches->conditional) {
            // SDK EAbilitySystemHitEvent::OwnerIsHit=2.
            if (conditional.key != notify.key || conditional.predicted || !(conditional.hit_events & 2)) continue;
            const auto holds = effects().number_of(conditional.trigger, actor, now, conditional.record,
                                                   &use, nullptr, &incoming);
            if (!holds || *holds == 0) continue;
            const auto* branch = branches->anim_record(conditional.anim_branch_id);
            if (!branch) continue;
            const auto* variant = aoc::abilities::choose_variant(*branch, [&](const auto& candidate) {
                const auto value = effects().number_of(candidate.expression, actor, now, branch->record,
                                                        &use, nullptr, &incoming);
                return value && *value != 0;
            });
            if (!variant || !variant->timed) continue;
            // Native ExecuteAnimBranch writes the event context's Instigator
            // into the replicated item (docs/tank-fixes.md). Retail success
            // carries1894600, exactly the Minotaur that triggered the reflect.
            aoc::protocol::emit::ObjectReference source;
            if (const auto* npc = npc_combat().find(striker))
                source = {npc->actor_guid, npc->server_id, npc->randomizer};
            else if (const auto owner = pet_owner_of(striker)) {
                const auto* client = clients_.find(*owner);
                if (client && client->active_pet) {
                    const auto& pet = client->active_pet->actor;
                    source = {pet.ObjectId, pet.ServerId, pet.Randomizer};
                }
            }
            else if (const auto character = character_effects_.character_of(striker))
                if (const auto key = caster_of(*character)) source = pawn_reference(*key);
            if (!source.object_id) return false;
            if (!held_effect_windows_.consume_branch(client_key, definition->id)) return 0;
            if (!take_branch(cs, addr, client_key, *definition, cs.last_trigger_animation,
                              static_cast<float>(elapsed), elapsed, *variant, item->second, &source)) return 0;
            // A terminal branch ends on its own AnimEnd even while the
            // original key remains down. busy_until only extends holds;
            // retaining its original deadline would keep this use alive.
            cs.holding = {definition->id, cs.animation_free_at};
            cs.hold_cap = cs.animation_free_at;
            cs.cast_released = true;
            return definition->id;
        }
    }
    return false;
}

bool GameServer::cancel_reflect(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          int32_t instance) {
    const auto* definition = ability_catalog().find(cs.last_trigger_ability);
    if (!definition || definition->name != "Tank_Reflect" || !cs.last_trigger_live
        || instance != cs.last_trigger_instance) return false;
    const auto* branches = cast_sections().branches().find(definition->name);
    const auto* timing = timing_catalog().find(definition->name);
    const auto* own = ability_effect_catalog().find(definition->id);
    const auto item = cs.active_ability_items.find(definition->id);
    if (!branches || !timing || timing->steps.empty() || !own || item == cs.active_ability_items.end()) return false;
    const auto branch = std::find_if(branches->anim.begin(), branches->anim.end(),
                                     [](const auto& entry) { return entry.key == 1; });
    if (branch == branches->anim.end() || branch->variants.empty() || !branch->variants.front().timed) return false;
    const auto& variant = branch->variants.front();
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration<double>(now - cs.ability_start).count();
    take_off_held_effects(cs, addr, client_key, definition->id, "Reflect's exit branch");
    if (!take_branch(cs, addr, client_key, *definition, cs.last_trigger_animation,
                      static_cast<float>(elapsed), elapsed, variant, item->second)) return false;
    const auto plan = aoc::abilities::plan_branch(variant, cast_speed_stat(client_key, definition));
    const auto index = cs.last_trigger_animation <= 0
        || static_cast<size_t>(cs.last_trigger_animation) >= timing->steps.size()
        ? size_t{0} : static_cast<size_t>(cs.last_trigger_animation);
    std::vector<aoc::net::MontageEffectWindow> entered;
    for (const auto& notify : timing->steps[index].effects) {
        if (!(notify.duration > 0) || variant.start < notify.at || variant.start >= notify.at + notify.duration)
            continue;
        const auto effect = std::find_if(own->effects.begin(), own->effects.end(),
                                         [&](const auto& entry) { return entry.key == notify.key; });
        if (effect == own->effects.end() || !effect->id) continue;
        entered.push_back({effect->id, 0, plan.ends_after});
        cs.held_effects.add(definition->id, effect->id);
    }
    held_effect_windows_.start(client_key, definition->id, entered, now);
    drain_held_effect_windows(cs, addr, client_key);
    cs.holding = {definition->id, cs.animation_free_at};
    cs.hold_cap = cs.animation_free_at;
    cs.cast_released = true;
    return true;
}

void GameServer::drain_deferred_effect_costs(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    const auto now = std::chrono::steady_clock::now();
    for (size_t i = 0; i < cs.use_receipts.size(); ++i) {
        auto& receipt = cs.use_receipts[i];
        const bool hold_stood = aoc::net::hold_live(cs, receipt.ability, now);
        if (receipt.deferred_cost) {
            if (!receipt.consumes_at || now < *receipt.consumes_at) continue;
            const uint64_t ability_id = receipt.ability;
            const int32_t instance = receipt.instance;
            const auto* definition = ability_catalog().find(ability_id);
            const auto state = character_states_.snapshot(client_key);
            if (!definition || !state || state->dead) {
                receipt.deferred_cost = false;
                receipt.deferred_consume = false;
                continue;
            }
            // The notify belongs to this receipt, even when a later use has
            // taken the connection's payment/logging scratch fields.
            auto previous_quote = std::move(cs.use_cost);
            auto previous_paid = std::move(cs.use_paid);
            auto previous_trace = std::move(cs.current_use);
            auto previous_cuts = std::move(cs.held_cooldown_cuts);
            const auto previous_consuming = cs.consuming_ability;
            cs.use_paid.clear();
            cs.current_use.begin(instance);
            cs.held_cooldown_cuts.clear();
            // Consume once before invoking reactions, which can recurse.
            receipt.deferred_cost = false;
            receipt.deferred_consume = false;
            if (pay_for_use(client_key, *state, *definition, &cs)) {
                if (auto* kept = aoc::abilities::receipt_of(cs.use_receipts, ability_id, instance))
                    kept->paid = std::move(cs.use_paid);
                const auto before = caster_mark(client_key);
                cs.consuming_ability = ability_id;
                effects().ability_consumed(client_key, character_actor(client_key), ability_id,
                                           definition->tags, definition->name);
                cs.consuming_ability = 0;
                const bool reacted = caster_mark(client_key) != before;
                consume_breaks_effects(cs, addr, client_key);
                const auto charges = replicate_cooldown(cs, addr, client_key, *state, ability_id);
                if (auto* kept = aoc::abilities::receipt_of(cs.use_receipts, ability_id, instance)) {
                    kept->reacted = kept->reacted || reacted;
                    kept->charges = charges;
                }
                if (!cs.held_cooldown_cuts.empty()) apply_held_cooldown_cuts(cs, client_key, ability_id);
            } else {
                // Fortify's only price is all current Courage, so an admitted
                // native record is affordable even when that pool became zero.
                // Refuse changed/invalid runtime data rather than granting a
                // repeated payment or a fabricated fallback price.
                spdlog::warn("[Combat] {} could not consume its admitted {} (instance {})", client_key,
                              definition->name, instance);
                end_ability(cs, addr, client_key, ability_id);
            }
            cs.use_cost = std::move(previous_quote);
            cs.use_paid = std::move(previous_paid);
            cs.current_use = std::move(previous_trace);
            cs.held_cooldown_cuts = std::move(previous_cuts);
            cs.consuming_ability = previous_consuming;
            continue;
        }
        if (!receipt.deferred_consume || !receipt.consumes_at || !receipt.consumed(now, hold_stood)) continue;
        const uint64_t ability_id = receipt.ability;
        const int32_t instance = receipt.instance;
        const auto* definition = ability_catalog().find(ability_id);
        const auto state = character_states_.snapshot(client_key);
        receipt.deferred_consume = false;
        if (!definition || !state || state->dead) continue;
        auto previous_cuts = std::move(cs.held_cooldown_cuts);
        const auto previous_consuming = cs.consuming_ability;
        cs.held_cooldown_cuts.clear();
        const auto before = caster_mark(client_key);
        cs.consuming_ability = ability_id;
        effects().ability_consumed(client_key, character_actor(client_key), ability_id,
                                   definition->tags, definition->name);
        cs.consuming_ability = 0;
        if (auto* kept = aoc::abilities::receipt_of(cs.use_receipts, ability_id, instance))
            kept->reacted = kept->reacted || caster_mark(client_key) != before;
        consume_breaks_effects(cs, addr, client_key);
        if (!cs.held_cooldown_cuts.empty()) apply_held_cooldown_cuts(cs, client_key, ability_id);
        cs.held_cooldown_cuts = std::move(previous_cuts);
        cs.consuming_ability = previous_consuming;
    }
}
