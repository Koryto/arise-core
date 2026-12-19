// Out-of-line GameServer members split from resource_nodes.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "util/runtime_paths.h"
#include "world/gathering/gatherable_ground.h"

std::optional<GameServer::ResourceFoliageSpot> GameServer::resource_foliage_spot(const aoc::net::ResourceNodeId& id) {
    const auto it = foliage_component_index_.find(id.component);
    if (it == foliage_component_index_.end()) return std::nullopt;
    const auto index = static_cast<size_t>(it->second.state - it->second.entry->component_state.data());
    return ResourceFoliageSpot{it->second, &it->second.entry->cell.components[index]};
}


aoc::net::ResourceNode GameServer::resource_foliage_node(const aoc::world::FoliageCell& cell,
                                             const aoc::world::FoliageCellComponent& component, int32_t key,
                                             const std::array<double, 3>& at, std::optional<uint8_t> states,
                                             std::optional<double> respawn_at, double now_seconds) {
    aoc::net::ResourceNode node;
    node.id.kind = aoc::net::ResourceNodeKind::Foliage;
    node.id.component = {cell.foliage_name, cell.foliage_name_number, component.uuid_name, component.uuid_number};
    node.id.key = key;
    node.type = component.dde_record_name;
    node.x_cm = at[0]; node.y_cm = at[1]; node.z_cm = at[2];
    node.suppressed = states == aoc::world::kFoliageStateSuppressed;
    // Harvested: Empty or still regrowing, not full yet. "Back in" counts to full: the current stage's own deadline
    // and the stages after it (docs/gathering-wire.md "The transition rule").
    node.harvested = states && aoc::world::FoliageComponentState::harvested_state(*states);
    if (node.harvested && respawn_at && *respawn_at > 0) {
        node.respawn_in_seconds = *respawn_at - now_seconds;
        if (component.dde_record_id)
            *node.respawn_in_seconds += gathering_catalog().regrow_after(
                *component.dde_record_id, *states, foliage_season(),
                aoc::live_rates::factor(aoc::live_rates::Rate::HarvestRespawn));
    }
    return node;
}


aoc::net::ResourceNode GameServer::resource_actor_node(const aoc::net::GatherableActors::NodeInfo& info) {
    aoc::net::ResourceNode node;
    node.id.kind = aoc::net::ResourceNodeKind::Actor;
    node.id.id = info.actor;
    node.type = info.def_name;
    node.rarity = info.rarity;
    node.x_cm = info.x_cm; node.y_cm = info.y_cm; node.z_cm = info.z_cm;
    node.harvested = info.gathered;
    node.respawn_in_seconds = info.respawn_in_seconds;
    return node;
}


aoc::net::ResourceNode GameServer::resource_rare_node(const aoc::net::GatherableSpawnApplier::NearbyPlacement& p) {
    aoc::net::ResourceNode node;
    node.id.kind = aoc::net::ResourceNodeKind::Rare;
    node.id.id = p.placement_id;
    node.type = p.def_name;
    node.rarity = p.rarity;
    node.x_cm = p.x_cm; node.y_cm = p.y_cm; node.z_cm = p.z_cm;
    node.harvested = p.harvested;
    return node;
}


std::vector<aoc::net::ResourceNode> GameServer::resource_nodes_in(double x, double y, double radius_cm, unsigned which) {
    using Sink = aoc::net::IResourceNodeSink;
    std::vector<aoc::net::ResourceNode> out;
    const auto inside = [&](double nx, double ny) { return radius_cm < 0 || std::hypot(nx - x, ny - y) <= radius_cm; };
    if (which & (Sink::kHarvestedFoliage | Sink::kEveryFoliage)) {
        const auto& positions = foliage_instance_positions();
        for (const auto& [actor, entry] : foliage_cell_actors_) {
            (void)actor;
            if (radius_cm >= 0 && aoc::world::foliage_cell_distance_cm(entry.cell, x, y) > radius_cm) continue;
            for (size_t i = 0; i < entry.cell.components.size(); ++i) {
                // Harvested spots only, and this component has none: its positions are not read. That read, of every
                // component in the world, was the status file's ~40 ms a second with nothing to find.
                if (!(which & Sink::kEveryFoliage) && entry.component_state[i].harvested() == 0) continue;
                const auto& component = entry.cell.components[i];
                const auto* all = positions.positions(entry.cell.foliage_name, entry.cell.foliage_name_number,
                                                      component.uuid_name, component.uuid_number);
                if (!all) continue;
                const auto& state = entry.component_state[i];
                const auto add = [&](int32_t key, std::optional<uint8_t> states, std::optional<double> respawn_at) {
                    if (key < 0 || static_cast<size_t>(key) >= all->size()) return;
                    const auto& at = (*all)[static_cast<size_t>(key)];
                    if (std::isnan(at[0]) || !inside(at[0], at[1])) return;
                    out.push_back(resource_foliage_node(entry.cell, component, key, at, states, respawn_at,
                                                         synchronized_seconds()));
                };
                if (which & Sink::kEveryFoliage) {
                    for (size_t key = 0; key < all->size(); ++key)
                        add(static_cast<int32_t>(key), state.states_of(static_cast<uint32_t>(key)),
                            state.respawn_at_of(static_cast<uint32_t>(key)));
                } else {
                    state.for_each_live([&](uint32_t key, uint8_t states, double respawn_at) {
                        if (aoc::world::FoliageComponentState::harvested_state(states))
                            add(static_cast<int32_t>(key), states, respawn_at);
                    });
                }
            }
        }
    }
    if (which & Sink::kActors)
        for (const auto& info : gatherable_actors().nodes())
            if (!info.spawner && inside(info.x_cm, info.y_cm)) out.push_back(resource_actor_node(info));
    if ((which & Sink::kRares) && gatherable_spawn_runtime_)
        for (const auto& p : gatherable_spawn_runtime_->applier().within(x, y, radius_cm))
            out.push_back(resource_rare_node(p));
    return out;
}


std::optional<aoc::net::ResourceNode> GameServer::resource_node(const aoc::net::ResourceNodeId& id) {
    switch (id.kind) {
    case aoc::net::ResourceNodeKind::Foliage: {
        const auto spot = resource_foliage_spot(id);
        if (!spot) return std::nullopt;
        const auto at = foliage_instance_positions().position(id.component.foliage_name, id.component.foliage_name_number,
                                                              id.component.uuid_name, id.component.uuid_number, id.key);
        if (!at) return std::nullopt;
        return resource_foliage_node(spot->ref.entry->cell, *spot->component, id.key, *at,
                                     spot->ref.state->states_of(static_cast<uint32_t>(id.key)),
                                     spot->ref.state->respawn_at_of(static_cast<uint32_t>(id.key)),
                                     synchronized_seconds());
    }
    case aoc::net::ResourceNodeKind::Actor: {
        const auto info = gatherable_actors().node(id.id);
        // A rare's own actor is named by its r<id>, not here.
        if (!info || info->spawner) return std::nullopt;
        return resource_actor_node(*info);
    }
    case aoc::net::ResourceNodeKind::Rare: {
        if (!gatherable_spawn_runtime_) return std::nullopt;
        const auto placement = gatherable_spawn_runtime_->applier().find(id.id);
        if (!placement) return std::nullopt;
        return resource_rare_node(*placement);
    }
    }
    return std::nullopt;
}


std::string GameServer::resource_respawn(const aoc::net::ResourceNodeId& id) {
    switch (id.kind) {
    case aoc::net::ResourceNodeKind::Foliage: {
        const auto spot = resource_foliage_spot(id);
        if (!spot) return "no such foliage spot";
        if (!spot->ref.state->refill(static_cast<uint32_t>(id.key))) return "already full";
        mark_foliage_cell_dirty(spot->ref.entry->actor.ObjectId);
        return {};
    }
    case aoc::net::ResourceNodeKind::Actor: {
        std::string refusal;
        return gatherable_actors().respawn_now(id.id, refusal) ? std::string() : refusal;
    }
    case aoc::net::ResourceNodeKind::Rare:
        if (!gatherable_spawn_runtime_) return "the rare spawn worker is not running";
        gatherable_spawn_runtime_->service().request_respawn(id.id);
        return {};
    }
    return "unknown node";
}


std::string GameServer::resource_harvest(const aoc::net::ResourceNodeId& id) {
    switch (id.kind) {
    case aoc::net::ResourceNodeKind::Foliage: {
        const auto spot = resource_foliage_spot(id);
        if (!spot) return "no such foliage spot";
        if (foliage_instance_being_harvested(id.component, id.key)) return "a player is harvesting it";
        // The species' own empty_duration, the timer a real harvest starts
        // (game_server_gathering.inl, finish_gathering); a species with none
        // stays harvested until a respawn (respawn_at 0 never expires).
        const auto* data = spot->component->dde_record_id
                               ? gathering_catalog().foliage_data(*spot->component->dde_record_id)
                               : nullptr;
        // Then it regrows as after a real harvest (docs/gathering-wire.md "The transition rule").
        const auto step = data && data->empty_duration > 0
                              ? gathering_catalog().step_after(data->id, aoc::world::kFoliageStateEmpty, foliage_season(),
                                                               synchronized_seconds(), 1.0, foliage_spread())
                              : aoc::world::FoliageStep{};
        if (!spot->ref.state->deplete(static_cast<uint32_t>(id.key), aoc::world::kFoliageStateEmpty, step.due, step.next))
            return "already harvested or hidden";
        if (spot->ref.state->timed()) track_foliage_regrowth(spot->ref.entry->actor.ObjectId);
        mark_foliage_cell_dirty(spot->ref.entry->actor.ObjectId);
        return {};
    }
    case aoc::net::ResourceNodeKind::Actor: {
        // No caller (the dev API's res.deplete): marked harvested with nobody named, which gives nothing to anyone.
        std::string refusal;
        return gatherable_actors().mark_gathered(id.id, clients_, resource_caller_, refusal) ? std::string() : refusal;
    }
    case aoc::net::ResourceNodeKind::Rare: {
        if (!gatherable_spawn_runtime_) return "the rare spawn worker is not running";
        auto& applier = gatherable_spawn_runtime_->applier();
        const auto placement = applier.find(id.id);
        if (!placement) return "no longer standing";
        if (placement->harvested) return "already harvested";
        // A materialized rare is gathered through its actor, whose
        // take_harvested entry reaches the worker the way a real harvest's does.
        if (placement->materialized) {
            std::string refusal;
            return gatherable_actors().mark_gathered(placement->actor_id, clients_, resource_caller_, refusal)
                       ? std::string()
                       : refusal;
        }
        return applier.mark_harvested(id.id, synchronized_seconds()) ? std::string() : "could not mark it harvested";
    }
    }
    return "unknown node";
}


std::string GameServer::resource_despawn(const aoc::net::ResourceNodeId& id) {
    switch (id.kind) {
    case aoc::net::ResourceNodeKind::Foliage:
        if (!resource_foliage_spot(id)) return "no such foliage spot";
        return suppress_foliage_instance(id.component, id.key) ? std::string()
                                                               : "harvested, hidden or being harvested right now";
    case aoc::net::ResourceNodeKind::Actor:
        if (!gatherable_actors().node(id.id)) return "no such node";
        gatherable_actors().despawn(id.id, clients_);
        return {};
    case aoc::net::ResourceNodeKind::Rare:
        if (!gatherable_spawn_runtime_) return "the rare spawn worker is not running";
        gatherable_spawn_runtime_->service().request_despawn(id.id);
        return {};
    }
    return "unknown node";
}


std::string GameServer::resource_unhide(const aoc::net::ResourceNodeId& id) {
    if (id.kind != aoc::net::ResourceNodeKind::Foliage) return "only a foliage spot is hidden";
    return restore_foliage_instance(id.component, id.key) ? std::string() : "not hidden";
}


std::vector<aoc::net::IResourceNodeSink::Kind> GameServer::resource_kinds(const std::string& text) {
    std::vector<aoc::net::IResourceNodeSink::Kind> out;
    const auto known = gatherable_actors().known_kinds();
    if (const auto exact = gatherable_actors().resolve_name(text)) {
        for (const auto& kind : known)
            if (kind.def_id == *exact) return {{kind.def_id, kind.label}};
    }
    const auto needle = aoc::world::MonsterCatalog::lower(text);
    for (const auto& kind : known)
        if (needle.empty() || aoc::world::MonsterCatalog::lower(kind.label).find(needle) != std::string::npos ||
            aoc::world::MonsterCatalog::lower(kind.def_name).find(needle) != std::string::npos)
            out.push_back({kind.def_id, kind.label});
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.name.size() < b.name.size(); });
    return out;
}


std::optional<double> GameServer::resource_floor_z(double x, double y, std::optional<double> near_z) {
    const auto& ground = gatherable_ground();
    const auto landscape = ground.landscape_z(x, y);
    if (!near_z) return landscape;
    const auto footing = aoc::world::gatherable_footing(ground.floors(x, y), landscape, *near_z);
    return footing ? footing->surface_z : *near_z;
}


void GameServer::hold_floating_foliage() {
    const auto path = aoc::util::resolve_runtime_directory("config/world") / "gatherable-off-ground.json";
    const auto& positions = foliage_instance_positions();
    size_t listed = 0, held = 0, stood = 0;
    for (const auto& [ref, entries] : aoc::world::load_gatherable_off_ground(path)) {
        listed += entries.size();
        const auto it = foliage_component_index_.find(ref);
        if (it == foliage_component_index_.end()) continue;
        for (const auto& e : entries) {
            if (!it->second.state->suppress(static_cast<uint32_t>(e.key))) continue;
            ++held;
            const auto at = positions.position(ref.foliage_name, ref.foliage_name_number, ref.uuid_name, ref.uuid_number, e.key);
            if (e.def_id != 0 && at && gatherable_actors().spawn(e.def_id, 0, (*at)[0], (*at)[1], e.z).ok) ++stood;
        }
    }
    spdlog::info("[Foliage] {} of {} painted resources in the air or buried held suppressed, {} of them stood on the "
                 "ground in their place ({})", held, listed, stood, path.string());
}


const aoc::world::WorldGround& GameServer::gatherable_ground() {
    if (!gatherable_ground_) {
        aoc::world::GroundOptions options;
        options.filter.skip = aoc::world::StructureCollision::kNullArea | aoc::world::StructureCollision::kGatherable;
        gatherable_ground_.emplace(make_ground(options));
    }
    return *gatherable_ground_;
}




std::optional<aoc::net::ResourceNodeId> GameServer::resource_spawn(uint64_t def_id, uint8_t rarity, double x, double y, double z,
                                                       std::string& error) {
    const auto result = gatherable_actors().spawn(def_id, rarity, x, y, z);
    if (!result.ok) {
        error = result.error;
        return std::nullopt;
    }
    aoc::net::ResourceNodeId id;
    id.kind = aoc::net::ResourceNodeKind::Actor;
    id.id = result.actor;
    return id;
}


void GameServer::resource_reroll_rares() {
    if (gatherable_spawn_runtime_) gatherable_spawn_runtime_->service().request_reroll();
}
