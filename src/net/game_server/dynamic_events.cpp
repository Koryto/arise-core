// Out-of-line GameServer members split from dynamic_events.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/live_rates/data/live_rates.h"
#include "protocol/emit/actor_content_block.h"
#include "world/population_placements.h"

double GameServer::DynamicEventRelay::synchronized_seconds() { return server.synchronized_seconds(); }

double GameServer::DynamicEventRelay::wall_seconds() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

aoc::dynamic_events::EventGuid GameServer::DynamicEventRelay::new_guid() {
    const auto g = GameServer::new_commission_guid();
    return {g[0], g[1], g[2], g[3]};
}

std::optional<std::string> GameServer::DynamicEventRelay::stand_refusal() { return server.dynamic_event_stand_refusal(); }

bool GameServer::DynamicEventRelay::stand(const aoc::dynamic_events::EventStand& stand) { return server.dynamic_event_stand(stand); }

void GameServer::DynamicEventRelay::retire(const std::string& actor_id) { server.dynamic_event_retire(actor_id); }

void GameServer::DynamicEventRelay::run_opened(const aoc::dynamic_events::EventRun&) { server.dynamic_event_sync_global(); }

void GameServer::DynamicEventRelay::participants_changed(const aoc::dynamic_events::EventRun&) { server.dynamic_event_sync_global(); }

void GameServer::DynamicEventRelay::run_closed(const aoc::dynamic_events::EventRun& run) { server.dynamic_event_run_closed(run); }

std::vector<uint32_t> GameServer::DynamicEventRelay::joined(
    const std::string& key, const aoc::dynamic_events::EventRun& run, std::string_view toast_key, uint64_t toast_record) {
    return server.dynamic_event_joined(key, run, toast_key, toast_record);
}

void GameServer::DynamicEventRelay::left(
    const std::string& key, const aoc::dynamic_events::EventRun& run, std::string_view toast_key, uint64_t toast_record,
    const std::vector<uint32_t>& sent) {
    server.dynamic_event_left(key, run, toast_key, toast_record, sent);
}

void GameServer::DynamicEventRelay::progressed(const std::string& key, const aoc::dynamic_events::EventRun& run, std::vector<uint32_t>& sent) {
    server.dynamic_event_progressed(key, run, sent);
}

void GameServer::DynamicEventRelay::toast(
    const std::string& key, const aoc::dynamic_events::EventRun& run, const std::string& text, uint64_t record) {
    server.dynamic_event_data_toast(key, run, text, record);
}

void GameServer::DynamicEventRelay::log(const std::string& line) { spdlog::info("{}", line); }

// M2. A stage's field-32 item: the new ones go with the old ones still held, then the old ones go.
void GameServer::DynamicEventRelay::stage_opened(const aoc::dynamic_events::EventRun&, const aoc::dynamic_events::QuestRun&) {
    server.dynamic_event_sync_global(0, /*hold_deletes=*/true);
}

void GameServer::DynamicEventRelay::stage_closed(const aoc::dynamic_events::EventRun&, const aoc::dynamic_events::QuestRun&) {
    server.dynamic_event_sync_global();
}

void GameServer::DynamicEventRelay::markers(
    const std::string& key, const aoc::dynamic_events::EventRun& run, uint64_t quest, uint64_t objective,
    const std::vector<aoc::dynamic_events::MarkerCluster>& circles) {
    server.dynamic_event_markers(key, run, quest, objective, circles);
}

void GameServer::DynamicEventRelay::markers_removed(
    const std::string& key, const aoc::dynamic_events::EventRun& run, const std::vector<uint64_t>& objectives) {
    server.dynamic_event_markers_removed(key, run, objectives);
}

// Fields 2 + 3 + 4 in one block, the circles' deletes between the quest and its variables (pkt1327).
void GameServer::DynamicEventRelay::tracker(
    const std::string& key, const aoc::dynamic_events::EventRun& run, std::vector<uint32_t>& sent, const std::vector<uint64_t>& gone) {
    server.dynamic_event_progressed(key, run, sent, &gone);
}

std::optional<aoc::dynamic_events::Vec3> GameServer::DynamicEventRelay::actor_position(const std::string& actor_id) {
    return server.dynamic_event_actor_position(actor_id);
}

// M4b: a DefendNPC health tracker's members (DESIGN.md 2.3.9).
std::optional<double> GameServer::DynamicEventRelay::health_share(const std::string& actor_id) {
    return server.dynamic_event_health_share(actor_id);
}

std::optional<std::pair<double, double>> GameServer::DynamicEventRelay::cave_z_bounds(
    const aoc::dynamic_events::WorldLocation& location) {
    return server.dynamic_event_cave_z_bounds(location);
}

// M3: the reward stage's 240 and XP, and what a run's end does with what was not taken (dynamic_event_chests.inl).
void GameServer::DynamicEventRelay::reward_given(
    const std::string& key, const aoc::dynamic_events::EventRun& run, const aoc::dynamic_events::EventPlayerReward& reward, size_t first_slot) {
    server.dynamic_event_reward_given(key, run, reward, first_slot);
}

void GameServer::DynamicEventRelay::reward_unclaimed(
    const std::string& key, const aoc::dynamic_events::EventRun& run, const std::vector<aoc::dynamic_events::EventRewardStack>& stacks,
    bool to_backpack) {
    server.dynamic_event_reward_unclaimed(key, run, stacks, to_backpack);
}

// M4c: ApplyEffect / RemoveEffect on a participant's own actor, SetAlignment Combatant as the PvP flag's run hold (D21).
bool GameServer::DynamicEventRelay::effect_on(const std::string& key, const aoc::dynamic_events::EventRun&, uint64_t effect) {
    return server.dynamic_event_effect_on(key, effect);
}

void GameServer::DynamicEventRelay::effect_off(const std::string& key, const aoc::dynamic_events::EventRun&, uint64_t effect) {
    server.dynamic_event_effect_off(key, effect);
}

bool GameServer::DynamicEventRelay::alignment_on(const std::string& key, const aoc::dynamic_events::EventRun& run, uint64_t alignment) {
    return server.dynamic_event_alignment(key, run, alignment, true);
}

void GameServer::DynamicEventRelay::alignment_off(const std::string& key, const aoc::dynamic_events::EventRun& run, uint64_t alignment) {
    server.dynamic_event_alignment(key, run, alignment, false);
}

// The claimed chest: the character a connection plays, so a reward stage gives a quest instance once per character
// (a relog on a new connection is not given it again).
std::optional<std::string> GameServer::DynamicEventRelay::character_of(const std::string& key) {
    return server.character_states_.id_of(key);
}

bool GameServer::dynamic_events_enabled() const { return dynamic_events_ && dynamic_events_->config().enabled; }

std::optional<std::string> GameServer::dynamic_events_command_refusal() const {
    if (!dynamic_events_)
        return std::string("The world-event runtime does not run on this server (its start-up line in the log says why).");
    if (!dynamic_events_->config().enabled)
        return std::string("The world-event runtime is off on this server (config/world-events.json enabled false): "
                           "nothing of it runs and nothing changes. Its start-up line in the log says so.");
    return std::nullopt;
}

void GameServer::dynamic_events_start() {
    namespace de = aoc::dynamic_events;
    if (!config_.native_mode || is_relay_mode()) {
        // The line `!worldevent` points a GM to.
        spdlog::info("[WorldEvent] the world-event runtime does not run: {}",
                     !config_.native_mode ? "the server is not in native mode" : "this server is a relay");
        return;
    }
    try {
        const auto config_dir = aoc::util::resolve_runtime_directory("config");
        const auto events_config_dir = aoc::util::resolve_config_file("world-events.json").parent_path();
        auto settings = de::WorldEventConfig::load(events_config_dir);
        dynamic_event_catalog_ =
            std::make_unique<de::WorldEventCatalog>(de::WorldEventCatalog::load(config_.design_directory));
        de::EventRuntime::Options options;
        options.populations_dir = config_dir / "monsters" / "populations";
        options.state_path = config_.data_directory / "world-events-state.json";
        options.seed = aoc::util::random_seed64();
        const bool enabled = settings.enabled;
        const auto schedule = settings.schedule;
        const auto housekeeping = std::count_if(settings.modes.begin(), settings.modes.end(),
                                                [](const auto& mode) { return mode.second == "housekeeping"; });
        dynamic_events_ = std::make_unique<de::EventRuntime>(*dynamic_event_catalog_, std::move(settings),
                                                             dynamic_event_relay_, options);
        const auto& problems = dynamic_event_catalog_->problems();
        spdlog::info("[WorldEvent] {} events read from {}; the runtime is {} (config/world-events.json enabled), schedule "
                     "{}; {} reference(s) the data cannot resolve{}",
                     dynamic_event_catalog_->events().size(), (config_.design_directory / de::WorldEventCatalog::kFile).string(),
                     enabled ? "ON" : "off", schedule, problems.size(), problems.empty() ? "" : " (legacy predicates)");
        // The mode in one line (M2's scheduler runs it). The runtime's first tick names the slots it watches.
        if (enabled)
            spdlog::info("[WorldEvent] schedule {} (config/world-events.json): {}; {} housekeeping controller(s) (the "
                         "lockouts) start on their own crons whatever the mode. A GM's !worldevent schedule <mode> lasts "
                         "until a restart; !worldevent schedule shows the next starts",
                         schedule,
                         schedule == "retail"   ? "the scheduled events start on their retail calendar slots, and by GM start"
                         : schedule == "manual" ? "events start by GM command only (!worldevent start)"
                                                : "no event starts, not even by GM command",
                         housekeeping);
        // M3: what a reward roll reads -- the stat formulas, the item definitions, the glint tiers a corpse pays in.
        if (dynamic_events_->config().reward_chests) {
            ensure_stat_design();
            dynamic_events_->set_reward_design(stat_design_.get(), &design_catalogs().definitions,
                                               creature_loot().glint_tiers());
            spdlog::info("[WorldEvent] reward chests on (config/world-events.json reward_chests): {} glint tier(s), {}",
                         creature_loot().glint_tiers().size(),
                         stat_design_ ? "the stat formulas loaded" : "NO stat formulas (an XP formula is not evaluated)");
        }
        if (enabled) dynamic_events_->load_state();
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] the world-event runtime does not run: {}", error.what());
        dynamic_events_.reset();
        dynamic_event_catalog_.reset();
    }
}

void GameServer::dynamic_events_stop() {
    if (!dynamic_events_enabled()) return;
    try {
        dynamic_events_->save_state();
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] the state file could not be written at shutdown: {}", error.what());
    }
}

std::optional<std::string> GameServer::dynamic_event_stand_refusal() {
    if (!config_.native_mode) return std::string("the server is not in native mode");
    if (is_relay_mode()) return std::string("this server is a relay");
    if (!population_initialized_) return std::string("the world population is off on this server");
    return std::nullopt;
}

bool GameServer::dynamic_event_stand(const aoc::dynamic_events::EventStand& stand) {
    if (const auto why = dynamic_event_stand_refusal()) {
        spdlog::info("[WorldEvent] {} is not stood: {}", stand.actor_id, *why);
        return false;
    }
    if (stand.object) return dynamic_event_stand_chest(stand);  // a reward chest (M3, dynamic_event_chests.inl)
    if (!stand.blueprint) {
        spdlog::warn("[WorldEvent] {} ({}) is not stood: its class has no Blueprint this server opens", stand.actor_id,
                     stand.class_name);
        return false;
    }
    try {
        ensure_stat_design();
        if (!stat_design_) throw std::runtime_error("stat design data is missing");
        const auto definition = monster_spawns_.catalog(config_.monster_blueprints).find(stand.class_path);
        if (!definition || definition->class_path != stand.class_path)
            throw std::runtime_error("unsupported exact class_path: " + stand.class_path);
        aoc::world::NpcPlacement placement;
        placement.id = stand.actor_id;
        placement.archetype = definition->archetype;
        placement.monster_definition = definition;
        placement.body_radius_cm = definition->body_radius_cm;
        placement.role = aoc::world::NpcRole::Ambient;
        placement.region = "WORLDEVENT";
        placement.level = stand.level;
        if (stand.level_min < stand.level_max) placement.perception_level_range = {stand.level_min, stand.level_max};
        placement.elite_rank = definition->elite_rank_at(stand.level);
        placement.definition_guid = stand.definition_guid;
        placement.spawn_record = stand.spawn_record;  // the t230 instance a Kill objective's filter names
        placement.respawn_seconds = placement.respawn_seconds_min = placement.respawn_seconds_max = 0;
        // At its place's origin: from the landscape under its point (M4a, event_chest_ground.h), or from the open
        // structure's floor a trace down from its point meets over the landscape (a bridge's deck: M4c review issue 3);
        // M4b review issue 4: a point in the open further over the floor under it than a fall reaches, from that floor.
        const auto landscape = terrain().ground(stand.at_cm.x, stand.at_cm.y);
        const auto cave = creature_ai().collision.enabled && stand.place_origin_cm
                              ? aoc::dynamic_events::event_cave_bounds_cm(world_ground(), *stand.place_origin_cm)
                              : std::nullopt;
        const std::optional<double> cave_floor = cave ? std::optional<double>(cave->floor_z_cm) : std::nullopt;
        const double standing = aoc::world::standing_height_of(definition);
        const double body = aoc::world::creature_body_agent(definition->body_radius_cm, standing).height_cm;
        const double from_z =
            creature_ai().collision.enabled
                ? aoc::dynamic_events::event_stand_from_z_cm(world_ground(), stand.at_cm.x, stand.at_cm.y,
                                                             stand.at_cm.z, landscape, stand.on_landscape, standing,
                                                             body, cave_floor)
                : aoc::dynamic_events::event_stand_from_z_cm(stand.at_cm.z, landscape, stand.on_landscape, standing,
                                                             cave_floor);
        const auto spot = gm_authored_spot(definition, stand.at_cm.x, stand.at_cm.y, from_z, /*own_body=*/true);
        placement.x_cm = spot[0];
        placement.y_cm = spot[1];
        placement.z_cm = spot[2];
        placement.yaw_deg = stand.yaw_deg;
        // Retail applies t229 PopulationAsset aggro overrides over t230 instance overrides (#1427).
        if (const auto radius = ensure_population_placements().aggro_radius(stand.spawn_record, stand.definition_guid)) {
            placement.aggro_radius_override_cm = radius->first;
            placement.aggro_radius_from_asset = radius->second;
        } else {
            placement.aggro_radius_override_cm = stand.aggro_radius_cm;
        }
        placement.spawn_alignments = stand.alignments;
        placement.spawn_alignments_without_guids = stand.alignments_without_guids;
        placement.rare_spawn = stand.rare_spawn;
        placement.display_name = stand.display_name;
        placement.behaviour = aoc::world::MobBehaviour::Data;
        // Event bosses (Firebrand, Skla'Risha, Harbinger Commanders and Ancient Lords) carry boss status for boss corpse
        // timing, cosmetic drops and gear gates; world-boss events and ER5 event bosses also take world_boss_health and
        // world_boss_damage.
        const auto* run = dynamic_events_ ? dynamic_events_->run(stand.run) : nullptr;
        const bool is_wb_event = run && run->event &&
                                 aoc::dynamic_events::EventRuntime::is_world_boss_event(run->event->name);
        placement.boss = (placement.elite_rank >= 4) || is_wb_event;
        placement.world_boss_tuned = is_wb_event || placement.elite_rank >= 5;
        if (placement.boss || placement.world_boss_tuned || definition->always_relevant) {
            placement.interact_info.exact_location_spawn = true;
        }
        const auto& entry = stand_placed_creature(std::move(placement));
        const auto actor = entry.guids.actor.ObjectId;
        npc_scan_grid_.built = false;  // gathered again at the next ask, as a GM spawn is
        dynamic_event_actors_[stand.actor_id] = actor;
        dynamic_event_actor_ids_[actor] = stand.actor_id;
        dynamic_event_hold_slot(stand);
        return true;
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] {} ({}) cannot be stood: {}", stand.actor_id, stand.class_name, error.what());
        return false;
    }
}

void GameServer::dynamic_event_hold_slot(const aoc::dynamic_events::EventStand& stand) {
    if (!stand.spawn_record) return;
    if (!population_event_holds_.indexed()) {  // the first stand: every slot by the instances it may stand
        for (const auto& [actor, entry] : population_actors_)
            population_event_holds_.add_slot(entry.placement.spawn_slot, entry.placement.spawn_record,
                                             entry.placement.x_cm, entry.placement.y_cm);
        for (const auto& [point, placement] : population_parked_)  // waiting for a successor, no actor on it
            population_event_holds_.add_slot(placement.spawn_slot, placement.spawn_record, placement.x_cm,
                                             placement.y_cm);
        for (const auto& [slot, choices] : population_alternatives_)
            for (const auto& choice : choices)
                population_event_holds_.add_slot(slot, choice.placement.spawn_record, choice.placement.x_cm,
                                                 choice.placement.y_cm);
    }
    // The holder is the book's slot (`wevt-<run>-<slot>`), so its respawned creatures keep the hold it took.
    const auto holder = stand.actor_id.substr(0, stand.actor_id.rfind('#'));
    const auto slot =
        population_event_holds_.hold(stand.run, holder, stand.spawn_record, stand.at_cm.x, stand.at_cm.y);
    if (!slot) return;
    spdlog::info("[WorldEvent] {} stands on population slot {}: the world's creature there is held out while {} "
                 "stands (#1352)", stand.actor_id, *slot, holder);
    judge_population_slot(*slot);
}

void GameServer::dynamic_event_release_slots() {
    for (const auto& holder : population_event_holds_.holder_keys()) {
        if (dynamic_events_ && dynamic_events_->book().stands_again(holder)) continue;
        if (const auto slot = population_event_holds_.release_holder(holder)) {
            spdlog::info("[WorldEvent] {} is down for good: population slot {} stands the world's own again", holder,
                         *slot);
            judge_population_slot(*slot);
        }
    }
}

void GameServer::dynamic_event_forget_actor(uint64_t actor) {
    const auto id = dynamic_event_actor_ids_.find(actor);
    if (id != dynamic_event_actor_ids_.end()) {
        dynamic_event_actors_.erase(id->second);
        dynamic_event_actor_ids_.erase(id);
    }
    dynamic_event_retire_pending_.erase(actor);
    dynamic_event_credit_.erase(actor);
}

void GameServer::dynamic_event_retire(const std::string& actor_id) {
    if (dynamic_event_retire_chest(actor_id)) return;  // a reward chest: closed everywhere at once
    const auto found = dynamic_event_actors_.find(actor_id);
    if (found == dynamic_event_actors_.end()) return;
    const auto actor = found->second;
    if (!population_actors_.count(actor)) {  // its corpse went already
        dynamic_event_forget_actor(actor);
        return;
    }
    const auto* npc = npc_combat_.find(actor);
    if (npc && !npc->alive() && mob_corpses_.count(actor)) {
        dynamic_event_retire_pending_.insert(actor);
        return;
    }
    retire_placed_creature(actor, "its world event retired it");
    dynamic_event_forget_actor(actor);
}

void GameServer::dynamic_event_sweep_corpses() {
    for (auto it = dynamic_event_retire_pending_.begin(); it != dynamic_event_retire_pending_.end();) {
        const auto actor = *it++;
        if (!population_actors_.count(actor)) {
            dynamic_event_forget_actor(actor);
            continue;
        }
        if (mob_corpses_.count(actor)) continue;
        retire_placed_creature(actor, "its world event retired it; its corpse is gone");
        dynamic_event_forget_actor(actor);
    }
}

void GameServer::note_dynamic_event_credit(const std::string& client_key, uint64_t killed) {
    if (!dynamic_event_actor_ids_.count(killed)) return;
    auto& keys = dynamic_event_credit_[killed];
    if (std::find(keys.begin(), keys.end(), client_key) == keys.end()) keys.push_back(client_key);
}

void GameServer::note_dynamic_event_deaths(const std::vector<uint64_t>& deaths) {
    if (dynamic_event_actor_ids_.empty()) return;
    bool any = false;
    for (const auto actor : deaths) {
        const auto id = dynamic_event_actor_ids_.find(actor);
        if (id == dynamic_event_actor_ids_.end()) continue;
        const auto actor_id = id->second;
        npc_combat_.never_respawn(actor);
        if (const auto* npc = npc_combat_.find(actor); npc && npc->died_at.time_since_epoch().count() != 0)
            ensure_population_corpse(actor, npc->died_at);
        std::vector<std::string> credited;
        if (const auto c = dynamic_event_credit_.find(actor); c != dynamic_event_credit_.end()) {
            credited = std::move(c->second);
            dynamic_event_credit_.erase(c);
        }
        if (!dynamic_events_) continue;
        try {
            dynamic_events_->note_death(actor_id, credited);
            any = true;
        } catch (const std::exception& error) {
            spdlog::warn("[WorldEvent] the death of {} could not be counted: {}", actor_id, error.what());
        }
    }
    if (any) dynamic_event_sync_global();
}

std::optional<double> GameServer::dynamic_event_health_share(const std::string& actor_id) {
    const auto found = dynamic_event_actors_.find(actor_id);
    if (found == dynamic_event_actors_.end()) return std::nullopt;
    const auto* npc = npc_combat_.find(found->second);
    if (!npc || npc->max_health <= 0) return std::nullopt;
    return std::clamp(static_cast<double>(npc->health) / static_cast<double>(npc->max_health), 0.0, 1.0);
}

std::optional<std::pair<double, double>> GameServer::dynamic_event_cave_z_bounds(
    const aoc::dynamic_events::WorldLocation& location) {
    if (!creature_ai().collision.enabled || !location.origin) return std::nullopt;
    const auto cave = aoc::dynamic_events::event_cave_bounds_cm(world_ground(), *location.origin);
    if (!cave) return std::nullopt;
    double low = cave->floor_z_cm - 1500.0;
    double high = cave->ceiling_z_cm;
    if (location.extents) {
        low = std::min(low, location.extents->min.z);
        high = std::max(high, location.extents->max.z);
    }
    return std::pair{low, high};
}

bool GameServer::dynamic_event_effect_on(const std::string& key, uint64_t effect) {
    const uint64_t actor = clients_.find(key) ? character_actor(key) : 0;
    if (!actor || effects().holds(actor, effect)) return false;
    return effects().put_on_caster(key, actor, 0, effect, "", std::chrono::steady_clock::now());
}

void GameServer::dynamic_event_effect_off(const std::string& key, uint64_t effect) {
    const uint64_t actor = clients_.find(key) ? character_actor(key) : 0;
    if (actor) effects().release(actor, effect, key, std::chrono::steady_clock::now());
}

bool GameServer::dynamic_event_alignment(const std::string& key, const aoc::dynamic_events::EventRun& run, uint64_t alignment,
                             bool on) {
    if (!alignment || alignment != pvp_relay_.alignment_named(aoc::pvp::tier_name(aoc::pvp::PvpTier::Combatant)))
        return false;
    const auto* cs = clients_.find(key);
    std::string char_id = cs ? cs->char_id : std::string();
    if (const auto held = dynamic_event_held_chars_.find(key);
        char_id.empty() && !on && held != dynamic_event_held_chars_.end())
        char_id = held->second;  // gone already: the hold comes off the character it was put on
    if (char_id.empty() || !run.quest_run) return false;
    const auto name = character_states_.read(key, [](const auto& c) { return c.identity().name; }).value_or(char_id);
    const auto& g = run.quest_run->root().guid;
    const aoc::pvp::InstanceGuid guid{g.a, g.b, g.c, g.d};
    const auto outcome =
        on ? pvp_flags_.run_enter(key, char_id, name, guid) : pvp_flags_.run_leave(key, char_id, name, guid);
    if (!outcome.refused.empty())
        spdlog::info("[worldevent {} run {}] Combatant {} {}: {}", run.event ? run.event->name : "?", run.id,
                     on ? "for" : "off", key, outcome.refused);
    if (on && outcome.refused.empty()) dynamic_event_held_chars_[key] = char_id;
    if (on) end_respawn_protection_if_flagged(key);   // a run's Combatant is a flagged one: the respawn buff requires !IsCombatant
    if (!on && pvp_flags_.state(char_id).runs.empty()) dynamic_event_held_chars_.erase(key);
    return outcome.refused.empty();
}

void GameServer::note_dynamic_event_gather(const std::string& client_key, uint64_t interaction) {
    if (!dynamic_events_) return;
    try {
        dynamic_events_->note_deed(client_key, aoc::dynamic_events::WorldObjectiveType::Gather, interaction);
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] the harvest of {} could not be counted: {}", client_key, error.what());
    }
}

std::optional<aoc::dynamic_events::Vec3> GameServer::dynamic_event_actor_position(const std::string& actor_id) {
    // A reward chest: where it rests, its press measured from there.
    if (const auto chest = dynamic_event_chests_.find(actor_id); chest != dynamic_event_chests_.end())
        return aoc::dynamic_events::Vec3{chest->second.placement.x_cm, chest->second.placement.y_cm,
                                         chest->second.placement.z_cm};
    const auto found = dynamic_event_actors_.find(actor_id);
    if (found == dynamic_event_actors_.end()) return std::nullopt;
    const auto* npc = npc_combat_.find(found->second);
    if (!npc || !npc->alive()) return std::nullopt;
    return aoc::dynamic_events::Vec3{npc->x, npc->y, npc->floor_cm()};
}

std::map<uint32_t, aoc::dynamic_events::GlobalQuestItem> GameServer::dynamic_event_items_now(uint64_t closing) {
    namespace de = aoc::dynamic_events;
    std::map<uint32_t, de::GlobalQuestItem> out;
    if (dynamic_events_) {
        for (const auto* run : dynamic_events_->live_runs()) {
            if (run->id == closing) continue;
            const auto participants = static_cast<int32_t>(dynamic_events_->membership().count(run->id));
            for (const auto* quest : de::EventQuestWire::held_quests(*run)) {
                auto [it, fresh] = dynamic_event_item_ids_.try_emplace(quest->guid, 0);
                if (fresh) it->second = dynamic_event_next_item_++;
                out[it->second] = de::EventQuestWire::global_item(*run, *quest, participants);
            }
        }
    }
    for (const auto& item : relic_world_spawns_.global_quest_items()) {
        const de::EventGuid guid{item.instance[0], item.instance[1], item.instance[2], item.instance[3]};
        auto [it, fresh] = dynamic_event_item_ids_.try_emplace(guid, 0);
        if (fresh) it->second = dynamic_event_next_item_++;
        out[it->second] = item;
    }
    return out;
}

aoc::protocol::emit::BunchWriter GameServer::dynamic_event_field_block(const aoc::protocol::emit::BunchWriter& payload) {
    using aoc::dynamic_events::GlobalQuestCodec;
    return aoc::protocol::emit::actor_content_block(
        {{GlobalQuestCodec::kFieldIndex, &payload, GlobalQuestCodec::kFieldMax}});
}

void GameServer::dynamic_event_sync_global(uint64_t closing, bool hold_deletes) {
    namespace de = aoc::dynamic_events;
    if (!dynamic_events_ && dynamic_event_items_.empty() && !relic_world_spawns_.has_map_markers()) return;
    auto want = dynamic_event_items_now(closing);
    if (hold_deletes)
        for (const auto& [id, item] : dynamic_event_items_) want.try_emplace(id, item);
    std::vector<uint32_t> deleted;
    std::vector<de::GlobalQuestChange> changed;
    for (const auto& [id, item] : dynamic_event_items_)
        if (!want.count(id)) deleted.push_back(id);
    for (const auto& [id, item] : want) {
        const auto held = dynamic_event_items_.find(id);
        if (held == dynamic_event_items_.end()) {
            changed.push_back(de::GlobalQuestCodec::change(id, item, de::GlobalQuestCodec::kAllHandles));
            continue;
        }
        if (held->second == item) continue;
        auto count_only = held->second;
        count_only.participants = item.participants;
        changed.push_back(de::GlobalQuestCodec::change(
            id, item, count_only == item ? de::GlobalQuestCodec::kParticipantsOnly : de::GlobalQuestCodec::kAllHandles));
    }
    if (deleted.empty() && changed.empty()) return;
    for (const auto id : deleted)
        for (auto it = dynamic_event_item_ids_.begin(); it != dynamic_event_item_ids_.end(); ++it)
            if (it->second == id) {
                dynamic_event_item_ids_.erase(it);
                break;
            }
    dynamic_event_items_ = std::move(want);
    size_t told = 0, failed = 0;
    for (auto& [client_key, cs] : clients_) {
        if (cs.bot || !cs.global_quest_open) continue;
        const uint32_t base = cs.global_quest_key;
        bool sent = false;
        if (base < de::GlobalQuestCodec::kLastArrayKey) {
            try {
                const auto payload =
                    de::GlobalQuestCodec::delta(base + 1, static_cast<int32_t>(base), deleted, changed);
                sent = send_reliable_blocks(cs, cs.addr, client_key, kGameStateChannel, dynamic_event_field_block(payload));
            } catch (const std::exception& error) {
                spdlog::warn("[WorldEvent] field 32 for {} could not be written: {}", client_key, error.what());
            }
        }
        if (sent) {
            cs.global_quest_key = base + 1;
            ++told;
        } else {
            cs.global_quest_open = false;  // out of the chain until its next world entry
            cs.global_quest_key = 0;
            ++failed;
        }
    }
    spdlog::info("[WorldEvent] GameState field 32: {} item(s) added or changed, {} deleted, {} live; to {} connection(s){}",
                 changed.size(), deleted.size(), dynamic_event_items_.size(), told,
                 failed ? fmt::format(", {} NOT sent (out of the chain until their next world entry)", failed) : "");
}

void GameServer::send_dynamic_event_table(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    namespace de = aoc::dynamic_events;
    cs.global_quest_open = false;
    cs.global_quest_key = 0;
    if ((!dynamic_events_enabled() && !relic_world_spawns_.rules().map_marker) || cs.bot) return;
    dynamic_event_sync_global();  // the list as it stands now
    if (dynamic_event_items_.empty()) {
        cs.global_quest_open = true;
        return;
    }
    std::vector<de::GlobalQuestChange> all;
    for (const auto& [id, item] : dynamic_event_items_)
        all.push_back(de::GlobalQuestCodec::change(id, item, de::GlobalQuestCodec::kAllHandles));
    bool sent = false;
    try {
        sent = send_reliable_blocks(cs, addr, client_key, kGameStateChannel,
                                    dynamic_event_field_block(de::GlobalQuestCodec::delta(1, 0, {}, all)));
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] field 32 for {} could not be written: {}", client_key, error.what());
    }
    if (sent) {
        cs.global_quest_open = true;
        cs.global_quest_key = 1;
    }
    spdlog::info("[WorldEvent] GameState field 32 at {}'s world entry: {} live world quest(s){}", client_key, all.size(),
                 sent ? "" : ", NOT sent");
}

void GameServer::dynamic_event_run_closed(const aoc::dynamic_events::EventRun& run) {
    const auto freed = population_event_holds_.release(run.id);
    for (const auto& slot : freed) judge_population_slot(slot);
    if (!freed.empty())
        spdlog::info("[WorldEvent] run {} ended: {} population slot(s) it stood on stand the world's own again", run.id,
                     freed.size());
    dynamic_event_sync_global(run.id);
    dynamic_event_all_time_.erase(run.id);
}

std::optional<aoc::protocol::emit::BunchWriter> GameServer::dynamic_event_toast_block(ClientState& cs, const std::string& title,
                                                                          std::string_view key, uint64_t record,
                                                                          uint32_t& item) {
    namespace emit = aoc::protocol::emit;
    if (cs.callouts.full()) return std::nullopt;
    const auto callout = aoc::dynamic_events::EventQuestWire::toast(
        title, key, record, emit::CalloutCodec::ticks_of(std::chrono::system_clock::now()), new_commission_guid());
    const auto next = cs.callouts.next();
    item = next.item_id;
    return controller_rpc_block(emit::CalloutCodec::kCalloutQueueReplicationField,
                                emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id, callout));
}

void GameServer::dynamic_event_toast_sent(ClientState& cs, const std::string& client_key, uint32_t item) {
    cs.callouts.added();
    dynamic_event_toast_removals_[client_key].emplace_back(std::chrono::steady_clock::now() + kDynamicEventToastLife, item);
}

void GameServer::dynamic_event_remove_toasts() {
    const auto now = std::chrono::steady_clock::now();
    for (auto it = dynamic_event_toast_removals_.begin(); it != dynamic_event_toast_removals_.end();) {
        auto* cs = clients_.find(it->first);
        if (!cs) {
            it = dynamic_event_toast_removals_.erase(it);
            continue;
        }
        auto& pending = it->second;
        for (auto p = pending.begin(); p != pending.end();) {
            if (p->first > now) {
                ++p;
                continue;
            }
            const auto next = cs->callouts.next();
            const auto payload = aoc::protocol::emit::CalloutQueueCodec::remove_item(
                p->second, next.array_key, static_cast<uint32_t>(next.base_key));
            if (send_reliable_blocks(*cs, cs->addr, it->first, kControllerChannel,
                                     controller_rpc_block(aoc::protocol::emit::CalloutCodec::kCalloutQueueReplicationField,
                                                          payload)))
                cs->callouts.added();
            p = pending.erase(p);
        }
        it = pending.empty() ? dynamic_event_toast_removals_.erase(it) : std::next(it);
    }
}

uint32_t GameServer::dynamic_event_replication_id(ClientState& cs, const aoc::dynamic_events::EventGuid& instance) {
    const auto key = "wevt:" + instance.text();
    const auto it = cs.quests.ids.find(key);
    if (it != cs.quests.ids.end()) return it->second;
    return cs.quests.ids[key] = cs.quests.next_id++;
}

void GameServer::dynamic_event_forget_ids(ClientState& cs, const std::string& client_key, const std::vector<uint32_t>& ids) {
    for (auto it = cs.quests.ids.begin(); it != cs.quests.ids.end();) {
        const bool ours = it->first.rfind("wevt:", 0) == 0 &&
                          std::find(ids.begin(), ids.end(), it->second) != ids.end();
        it = ours ? cs.quests.ids.erase(it) : std::next(it);
    }
    if (const auto shapes = dynamic_event_shapes_.find(client_key); shapes != dynamic_event_shapes_.end()) {
        for (const auto id : ids) shapes->second.erase(id);
        if (shapes->second.empty()) dynamic_event_shapes_.erase(shapes);
    }
}

std::optional<GameServer::DynamicEventFields> GameServer::dynamic_event_fields(ClientState& cs, const std::string& client_key,
                                                       const aoc::dynamic_events::EventRun& run,
                                                       const std::vector<uint32_t>& held, bool whole,
                                                       const std::vector<uint32_t>& circle_deletes) {
    namespace de = aoc::dynamic_events;
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return std::nullopt;
    const auto character = emit::CharacterGuidCodec::parse(state->identity.id);
    if (!character) return std::nullopt;
    de::EventQuestWire::Viewer viewer;
    viewer.character = *character;
    viewer.participants = static_cast<int32_t>(dynamic_events_->membership().count(run.id));
    viewer.all_time = static_cast<int32_t>(dynamic_event_all_time_[run.id].size());
    // DESIGN.md D4, risk R2: the zone as a RadiusArea circle should the retail SpecificLocations one not draw.
    viewer.zone_display = dynamic_events_->config().zone_fallback_display1 ? de::EventQuestWire::kZoneDisplayRadiusArea
                                                                           : de::EventQuestWire::kZoneDisplayRetail;
    emit::QuestFastArray<emit::QuestInstanceWire> quests;
    emit::QuestFastArray<emit::QuestVariablesWire> variables;
    quests.base_key = static_cast<int32_t>(cs.quests.cache_key);
    quests.array_key = cs.quests.cache_key + 1;
    variables.base_key = static_cast<int32_t>(cs.quests.variables_key);
    variables.array_key = cs.quests.variables_key + 1;
    DynamicEventFields out;
    const auto& catalog = dynamic_events_->catalog();
    const auto shapes = dynamic_event_shapes_.find(client_key);
    viewer.definitions = &design_catalogs().definitions;
    for (const auto* quest : de::EventQuestWire::held_quests(run)) {
        const auto id = dynamic_event_replication_id(cs, quest->guid);
        out.ids.push_back(id);
        // M3: the viewer's copy of the quest's reward, kept alive while this quest is written.
        const auto reward = dynamic_events_->quest_reward(run, *quest, client_key);
        viewer.reward = reward ? &*reward : nullptr;
        auto shape = de::EventQuestWire::tracker_shape(*quest, viewer);
        const bool sent_already = !whole && shapes != dynamic_event_shapes_.end() && [&] {
            const auto it = shapes->second.find(id);
            return it != shapes->second.end() && it->second == shape;
        }();
        if (!sent_already) {
            quests.changed.push_back({id, de::EventQuestWire::quest_instance(catalog, run, *quest, viewer)});
            out.shapes.emplace(id, std::move(shape));
        }
        // The success tick: a stage's outcome row goes as the runtime shows it (EventRun::outcome_shown).
        variables.changed.push_back(
            {id, de::EventQuestWire::quest_variables(catalog, *quest, run.outcome_shown.count(quest->guid) != 0)});
        viewer.reward = nullptr;
    }
    for (const auto id : held)
        if (std::find(out.ids.begin(), out.ids.end(), id) == out.ids.end()) {
            quests.deleted.push_back(id);
            variables.deleted.push_back(id);
        }
    out.with_quests = !quests.changed.empty() || !quests.deleted.empty();
    emit::QuestFastArray<emit::QuestObjectiveMarkerWire> circles;
    circles.base_key = static_cast<int32_t>(cs.quests.markers_key);
    circles.array_key = cs.quests.markers_key + 1;
    for (const auto id : circle_deletes)
        if (cs.quests.marker_ids.count(id)) circles.deleted.push_back(id);
    out.circles_deleted = circles.deleted;
    const auto f2 = emit::QuestCodec::quest_cache(quests);
    const auto f3 = emit::QuestCodec::marker_cache(circles);
    const auto f4 = emit::QuestCodec::variables_array(variables);
    std::vector<std::pair<uint32_t, const emit::BunchWriter*>> fields;
    if (out.with_quests) fields.push_back({emit::QuestCodec::kQuestCacheField, &f2});
    if (!out.circles_deleted.empty()) fields.push_back({emit::QuestCodec::kMarkerCacheField, &f3});
    fields.push_back({emit::QuestCodec::kVariablesField, &f4});
    out.block = emit::QuestCodec::component_block(quest_component_guid(client_key), emit::QuestCodec::fields(fields));
    return out;
}

void GameServer::dynamic_event_fields_sent(ClientState& cs, const std::string& client_key, DynamicEventFields& fields) {
    if (fields.with_quests) cs.quests.cache_key += 1;
    cs.quests.variables_key += 1;
    auto& shapes = dynamic_event_shapes_[client_key];
    for (auto& [id, shape] : fields.shapes) shapes[id] = std::move(shape);
    if (!fields.circles_deleted.empty()) dynamic_event_circles_gone(cs, client_key, fields.circles_deleted);
}

const std::string& GameServer::dynamic_event_title(const aoc::dynamic_events::EventRun& run) {
    return run.quest && !run.quest->title.empty() ? run.quest->title : run.event->title;
}

bool GameServer::dynamic_event_send_pair(ClientState& cs, const std::string& client_key,
                             const std::optional<aoc::protocol::emit::BunchWriter>& first,
                             const aoc::protocol::emit::BunchWriter* second) {
    aoc::protocol::emit::BunchWriter bunch;
    if (first) bunch.write_bit_range(first->data(), 0, first->bit_pos());
    if (second) bunch.write_bit_range(second->data(), 0, second->bit_pos());
    if (bunch.bit_pos() == 0) return true;
    return send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel, bunch);
}

std::vector<uint32_t> GameServer::dynamic_event_joined(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                                           std::string_view toast_key, uint64_t toast_record) {
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || !dynamic_events_) return {};
    dynamic_event_all_time_[run.id].insert(client_key);
    try {
        if (!cs->quests.exported && !(cs->quests.exported = export_quest_component(*cs, client_key))) {
            spdlog::warn("[WorldEvent] {} joins {}: the quest component could not be exported, no tracker", client_key,
                         run.event->name);
            return {};
        }
        auto fields = dynamic_event_fields(*cs, client_key, run, {}, /*whole=*/true);
        uint32_t toast_item = 0;
        const auto toast = dynamic_event_toast_block(*cs, dynamic_event_title(run), toast_key, toast_record, toast_item);
        const bool sent = dynamic_event_send_pair(*cs, client_key, toast, fields ? &fields->block : nullptr);
        if (sent && toast) dynamic_event_toast_sent(*cs, client_key, toast_item);
        if (sent && fields) dynamic_event_fields_sent(*cs, client_key, *fields);
        spdlog::info("[WorldEvent] {} joins {} run {}: the toast {}{}{}", client_key, run.event->name, run.id, toast_key,
                     fields ? fmt::format(" and fields 2 + 4 ({} quest(s))", fields->ids.size())
                            : std::string(" (no tracker: the character has no FGuid id)"),
                     sent ? "" : ", NOT sent");
        return sent && fields ? fields->ids : std::vector<uint32_t>{};
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] {} joins {}: the join could not be written: {}", client_key, run.event->name,
                     error.what());
        return {};
    }
}

void GameServer::dynamic_event_left(const std::string& client_key, const aoc::dynamic_events::EventRun& run, std::string_view toast_key,
                        uint64_t toast_record, const std::vector<uint32_t>& sent) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot) return;
    try {
        // Every circle of the run goes with the leave: those the runtime named (markers_removed) and any other.
        if (const auto drops = dynamic_event_circle_drops_.find(client_key); drops != dynamic_event_circle_drops_.end()) {
            std::erase_if(drops->second, [&run](const auto& drop) { return drop.first == run.id; });
            if (drops->second.empty()) dynamic_event_circle_drops_.erase(drops);
        }
        const auto circles = cs->quests.exported ? dynamic_event_held_circles(*cs, client_key, run, nullptr)
                                                 : std::vector<uint32_t>{};
        std::optional<emit::BunchWriter> deletes;
        if ((!sent.empty() || !circles.empty()) && cs->quests.exported) {
            emit::QuestFastArray<emit::QuestInstanceWire> quests;
            emit::QuestFastArray<emit::QuestObjectiveMarkerWire> markers;
            emit::QuestFastArray<emit::QuestVariablesWire> variables;
            quests.base_key = static_cast<int32_t>(cs->quests.cache_key);
            quests.array_key = cs->quests.cache_key + 1;
            quests.deleted = sent;
            markers.base_key = static_cast<int32_t>(cs->quests.markers_key);
            markers.array_key = cs->quests.markers_key + 1;
            markers.deleted = circles;
            variables.base_key = static_cast<int32_t>(cs->quests.variables_key);
            variables.array_key = cs->quests.variables_key + 1;
            variables.deleted = sent;
            const auto f2 = emit::QuestCodec::quest_cache(quests);
            const auto f3 = emit::QuestCodec::marker_cache(markers);
            const auto f4 = emit::QuestCodec::variables_array(variables);
            std::vector<std::pair<uint32_t, const emit::BunchWriter*>> fields;
            if (!sent.empty()) fields.push_back({emit::QuestCodec::kQuestCacheField, &f2});
            if (!circles.empty()) fields.push_back({emit::QuestCodec::kMarkerCacheField, &f3});
            if (!sent.empty()) fields.push_back({emit::QuestCodec::kVariablesField, &f4});
            deletes.emplace(emit::QuestCodec::component_block(quest_component_guid(client_key),
                                                              emit::QuestCodec::fields(fields)));
        }
        uint32_t toast_item = 0;
        const auto toast = dynamic_event_toast_block(*cs, dynamic_event_title(run), toast_key, toast_record, toast_item);
        const bool ok = dynamic_event_send_pair(*cs, client_key, toast, deletes ? &*deletes : nullptr);
        if (ok && toast) dynamic_event_toast_sent(*cs, client_key, toast_item);
        if (ok && deletes && !sent.empty()) {
            cs->quests.cache_key += 1;
            cs->quests.variables_key += 1;
            dynamic_event_forget_ids(*cs, client_key, sent);
        }
        if (ok && deletes && !circles.empty()) dynamic_event_circles_gone(*cs, client_key, circles);
        spdlog::info("[WorldEvent] {} leaves {} run {}: the toast {} and {} delete(s){}{}", client_key, run.event->name,
                     run.id, toast_key, deletes ? sent.size() : 0,
                     deletes && !circles.empty() ? fmt::format(", {} circle item(s) off the map", circles.size()) : "",
                     ok ? "" : ", NOT sent");
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] {} leaves {}: the leave could not be written: {}", client_key, run.event->name,
                     error.what());
    }
}

void GameServer::dynamic_event_progressed(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                              std::vector<uint32_t>& sent, const std::vector<uint64_t>* gone) {
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || !dynamic_events_) return;
    try {
        if (!cs->quests.exported && !(cs->quests.exported = export_quest_component(*cs, client_key))) return;
        std::vector<uint32_t> circles;
        if (gone && !gone->empty()) circles = dynamic_event_held_circles(*cs, client_key, run, gone);
        auto fields = dynamic_event_fields(*cs, client_key, run, sent, false, circles);
        if (!fields) return;
        if (!send_reliable_blocks(*cs, cs->addr, client_key, kControllerChannel, fields->block)) {
            spdlog::warn("[WorldEvent] {}'s tracker for {} run {} NOT sent", client_key, run.event->name, run.id);
            return;
        }
        if (!fields->circles_deleted.empty())
            spdlog::info("[WorldEvent] {}'s tracker for {} run {}: fields {}3 + 4, {} circle item(s) off the map",
                         client_key, run.event->name, run.id, fields->with_quests ? "2 + " : "",
                         fields->circles_deleted.size());
        dynamic_event_fields_sent(*cs, client_key, *fields);
        std::vector<uint32_t> gone;
        for (const auto id : sent)
            if (std::find(fields->ids.begin(), fields->ids.end(), id) == fields->ids.end()) gone.push_back(id);
        dynamic_event_forget_ids(*cs, client_key, gone);
        sent = std::move(fields->ids);
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] {}'s tracker for {} could not be written: {}", client_key, run.event->name, error.what());
    }
}

uint32_t GameServer::dynamic_event_marker_id(ClientState& cs, const aoc::dynamic_events::EventGuid& objective_instance) {
    const auto key = "wevt-marker:" + objective_instance.text();
    const auto it = cs.quests.ids.find(key);
    if (it != cs.quests.ids.end()) return it->second;
    return cs.quests.ids[key] = cs.quests.next_id++;
}

std::optional<uint32_t> GameServer::dynamic_event_current_circle(ClientState& cs, const aoc::dynamic_events::EventRun& run,
                                                     uint64_t objective) {
    const auto m = run.markers.find(objective);
    if (m == run.markers.end() || !run.quest_run) return std::nullopt;
    const auto* q = run.quest_run->quest(m->second.quest);
    const auto* s = q ? q->objective(objective) : nullptr;
    if (!s) return std::nullopt;
    const auto it = cs.quests.ids.find("wevt-marker:" + s->guid.text());
    if (it == cs.quests.ids.end()) return std::nullopt;
    return it->second;
}

std::vector<uint32_t> GameServer::dynamic_event_held_circles(ClientState& cs, const std::string& client_key,
                                                 const aoc::dynamic_events::EventRun& run,
                                                 const std::vector<uint64_t>* objectives) {
    std::vector<uint32_t> out;
    const auto held = dynamic_event_circles_.find(client_key);
    if (held == dynamic_event_circles_.end()) return out;
    for (const auto& [id, circle] : held->second) {
        if (circle.run != run.id || !cs.quests.marker_ids.count(id)) continue;
        if (objectives) {
            if (std::find(objectives->begin(), objectives->end(), circle.objective) == objectives->end()) continue;
            if (const auto current = dynamic_event_current_circle(cs, run, circle.objective); current && *current == id)
                continue;
        }
        out.push_back(id);
    }
    return out;
}

void GameServer::dynamic_event_circles_gone(ClientState& cs, const std::string& client_key, const std::vector<uint32_t>& ids) {
    cs.quests.markers_key += 1;
    for (const auto id : ids) cs.quests.marker_ids.erase(id);
    if (const auto held = dynamic_event_circles_.find(client_key); held != dynamic_event_circles_.end()) {
        for (const auto id : ids) held->second.erase(id);
        if (held->second.empty()) dynamic_event_circles_.erase(held);
    }
    for (auto it = cs.quests.ids.begin(); it != cs.quests.ids.end();) {
        const bool ours = it->first.rfind("wevt-marker:", 0) == 0 &&
                          std::find(ids.begin(), ids.end(), it->second) != ids.end();
        it = ours ? cs.quests.ids.erase(it) : std::next(it);
    }
}

void GameServer::dynamic_event_markers(const std::string& client_key, const aoc::dynamic_events::EventRun& run, uint64_t quest,
                           uint64_t objective, const std::vector<aoc::dynamic_events::MarkerCluster>& circles) {
    namespace de = aoc::dynamic_events;
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || !dynamic_events_ || !cs->quests.exported) return;
    if (dynamic_events_->membership().sent(run.id, client_key).empty()) return;
    const auto* q = run.quest_run ? run.quest_run->quest(quest) : nullptr;
    const auto* s = q ? q->objective(objective) : nullptr;
    const auto* o = dynamic_events_->catalog().objective(objective);
    if (!s || !o) return;
    try {
        const auto id = dynamic_event_marker_id(*cs, s->guid);
        const bool fresh = !cs->quests.marker_ids.count(id);
        emit::QuestFastArray<emit::QuestObjectiveMarkerWire> markers;
        markers.base_key = static_cast<int32_t>(cs->quests.markers_key);
        markers.array_key = cs->quests.markers_key + 1;
        markers.changed.push_back(
            {id, de::EventQuestWire::objective_markers(
                     *s, circles, de::EventQuestWire::marker_display(o->markers ? o->markers->display : std::string()))});
        const auto f3 = emit::QuestCodec::marker_cache(markers);
        const auto block = emit::QuestCodec::component_block(
            quest_component_guid(client_key), emit::QuestCodec::fields({{emit::QuestCodec::kMarkerCacheField, &f3}}));
        if (!send_reliable_blocks(*cs, cs->addr, client_key, kControllerChannel, block)) {
            spdlog::warn("[WorldEvent] {}'s circles of {} ({} run {}) NOT sent", client_key, o->name, run.event->name,
                         run.id);
            return;
        }
        cs->quests.markers_key += 1;
        cs->quests.marker_ids.insert(id);
        dynamic_event_circles_[client_key][id] = {run.id, objective};
        if (fresh)
            spdlog::info("[WorldEvent] {}: {} circle(s) of {} on the map ({} run {}, field 3 item {})", client_key,
                         circles.size(), o->name, run.event->name, run.id, id);
        else
            spdlog::debug("[WorldEvent] {}: the circles of {} moved ({} now)", client_key, o->name, circles.size());
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] {}'s circles of {} could not be written: {}", client_key, o->name, error.what());
    }
}

void GameServer::dynamic_event_markers_removed(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                                   const std::vector<uint64_t>& objectives) {
    if (!dynamic_event_circles_.count(client_key)) return;  // it holds none
    auto& drops = dynamic_event_circle_drops_[client_key];
    for (const auto objective : objectives) drops.insert({run.id, objective});
}

void GameServer::dynamic_event_flush_circle_drops() {
    namespace emit = aoc::protocol::emit;
    auto drops = std::move(dynamic_event_circle_drops_);
    dynamic_event_circle_drops_.clear();
    for (const auto& [client_key, pairs] : drops) {
        auto* cs = clients_.find(client_key);
        const auto held = dynamic_event_circles_.find(client_key);
        if (!cs || cs->bot || !cs->quests.exported || held == dynamic_event_circles_.end()) continue;
        std::vector<uint32_t> ids;
        for (const auto& [id, circle] : held->second) {
            if (!pairs.count({circle.run, circle.objective}) || !cs->quests.marker_ids.count(id)) continue;
            const auto* run = dynamic_events_ ? dynamic_events_->run(circle.run) : nullptr;
            if (run)
                if (const auto current = dynamic_event_current_circle(*cs, *run, circle.objective); current && *current == id)
                    continue;
            ids.push_back(id);
        }
        if (ids.empty()) continue;
        try {
            emit::QuestFastArray<emit::QuestObjectiveMarkerWire> markers;
            markers.base_key = static_cast<int32_t>(cs->quests.markers_key);
            markers.array_key = cs->quests.markers_key + 1;
            markers.deleted = ids;
            const auto f3 = emit::QuestCodec::marker_cache(markers);
            if (send_reliable_blocks(*cs, cs->addr, client_key, kControllerChannel,
                                     emit::QuestCodec::component_block(
                                         quest_component_guid(client_key),
                                         emit::QuestCodec::fields({{emit::QuestCodec::kMarkerCacheField, &f3}}))))
                dynamic_event_circles_gone(*cs, client_key, ids);
            spdlog::info("[WorldEvent] {}: {} circle item(s) off the map (field 3 alone)", client_key, ids.size());
        } catch (const std::exception& error) {
            spdlog::warn("[WorldEvent] {}'s circle deletes could not be written: {}", client_key, error.what());
        }
    }
}

void GameServer::dynamic_event_data_toast(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                              const std::string& text, uint64_t record) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || cs->callouts.full()) return;
    emit::Callout callout;
    callout.message = text;
    callout.title = dynamic_event_title(run);
    callout.type = 15;
    callout.chat_category = 6;
    callout.toast_record = record;
    callout.creation_ticks = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    callout.key = new_commission_guid();
    const auto next = cs->callouts.next();
    if (send_reliable_blocks(*cs, cs->addr, client_key, kControllerChannel,
                             controller_rpc_block(emit::CalloutCodec::kCalloutQueueReplicationField,
                                                  emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id,
                                                                            callout))))
        dynamic_event_toast_sent(*cs, client_key, next.item_id);
}

void GameServer::tick_dynamic_events() {
    if (!dynamic_event_toast_removals_.empty()) dynamic_event_remove_toasts();
    if (!dynamic_event_retire_pending_.empty()) dynamic_event_sweep_corpses();
    if (!dynamic_events_enabled()) return;
    try {
        // The live rate world_bosses (migration 202): the runtime acts on a change only; the population's held-out creatures
        // follow it in tick_population_gates.
        dynamic_events_->set_world_bosses(aoc::live_rates::world_bosses_on(), "the world_bosses live rate");
        dynamic_events_->tick();
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] the tick failed: {}", error.what());
    }
    if (!dynamic_event_circle_drops_.empty()) dynamic_event_flush_circle_drops();
    if (population_event_holds_.held_count()) dynamic_event_release_slots();
    dynamic_event_sync_global();
}

void GameServer::settle_dynamic_events(ClientState& cs, const std::string& client_key) {
    if (!dynamic_events_enabled() || cs.bot || !cs.world_bootstrap_complete || !cs.position_current) return;
    if (dynamic_events_->live_runs().empty()) return;
    const auto now = std::chrono::steady_clock::now();
    auto& next = dynamic_event_settle_next_[client_key];
    if (now < next) return;
    next = now + kDynamicEventSettleEvery;
    const auto dead = character_states_.read(client_key, [](const aoc::world::Character& c) { return c.dead(); });
    if (!dead) return;
    try {
        dynamic_events_->settle(client_key, (*cs.position_current)[0], (*cs.position_current)[1], !*dead,
                                (*cs.position_current)[2]);
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] {} could not be settled: {}", client_key, error.what());
    }
    dynamic_event_sync_global();
}

bool GameServer::dynamic_event_leave(const std::string& client_key, const aoc::protocol::emit::QuestGuid& instance) {
    if (!dynamic_events_enabled()) return false;
    bool ours = false;
    try {
        ours = dynamic_events_->leave_request(client_key, {instance[0], instance[1], instance[2], instance[3]});
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] {}'s Leave Event could not be handled: {}", client_key, error.what());
    }
    if (ours) dynamic_event_sync_global();
    return ours;
}

std::optional<std::string> GameServer::dynamic_event_doubled_warning(const std::string& region,
                                                         const std::vector<std::pair<double, double>>& points) const {
    if (!dynamic_events_enabled()) return std::nullopt;
    const auto* run = dynamic_events_->run_doubled_by(region, points);
    if (!run) return std::nullopt;
    return fmt::format("Warning: the world event {} is running here as run {}: these stand beside its own as GM spawns "
                       "and count for none of its objectives (!worldevent stop {} ends the run).",
                       run->event->name, run->id, run->event->name);
}

void GameServer::dynamic_event_disconnected(const std::string& client_key) {
    dynamic_event_settle_next_.erase(client_key);
    dynamic_event_toast_removals_.erase(client_key);
    dynamic_event_shapes_.erase(client_key);
    dynamic_event_circles_.erase(client_key);
    dynamic_event_circle_drops_.erase(client_key);
    if (auto* cs = clients_.find(client_key)) {
        cs->global_quest_open = false;
        cs->global_quest_key = 0;
    }
    if (!dynamic_events_) return;
    try {
        dynamic_events_->disconnect(client_key);
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] {}'s departure could not be handled: {}", client_key, error.what());
    }
    dynamic_event_sync_global();
}

