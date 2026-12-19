#pragma once
// The meshes a GM puts into the world that no creature class wears -- the
// Kraken (docs/skeletal-mesh-actors.md). Each is an engine SkeletalMeshActor
// (net/emitters/skeletal_mesh_actor_emitter.h), opened to every connection in
// the world, with no relevancy close, and closed again only when `clear`
// takes them all down. A connection that starts again gets them opened
// afresh (ClientState::init_sequences forgets its views).
//
// The split GatherableActors and NodeLayoutReplicators follow: this class
// owns the rule and builds the bunches, every send and every channel goes
// through ISkeletalMeshActorSink, which GameServer implements with a thin
// relay.
#include "net/connection/client_state.h"
#include "net/emitters/skeletal_mesh_actor_emitter.h"
#include "net/npc/population_delivery.h"
#include "protocol/net_guid_allocator.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

namespace aoc::net {

class ISkeletalMeshActorSink {
public:
    virtual ~ISkeletalMeshActorSink() = default;

    /// The channel this connection uses for `actor`, taking one from the
    /// population pool if it has none yet (GameServer::acquire_channel).
    virtual uint32_t acquire_channel(ClientState& cs, uint64_t actor) = 0;

    /// The first ChSequence for an open on `channel`, continuing this
    /// connection's own reliable count there (GameServer::next_open_sequence).
    virtual uint32_t open_sequence(ClientState& cs, uint32_t channel) = 0;

    /// Pushes what `delivery` still has (GameServer::deliver_population_view).
    virtual bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel,
                         PopulationDelivery& delivery) = 0;

    /// Closes `channel` and gives it back to the pool, or abandons it when
    /// the close cannot go out (GameServer::close_or_abandon_population_channel).
    /// True once the close went out.
    virtual bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel,
                                   uint64_t actor) = 0;

    /// A fresh server-minted NetGUID block for `key`
    /// (GameServer::allocate_player_block), one per actor.
    virtual aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) = 0;
};

class SkeletalMeshActors {
public:
    /// The Kraken's mesh, as the client's paks hold it
    /// (extracted/json/AOC/Content/Characters/NPC/Creature/Kraken/Meshes/
    /// SK_NPC_Kraken_A_0.json in the archive).
    static constexpr const char* kKrakenMesh =
        "/Game/Characters/NPC/Creature/Kraken/Meshes/SK_NPC_Kraken_A_0.SK_NPC_Kraken_A_0";
    /// Its extent at scale 1, from the glTF export of the same mesh
    /// (extracted/skeletalmeshes-gltf/.../SK_NPC_Kraken_A_0.glb, Y up):
    /// 51.6 m by 23.3 m across and 14.5 m high, no vertex more than 28.8 m
    /// across from its origin, and the origin 5.5 m above its lowest vertex.
    /// `!kraken` stands it this far from the GM, times its scale, so the GM
    /// is not inside it, and this high over the ground, so it lies on it
    /// rather than in it.
    static constexpr double kKrakenDistanceCm = 4000.0;
    static constexpr double kKrakenOriginAboveGroundCm = 551.0;

    explicit SkeletalMeshActors(ISkeletalMeshActorSink& sink) : sink_(sink) {}

    /// Puts `mesh` ("<package>.<object>") into the world under a fresh actor
    /// GUID; every connection is sent its open over the next ticks.
    /// Returns the GUID.
    protocol::emit::FIntrepidNetworkGUID spawn(const std::string& mesh, double x_cm, double y_cm, double z_cm,
                                               double yaw_deg, double scale);

    /// Takes every one down: each connection that has one open is sent its
    /// close over the next ticks. Returns how many there were.
    size_t clear();

    /// On the population's cadence: closes what `clear` took down, pushes
    /// an open still in flight, then opens up to `opens_per_tick` new ones
    /// per connection.
    void tick(::ClientTable& clients, int tick_ms, int opens_per_tick);

private:
    ISkeletalMeshActorSink& sink_;
    std::map<uint64_t, SkeletalMeshActorPlacement> actors_;
    size_t spawned_ = 0;
    std::chrono::steady_clock::time_point next_tick_{};
};

}  // namespace aoc::net
