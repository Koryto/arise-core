// Out-of-line GameServer members split from world_objects.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows


bool GameServer::initialize_world_objects() {
    if (!config_.embersprings_enabled || world_objects_initialized_) return true;
    // Like the population: replay and relay startup are not a native world
    // and do not grow one.
    if (!config_.native_mode || is_relay_mode()) return true;
    try {
        const auto path = aoc::util::resolve_runtime_directory("config/world") / "embersprings.json";
        auto candidate = aoc::world::EmberspringSet::load(path);
        // Every shrine minted and its open built before any is published: a
        // placement the emitter refuses stops the server here, not at the
        // first player to walk up to it.
        std::vector<aoc::net::EmberspringPlacement> placements;
        size_t on_sentinels = 0, ambiguous = 0;
        for (const auto& shrine : candidate.shrines) {
            const auto allocation = allocate_player_block("emberspring:" + shrine.name);
            if (!allocation.is_valid()) throw std::runtime_error(shrine.name + ": NetGUID allocation failed");
            aoc::net::EmberspringPlacement placement;
            placement.actor = aoc::net::EmberspringEmitter::mint(allocation);
            placement.x_cm = shrine.x_cm;
            placement.y_cm = shrine.y_cm;
            placement.z_cm = shrine.z_cm;
            placement.yaw_deg = shrine.yaw_deg;
            placement.attune_record = shrine.attune_record;
            placement.spawner_guid = aoc::net::EmberspringEmitter::spawner_guid_for(shrine.attune_record);
            aoc::net::EmberspringEmitter::build_open(placement, aoc::net::kPopulationFirstChannel,
                                                     aoc::net::NpcEmitter::kFirstChannelSequence);
            placements.push_back(placement);
            on_sentinels += shrine.source == "sentinel_midpoint";
            ambiguous += shrine.yaw_ambiguous;
        }
        for (size_t i = 0; i < placements.size(); ++i) {
            const auto& shrine = candidate.shrines[i];
            // The manifest, once per start, like the population's: what stands
            // where, and on which of the importer's rules.
            spdlog::info("[WorldObjects] Emberspring {} actor={:#x} record={:#x} position=({},{},{}) yaw={}{} source={}",
                shrine.name, placements[i].actor.ObjectId, shrine.attune_record,
                shrine.x_cm, shrine.y_cm, shrine.z_cm, shrine.yaw_deg,
                shrine.yaw_ambiguous ? " (or +180)" : "", shrine.source);
        }
        embersprings_ = std::move(candidate);
        emberspring_placements_ = std::move(placements);
        if (population_initialized_) {
            world_object_radius_cm_ = population_file_radius_cm_;
            world_object_opens_per_tick_ = population_opens_per_tick_;
            world_object_tick_ms_ = population_tick_ms_;
        }
        world_objects_initialized_ = true;
        load_corruption_respawns();
        spdlog::info("[WorldObjects] {}: {} Embersprings ({} between their sentinels, {} on the bare "
                     "attune point, {} facing one of two ways), radius {} cm; source {}",
            embersprings_.name, embersprings_.shrines.size(), on_sentinels,
            embersprings_.shrines.size() - on_sentinels, ambiguous, world_object_radius_cm_, path.string());
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[WorldObjects] Configuration rejected (startup aborted): {}", error.what());
        return false;
    }
}


/// config/world/corruption-respawns.json, beside the Embersprings it replaces
/// for a corrupted player (docs/embersprings.md, "A corrupted player's
/// respawn"): read once, and handed to the service by pointer. A file that
/// cannot be read is said and does not stop the server: the service keeps no
/// set, and a corrupted player is offered the Embersprings like anyone.
void GameServer::load_corruption_respawns() {
    const auto path = aoc::util::resolve_runtime_directory("config/world") / "corruption-respawns.json";
    try {
        corruption_respawns_ = aoc::world::CorruptionRespawnSet::load(path);
        emberspring_.set_corruption_respawns(&corruption_respawns_);
        spdlog::info("[WorldObjects] {}: {} corruption respawn points ({} entries without a zone left out); source {}",
                     corruption_respawns_.name(), corruption_respawns_.points().size(),
                     corruption_respawns_.without_zone(), path.string());
    } catch (const std::exception& error) {
        spdlog::error("[WorldObjects] {} could not be read: {}; a corrupted player is offered the Embersprings like "
                      "anyone", path.string(), error.what());
    }
}


/// config/world/restricted-volumes.json: read once. A file that cannot be read is said loudly and does not stop the
/// server: no box stands and nobody is held off (the walls are a convenience of the world's layout, not its safety).
void GameServer::load_restricted_volumes() {
    const auto path = aoc::util::resolve_runtime_directory("config/world") / "restricted-volumes.json";
    try {
        restricted_volumes_ = aoc::world::RestrictedVolumes::load(path);
        for (const auto& volume : restricted_volumes_.volumes())
            spdlog::info("[RestrictedVolumes] {} centre=({},{},{}) half=({},{},{}) yaw={}", volume.id, volume.center_cm[0],
                         volume.center_cm[1], volume.center_cm[2], volume.half_extent_cm[0], volume.half_extent_cm[1],
                         volume.half_extent_cm[2], volume.yaw_deg);
        spdlog::info("[RestrictedVolumes] {} volumes; source {}", restricted_volumes_.volumes().size(), path.string());
    } catch (const std::exception& error) {
        spdlog::error("[RestrictedVolumes] {} could not be read: {}; no volume stands", path.string(), error.what());
        restricted_volumes_ = {};
    }
}


void GameServer::tick_world_objects() {
    // The crafting stations ride this tick too (crafting_stations.inl), so it
    // runs while either is placed: it returned here whenever there were no
    // shrines, and with the Embersprings off no station would ever open.
    if ((!world_props_ || world_props_->empty()) && embersprings_.shrines.empty() && station_sites_.empty() &&
        commission_sites_.empty() && pickup_sites_.empty() && quest_object_sites_.empty() && dynamic_event_chests_.empty() && elevator_sites_.empty())
        return;
    const auto now = std::chrono::steady_clock::now();
    if (now < world_object_next_tick_) return;
    world_object_next_tick_ = aoc::util::next_on_phase(now, std::chrono::milliseconds(world_object_tick_ms_), aoc::util::kWorldObjectsPhase);
    // The pickups taken: closed for everyone, and back when their time is up
    // (world_pickups.inl); the quest objects used the same (quest_objects.inl).
    settle_world_pickups();
    settle_quest_objects();
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !cs.position_current) continue;
        // The closes the client has acknowledged free their channels here
        // too, not only in the population's tick: with the population off,
        // nothing else ever did, and a shrine let go once stayed "closing"
        // and never came back (review of branch 28, 2026-09-23). A second
        // call in the same tick finds nothing new.
        reclaim_channels(cs);
        std::map<size_t, bool> held;
        for (const auto& [index, view] : cs.world_object_views) held[index] = view.opened;
        const auto plan = embersprings_.plan(held, *cs.position_current, world_object_radius_cm_,
            world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale);
        // Let go before opening, as the population does, so a channel given
        // back here can carry the next open in the same pass.
        for (const auto index : plan.close) {
            const auto actor = emberspring_placements_[index].actor.ObjectId;
            const auto channel = channel_for(cs, actor, 0);
            if (!channel || !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) continue;
            // Info, where the population's per-connection lines are debug:
            // those are tens of thousands of lines an hour, these are a few
            // per journey, and they are what says a shrine went out at all.
            spdlog::info("[WorldObjects] close {} ch={} from {} actor={:#x}",
                         embersprings_.shrines[index].name, channel, client_key, actor);
            release_channel(cs, actor);
            cs.world_object_views.erase(index);
            // A prompt this shrine sent stops being answerable once its
            // channel is gone (net/character/emberspring_attunement.h,
            // `home_attune_prompt_closed`): a late 142 would set a home from
            // an actor the client can no longer resolve a 92 against.
            if (aoc::net::home_attune_prompt_closed(cs.home_attune_prompt, index)) {
                spdlog::info("[Attune] {}'s home prompt for the {} Emberspring is dropped: its shrine closed for "
                             "this connection", client_key, embersprings_.shrines[index].name);
                cs.home_attune_prompt.reset();
            }
        }
        // Held back while this connection's ack-history window is full
        // (world_traffic_window.h): the close loop above still ran, since a
        // relevancy close is not one of the sends this holds. Opens resume
        // next tick once the client catches up on its acks.
        if (!cs.world_traffic_ready(client_key)) continue;
        int attempted = 0;
        for (const auto index : plan.open) {
            if (attempted >= world_object_opens_per_tick_) break;
            const auto& placement = emberspring_placements_[index];
            // Not while its last channel here is still closing, and not at
            // all once that channel was retired with the close unsettled: the
            // population's rule (`may_open`), with its `continue`. A `break`
            // here let one waiting shrine hold back every shrine after it in
            // range, the Briarmoor pair 257 m apart among them.
            if (!cs.population_channels.may_open(placement.actor.ObjectId)) continue;
            // Out of the population's pool. When it is exhausted the
            // population has already said so; the shrine waits for a channel
            // like any monster.
            const auto channel = acquire_channel(cs, placement.actor.ObjectId);
            if (!channel) break;
            auto& view = cs.world_object_views[index];
            if (view.fragments.empty()) {
                // Always with the export section: a monster's reopen carries
                // its exports again too, and the client takes a known path
                // twice without complaint.
                const auto sequence = next_open_sequence(cs, channel, view.reopen);
                // The viewer's own CharacterGuid, so the fast maps
                // `EmberspringEmitter::build_open` appends after the 442
                // unchanged bits name this connection, the way retail's own
                // home-shrine opens do (interact-panel.md, "Recommended
                // change", step 3). An id that is no FGuid leaves them out,
                // as `CharacterGuidCodec` always does.
                std::optional<std::array<uint32_t, 4>> viewer_guid;
                if (const auto id = character_states_.id_of(client_key))
                    viewer_guid = aoc::protocol::emit::CharacterGuidCodec::parse(*id);
                view.fragments =
                    aoc::net::EmberspringEmitter::build_open(placement, channel, sequence, viewer_guid);
            }
            ++attempted;
            if (deliver_open(cs, client_key, channel, view)) {
                spdlog::info("[WorldObjects] open {} ch={} to {} actor={:#x}{}",
                             embersprings_.shrines[index].name, channel, client_key,
                             placement.actor.ObjectId, view.reopen ? " (reopen)" : "");
            } else {
                spdlog::warn("[WorldObjects] {} to {} paused after {} fragments; retry next tick",
                             embersprings_.shrines[index].name, client_key, view.next);
            }
        }
        // The outposts' crafting stations, opened and closed by the same
        // rules on the same channels (crafting_stations.inl).
        tick_crafting_stations(cs, client_key);
        // And the commission boards and drop boxes (commissions.inl).
        tick_commission_boards(cs, client_key);
        // And the weapons and tools lying at the starting areas (world_pickups.inl).
        tick_world_pickups(cs, client_key);
        // And the quest objects (quest_objects.inl).
        tick_quest_objects(cs, client_key);
        // And the world events' reward chests (dynamic_event_chests.inl).
        tick_dynamic_event_chests(cs, client_key);
        // And the lift shafts, while the lifts are on (elevators.inl).
        tick_elevator_views(cs, client_key);
        if (world_props_) world_props_->tick_client(cs, client_key, world_object_radius_cm_, world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale, world_object_opens_per_tick_);
        // And whether the player has just found one of the shrines it has
        // open: the discovery check rides this tick, over the one to three
        // shrines near enough to be open, not over all sixty-four on every
        // move (net/emberspring_service.h).
        discover_embersprings(cs, client_key);
    }
}
