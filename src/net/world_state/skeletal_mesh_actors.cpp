// ============================================================================
//  net/world_state/skeletal_mesh_actors.cpp -- see skeletal_mesh_actors.h and
//  docs/skeletal-mesh-actors.md.
// ============================================================================
#include "net/world_state/skeletal_mesh_actors.h"
#include "net/npc/npc_emitter.h"

#include <spdlog/spdlog.h>

#include <utility>

namespace aoc::net {

protocol::emit::FIntrepidNetworkGUID SkeletalMeshActors::spawn(const std::string& mesh, double x_cm, double y_cm,
                                                               double z_cm, double yaw_deg, double scale) {
    SkeletalMeshActorPlacement placement;
    const auto block = sink_.allocate_block("mesh-actor:" + std::to_string(++spawned_));
    placement.actor = NpcEmitter::mint(block, /*component_count=*/0, /*has_appearance=*/false).actor;
    placement.mesh = mesh;
    placement.x_cm = x_cm;
    placement.y_cm = y_cm;
    placement.z_cm = z_cm;
    placement.yaw_deg = yaw_deg;
    placement.scale = scale;
    // Built once here, so a mesh path or a scale the emitter refuses fails
    // the command rather than every connection's tick.
    SkeletalMeshActorEmitter::build_open(placement, 1, NpcEmitter::kFirstChannelSequence);
    spdlog::info("[MeshActor] {} actor={:#x} at ({:.0f}, {:.0f}, {:.0f}) yaw {:.0f} scale {}", mesh,
                 placement.actor.ObjectId, x_cm, y_cm, z_cm, yaw_deg, scale);
    const auto actor = placement.actor;
    actors_.emplace(actor.ObjectId, std::move(placement));
    return actor;
}

size_t SkeletalMeshActors::clear() {
    const auto count = actors_.size();
    actors_.clear();
    return count;
}

void SkeletalMeshActors::tick(::ClientTable& clients, int tick_ms, int opens_per_tick) {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_tick_) return;
    next_tick_ = now + std::chrono::milliseconds(tick_ms);

    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete) continue;
        // What `clear` took down first, and not held for the traffic window:
        // a close is not one of the sends it holds back (world_objects.inl).
        for (auto it = cs.mesh_actor_views.begin(); it != cs.mesh_actor_views.end();) {
            // Never mid-delivery: an open whose fragments are still going out (below) is finished first and closed on a later tick,
            // as every other pool user does. A close on a channel the client has no actor on answers with a lost connection.
            if (actors_.count(it->first) || !it->second.delivery.opened) {
                ++it;
                continue;
            }
            // Closed, or abandoned where the close could not go out: either
            // way nothing is left of it here to close again.
            const bool closed = sink_.close_and_release(cs, client_key, it->second.channel, it->first);
            spdlog::info("[MeshActor] close actor={:#x} ch={} to {}{}", it->first, it->second.channel, client_key,
                         closed ? "" : " (abandoned: the close could not be sent)");
            it = cs.mesh_actor_views.erase(it);
        }
        if (!cs.world_traffic_ready(client_key)) continue;
        // An open still in flight, then new ones.
        for (auto& [actor, view] : cs.mesh_actor_views)
            if (!view.delivery.opened) sink_.deliver(cs, client_key, view.channel, view.delivery);
        int opened = 0;
        for (const auto& [actor, placement] : actors_) {
            if (opened >= opens_per_tick) break;
            if (cs.mesh_actor_views.count(actor)) continue;
            // None free: the population's pool is spent, and the next tick
            // asks again.
            const auto channel = sink_.acquire_channel(cs, actor);
            if (!channel) break;
            auto& view = cs.mesh_actor_views[actor];
            view.channel = channel;
            view.delivery.fragments =
                SkeletalMeshActorEmitter::build_open(placement, channel, sink_.open_sequence(cs, channel));
            sink_.deliver(cs, client_key, channel, view.delivery);
            spdlog::info("[MeshActor] open actor={:#x} ch={} to {}", actor, channel, client_key);
            ++opened;
        }
    }
}

}  // namespace aoc::net
