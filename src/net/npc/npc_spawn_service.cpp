// ============================================================================
//  net/npc_spawn_service.cpp
// ============================================================================
#include "net/npc/npc_spawn_service.h"
#include "net/npc/mount_channels.h"
#include "net/npc/population_channels.h"
#include "net/connection/native_connect_sequencer.h"   // IGameServerHost

#include "protocol/actors/npc_templates.h"

namespace aoc::net {

const char* npc_spawn_status_name(NpcSpawnStatus status) {
    switch (status) {
    case NpcSpawnStatus::Spawned: return "spawned";
    case NpcSpawnStatus::AlreadyActive: return "already_active";
    case NpcSpawnStatus::UnsupportedRole: return "unsupported_role";
    case NpcSpawnStatus::UnknownArchetype: return "unknown_archetype";
    case NpcSpawnStatus::TransportFailed: return "transport_failed";
    case NpcSpawnStatus::ChannelsExhausted: return "channels_exhausted";
    }
    return "unknown";
}

NpcSpawnService::NpcSpawnService(IGameServerHost& host, std::string client_key,
                                 uint32_t first_channel)
    : host_(host), emitter_(host, std::move(client_key)), next_channel_(first_channel) {}

NpcSpawnResult NpcSpawnService::spawn(const sockaddr_in& addr,
                                      const world::NpcPlacement& placement, NpcSpawnMode mode,
                                      std::optional<uint32_t> assigned_channel, uint32_t ch_sequence) {
    NpcSpawnResult result;
    result.id = placement.id;
    if (const auto it = active_.find(placement.id); it != active_.end()) {
        result.status = NpcSpawnStatus::AlreadyActive;
        result.detail = "NPC ID is already active for this client";
        result.receipt = it->second;
        return result;
    }
    if (placement.role == world::NpcRole::Vendor) {
        result.status = NpcSpawnStatus::UnsupportedRole;
        result.detail = "vendor requires a captured template with VendorComponent and VendorDefId";
        return result;
    }
    const bool generated = mode == NpcSpawnMode::GeneratedBlueprint;
    const bool player_body = mode == NpcSpawnMode::PlayerBody;
    if (player_body ? !placement.player_look
        : generated ? (!placement.monster_definition || placement.archetype != placement.monster_definition->archetype)
                    : !protocol::actors::find_npc_template(placement.archetype)) {
        result.status = NpcSpawnStatus::UnknownArchetype;
        result.detail = player_body ? "a player body needs its look (NpcPlacement::player_look)"
                      : generated ? "generated spawn needs a matching resolved Blueprint definition"
                                  : "no captured ActorOpen template for archetype " + placement.archetype;
        return result;
    }

    uint32_t channel;
    if (assigned_channel) {
        // Drawn from the connection's PopulationChannelPool by the caller
        // (GameServer::drain_gm_spawns): zero means the pool had none left.
        channel = *assigned_channel;
        if (!channel) {
            result.status = NpcSpawnStatus::ChannelsExhausted;
            result.detail = "NPC actor channels exhausted";
            return result;
        }
    } else {
        // The mounts' eight channels sit inside this count's range and are not
        // this service's to hand out: an NPC opened on one would share it with a
        // summoned mount, and whichever closed first would take the other down
        // (net/npc/mount_channels.h). The fifty-first GM spawn from 150 landed on 200.
        // The Summoner's pet ring follows the mounts' at once, 208..215, and is
        // not this service's either, so a count that reaches either ring steps
        // past both.
        // The count stops where the lingering zones' own range starts, for the
        // same reason with a Wall or a field in the mount's place
        // (net/npc/population_channels.h).
        if (next_channel_ >= kMountFirstChannel && next_channel_ < kSummonChannelsEnd)
            next_channel_ = kSummonChannelsEnd;
        if (!next_channel_ || next_channel_ >= kLingeringFirstChannel) {
            result.status = NpcSpawnStatus::ChannelsExhausted;
            result.detail = "NPC actor channels exhausted";
            return result;
        }
        channel = next_channel_++;
    }
    NpcSpawnReceipt receipt;
    if (!(player_body ? emitter_.spawn_player_body(addr, placement, channel, &receipt, ch_sequence)
          : generated ? emitter_.spawn_monster(addr, placement, channel, &receipt, ch_sequence)
                      : emitter_.spawn(addr, placement, channel, &receipt, ch_sequence))) {
        result.status = NpcSpawnStatus::TransportFailed;
        result.detail = "ActorOpen transport failed";
        return result;
    }
    active_.emplace(placement.id, receipt);
    // The host keeps what it needs of the spawn -- health, channel, the stats
    // component -- rather than recomputing GUID arithmetic elsewhere.
    host_.on_npc_spawned(placement.id, receipt);
    result.status = NpcSpawnStatus::Spawned;
    result.receipt = std::move(receipt);
    return result;
}

std::vector<NpcSpawnResult> NpcSpawnService::spawn_roster(
        const sockaddr_in& addr, const world::NpcRoster& roster) {
    std::vector<NpcSpawnResult> results;
    results.reserve(roster.placements().size());
    for (const auto& placement : roster.placements())
        results.push_back(spawn(addr, placement));
    return results;
}

const NpcSpawnReceipt* NpcSpawnService::active(std::string_view id) const {
    const auto it = active_.find(std::string(id));
    return it == active_.end() ? nullptr : &it->second;
}

} // namespace aoc::net
