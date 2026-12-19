// ============================================================================
//  features/world_props/net/world_prop_service.h
//
//  Per-connection relevancy lifecycle for static plain-Actor world props
//  (camp tents, crates, watchtowers; #1497, #81).
//
//  Mints one stable dynamic NetGUID per prop at construction and dry-run
//  builds every open so malformed data fails fast at startup. All transport
//  and channel operations flow through IWorldPropSink.
// ============================================================================
#pragma once

#include "features/world_props/data/world_prop_catalog.h"
#include "features/world_props/wire/world_prop_emitter.h"
#include "net/npc/population_delivery.h"
#include "protocol/net_guid_allocator.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct ClientState;

namespace aoc::net {

/// Transport and channel boundary between WorldPropService and GameServer.
class IWorldPropSink {
public:
    virtual ~IWorldPropSink() = default;

    /// Allocate a deterministic NetGUID block for a prop key ("worldprop:<key>").
    virtual protocol::PlayerNetGuidBlock allocate_block(const std::string& key) = 0;

    /// Whether `actor_id` may be opened on `cs` (not currently closing or retired).
    virtual bool may_open(const ClientState& cs, uint64_t actor_id) const = 0;

    /// Acquire a population channel for `actor_id` on `cs` (0 when pool is exhausted).
    virtual uint32_t acquire_channel(ClientState& cs, uint64_t actor_id) = 0;

    /// Look up the active channel carrying `actor_id` on `cs` (0 when none).
    virtual uint32_t channel_for(const ClientState& cs, uint64_t actor_id) const = 0;

    /// Return the next reliable ChSequence for an open on `channel` and flag whether it is a reopen.
    virtual uint32_t open_sequence(ClientState& cs, uint32_t channel, bool& reopen) = 0;

    /// Deliver pending fragments of `view` over `channel`; returns true once fully delivered.
    virtual bool deliver_open(ClientState& cs, const std::string& client_key, uint32_t channel,
                              PopulationDelivery& view) = 0;

    /// Close `channel` for `actor_id` and release (or abandon on send failure) its pool slot.
    virtual bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel,
                                   uint64_t actor_id) = 0;
};

/// Owns minted world prop actors and ticks per-client open/close relevancy.
class WorldPropService {
public:
    /// Mint dynamic NetGUIDs for all catalog props and dry-run build every open (fail-fast).
    WorldPropService(WorldPropCatalog catalog, IWorldPropSink& sink);

    /// Close out-of-range prop views (before the traffic-window gate), then open up to
    /// `opens_per_tick` in-range props when `cs.world_traffic_ready(client_key)`.
    void tick_client(ClientState& cs, const std::string& client_key, double open_radius_cm,
                     double close_radius_cm, int opens_per_tick);

    bool empty() const { return actors_.empty(); }
    size_t size() const { return actors_.size(); }
    const WorldPropCatalog& catalog() const { return catalog_; }
    const std::vector<WorldPropActor>& actors() const { return actors_; }

private:
    WorldPropCatalog catalog_;
    IWorldPropSink& sink_;
    std::vector<WorldPropActor> actors_;
};

}  // namespace aoc::net
