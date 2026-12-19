// ============================================================================
//  net/npc_spawn_service.h
//
//  Stateful NPC application service for bootstrap and GM opens. The bounded
//  world population has its own observer lifecycle and reserved channels,
//  sharing NpcEmitter's generated payload/fragment builder.
// ============================================================================
#pragma once

#include "net/npc/npc_emitter.h"
#include "net/npc/population_channels.h"   // kRosterFirstChannel

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct sockaddr_in;

namespace aoc::net {

enum class NpcSpawnMode : uint8_t { CapturedTemplate, GeneratedBlueprint, PlayerBody };

enum class NpcSpawnStatus : uint8_t {
    Spawned,
    AlreadyActive,
    UnsupportedRole,
    UnknownArchetype,
    TransportFailed,
    // Every actor channel this spawn could have used is open, closing or
    // retired -- the counter below, or the caller's PopulationChannelPool,
    // had none left. Used to fall through to the TransportFailed default
    // (fix/gm-spawn-channels), which read as a send failure in the chat
    // line and the log even though no bytes were ever attempted.
    ChannelsExhausted,
};

const char* npc_spawn_status_name(NpcSpawnStatus status);

struct NpcSpawnResult {
    NpcSpawnStatus status = NpcSpawnStatus::TransportFailed;
    std::string id;
    std::string detail;
    std::optional<NpcSpawnReceipt> receipt;

    bool succeeded() const { return status == NpcSpawnStatus::Spawned; }
};

/// Per-client actor-open coordinator.  `NpcEmitter` remains the wire layer;
/// this class owns roster identity, channel allocation and active-spawn state.
/// It deliberately refuses a vendor until a vendor ActorOpen has been captured
/// and encoded, because UVendorComponent.VendorDefId is required by the client.
class NpcSpawnService {
public:
    NpcSpawnService(IGameServerHost& host, std::string client_key,
                    uint32_t first_channel = kRosterFirstChannel);

    /// `assigned_channel`, when given, is used as-is instead of this
    /// service's own counter: the caller (GameServer::drain_gm_spawns) has
    /// already drawn it from the connection's PopulationChannelPool, keyed
    /// by the actor's NetGUID -- the same channel every other population
    /// actor gets, given back once the client acks the close, rather than
    /// a count that only ever climbed (fix/gm-spawn-channels). Zero means
    /// the pool had none left: refused as `ChannelsExhausted`, same as the
    /// counter running out below. Absent (the roster bootstrap's and the
    /// tests' own default): unchanged, this service's counter still climbs
    /// from `first_channel` and steps over the mount/pet/boat rings.
    /// `ch_sequence` is the first fragment's ChSequence on the channel used,
    /// from the pool's own `next_open_sequence` when `assigned_channel` is
    /// given -- continuing the channel's reliable count on a reused index,
    /// not restarting it at the captured 954 (NpcEmitter::first_open_sequence
    /// says why that matters). Defaults to the captured value, right for a
    /// channel this connection has not used yet.
    NpcSpawnResult spawn(const sockaddr_in& addr,
                          const world::NpcPlacement& placement,
                          NpcSpawnMode mode = NpcSpawnMode::CapturedTemplate,
                          std::optional<uint32_t> assigned_channel = std::nullopt,
                          uint32_t ch_sequence = NpcEmitter::kFirstChannelSequence);

    std::vector<NpcSpawnResult> spawn_roster(
        const sockaddr_in& addr, const world::NpcRoster& roster);

    const NpcSpawnReceipt* active(std::string_view id) const;
    size_t active_count() const { return active_.size(); }

private:
    IGameServerHost& host_;
    NpcEmitter emitter_;
    uint32_t next_channel_;
    std::unordered_map<std::string, NpcSpawnReceipt> active_;
};

} // namespace aoc::net
