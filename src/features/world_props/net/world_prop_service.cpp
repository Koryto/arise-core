// ============================================================================
//  features/world_props/net/world_prop_service.cpp
// ============================================================================
#include "features/world_props/net/world_prop_service.h"
#include "net/connection/client_state.h"
#include "net/npc/npc_emitter.h"
#include "net/npc/population_channels.h"

#include <spdlog/spdlog.h>

#include <map>
#include <stdexcept>

namespace aoc::net {

WorldPropService::WorldPropService(WorldPropCatalog catalog, IWorldPropSink& sink)
    : catalog_(std::move(catalog)), sink_(sink) {
    actors_.reserve(catalog_.props().size());
    for (const auto& prop : catalog_.props()) {
        const auto block = sink_.allocate_block("worldprop:" + prop.key);
        if (!block.is_valid()) throw std::runtime_error(prop.key + ": NetGUID allocation failed");
        WorldPropActor actor;
        actor.actor = NpcEmitter::mint(block, 0, false).actor;
        actor.class_path = prop.class_path;
        actor.class_checksum = catalog_.plain_actor_class_checksum();
        actor.x_cm = prop.x_cm;
        actor.y_cm = prop.y_cm;
        actor.z_cm = prop.z_cm;
        actor.pitch_deg = prop.pitch_deg;
        actor.yaw_deg = prop.yaw_deg;
        actor.roll_deg = prop.roll_deg;
        // Dry-run build every open at startup so a defective placement fails fast rather than
        // when the first player approaches it.
        WorldPropEmitter::build_open(actor, kPopulationFirstChannel, NpcEmitter::kFirstChannelSequence);
        actors_.push_back(std::move(actor));
    }
}

void WorldPropService::tick_client(ClientState& cs, const std::string& client_key, double open_radius_cm,
                                   double close_radius_cm, int opens_per_tick) {
    if (actors_.empty() || !cs.position_current) return;

    std::map<size_t, bool> held;
    for (const auto& [index, view] : cs.world_prop_views) held[index] = view.opened;
    const auto plan = catalog_.plan(held, *cs.position_current, open_radius_cm, close_radius_cm);

    // Close out-of-range views before the traffic-window gate so channels return to the pool even
    // while the viewer's ack window is temporarily full.
    for (const auto index : plan.close) {
        const auto& prop = catalog_.props()[index];
        const uint64_t actor_id = actors_[index].actor.ObjectId;
        const uint32_t channel = sink_.channel_for(cs, actor_id);
        if (!channel) {
            cs.world_prop_views.erase(index);
            continue;
        }
        const bool closed = sink_.close_and_release(cs, client_key, channel, actor_id);
        spdlog::info("[WorldProps] close {} ch={} from {} actor={:#x}{}", prop.key, channel, client_key,
                     actor_id, closed ? "" : " (abandoned: close could not be sent)");
        cs.world_prop_views.erase(index);
    }

    if (!cs.world_traffic_ready(client_key)) return;

    int attempted = 0;
    for (const auto index : plan.open) {
        if (attempted >= opens_per_tick) break;
        const auto& prop = catalog_.props()[index];
        const auto& actor = actors_[index];
        if (!sink_.may_open(cs, actor.actor.ObjectId)) continue;
        const uint32_t channel = sink_.acquire_channel(cs, actor.actor.ObjectId);
        if (!channel) break;
        auto& view = cs.world_prop_views[index];
        if (view.fragments.empty()) {
            const uint32_t sequence = sink_.open_sequence(cs, channel, view.reopen);
            view.fragments = WorldPropEmitter::build_open(actor, channel, sequence);
        }
        ++attempted;
        if (sink_.deliver_open(cs, client_key, channel, view)) {
            spdlog::info("[WorldProps] open {} ch={} to {} actor={:#x}{}", prop.key, channel, client_key,
                         actor.actor.ObjectId, view.reopen ? " (reopen)" : "");
        } else {
            spdlog::warn("[WorldProps] {} to {} paused after {} fragments; retry next tick", prop.key,
                         client_key, view.next);
        }
    }
}

}  // namespace aoc::net
