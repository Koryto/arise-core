#include "net/live_world.h"
#include "protocol/schema/schema_registry.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <string>
#include <utility>

int main() {
    auto& schemas = aoc::protocol::schema::SchemaRegistry::instance();
    schemas.load_all();
    aoc::net::LiveWorldConfig config;
    config.use_recording_emitter = true;
    aoc::net::LiveWorld live(schemas, nullptr, nullptr, config);

    const std::string departing = "client-a";
    const std::string staying = "client-b";
    const std::string arriving = "client-c";
    live.on_client_connected(departing);
    live.on_client_connected(staying);

    auto spawn_players = [&](const std::string& key) {
        auto* session = live.sessions().get(key);
        assert(session != nullptr);
        const auto block = live.netguid_allocator().allocate_player_block(key);
        session->netguid_block = block;
        session->pc_netguid = block.player_controller;
        session->pawn_netguid = block.pawn;
        session->player_state_netguid = block.player_state;
        const uint64_t guids[] = {block.player_controller, block.pawn, block.player_state};
        const aoc::protocol::schema::ActorType types[] = {
            aoc::protocol::schema::ActorType::PlayerController,
            aoc::protocol::schema::ActorType::Pawn,
            aoc::protocol::schema::ActorType::PlayerState};
        for (int i = 0; i < 3; ++i) {
            aoc::world::simulation::SimulationActor actor;
            actor.netguid = guids[i];
            actor.type = types[i];
            actor.owner_client_key = key;
            actor.runtime.actor_netguid = guids[i];
            assert(live.actors().spawn(std::move(actor)));
        }
        return block;
    };

    const auto a = spawn_players(departing);
    const auto b = spawn_players(staying);
    assert(live.actors().size() == 6);
    live.broadcast().tick();
    live.on_client_disconnected(departing);

    assert(live.actors().get(a.player_controller) == nullptr);
    assert(live.actors().get(a.pawn) == nullptr);
    assert(live.actors().get(a.player_state) == nullptr);
    assert(live.actors().size() == 3);
    assert(live.actors().get(b.player_controller) != nullptr);
    assert(live.actors().get(b.pawn) != nullptr);
    assert(live.actors().get(b.player_state) != nullptr);

    // The next broadcast tick sends destroys to existing viewers and purges
    // the three departed actors from the visibility manager.
    live.broadcast().tick();
    live.on_client_connected(arriving);
    assert(!live.visibility().is_visible(arriving, a.player_controller));
    assert(!live.visibility().is_visible(arriving, a.pawn));
    assert(!live.visibility().is_visible(arriving, a.player_state));
    live.recording_emitter()->clear();
    live.broadcast().tick();
    bool saw_staying_actor = false;
    for (const auto& spawn : live.recording_emitter()->spawns) {
        if (spawn.client != arriving) continue;
        assert(spawn.netguid != a.player_controller);
        assert(spawn.netguid != a.pawn);
        assert(spawn.netguid != a.player_state);
        if (spawn.netguid == b.player_controller) saw_staying_actor = true;
    }
    assert(saw_staying_actor);
    assert(live.visibility().is_visible(arriving, b.player_controller));
    return 0;
}
