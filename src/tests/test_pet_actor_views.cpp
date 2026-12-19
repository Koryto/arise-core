#include "features/combat/net/pet_actor_view.h"

#undef NDEBUG
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {
std::string read(const std::filesystem::path& path) {
    std::ifstream stream(path);
    assert(stream);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
}  // namespace

int main(int argc, char** argv) {
    assert(argc == 2);
    aoc::net::PetActorView view;
    view.actor = {1200, 60, 9876};
    view.generation = 1;
    aoc::protocol::emit::BunchWriter first, second;
    first.write_bits(17, 8);
    second.write_bits(23, 8);
    view.fragments = {first, second};
    std::vector<uint8_t> accepted;
    bool blocked = true;
    const auto send = [&](const auto& fragment) {
        if (blocked && !accepted.empty()) return false;
        accepted.push_back(fragment.data()[0]);
        return true;
    };
    // A full transport window leaves the exact second fragment pending.
    // No pet component/source reference is allowed to escape yet.
    assert(!view.deliver(send));
    assert(view.next == 1 && accepted == std::vector<uint8_t>{17});
    assert(!view.known(1));
    blocked = false;
    assert(view.deliver(send));
    assert((accepted == std::vector<uint8_t>{17, 23}));
    assert(view.known(1));
    assert(view.actor.ServerId == 60 && view.actor.Randomizer == 9876);

    // A reused actor id does not inherit an earlier pet's successful open.
    assert(!view.known(2) && !view.known(0));
    view.retiring = true;
    assert(!view.known(1));
    // Dismissal while paused still completes the retained open before close;
    // finishing it must not publish a usable reference for the retired pet.
    auto retired = aoc::net::PetActorView{};
    retired.actor = view.actor;
    retired.generation = 2;
    retired.fragments = {first, second};
    retired.retiring = true;
    assert(retired.deliver([](const auto&) { return true; }));
    assert(retired.opened && !retired.known(2));
    view = {};
    assert(!view.opened && view.fragments.empty() && !view.known(1));

    // Runtime wiring cannot construct GameServer without a DB. Pin the
    // receipt gates and existing channel/interest paths instead of mocking
    // a second implementation of its wire delivery.
    const std::filesystem::path root = argv[1];
    const auto source = read(root / "src/features/combat/net/game_server_pet_effects.cpp");
    assert(source.find("viewer.remote_player_views.find(body->ObjectId)") != std::string::npos);
    assert(source.find("population_opens_per_tick_") != std::string::npos);
    assert(source.find("player_radius_cm()") != std::string::npos);   // where its owner's body is shown (features/relevancy)
    assert(source.find("deliver_open(viewer, viewer_key, channel, view)") != std::string::npos);
    assert(source.find("if (!view.known(pet_effects_.generation(actor))) continue") != std::string::npos);
    assert(source.find("if (!view.opened) continue;") != std::string::npos);
    assert(source.find("close_or_abandon_population_channel(viewer, key, channel, actor)") != std::string::npos);
    assert(source.find("population_channels.abandon(actor)") != std::string::npos);
    assert(source.find("input.kind = pet.kind") != std::string::npos);
    assert(source.find("return held->pools.max_health") != std::string::npos);
    assert(source.find("const auto creature = aoc::world::npc_owner_actor(caster);") != std::string::npos);
    assert(source.find("if (!state && !creature) return;") != std::string::npos);
    assert(source.find("confirmed.actor_instigator = creature.value_or(character_actor(caster))") != std::string::npos);
    // Flare's actor Source belongs to a connection's successful field open.
    // The pet owner and every observer must translate it before confirming;
    // copying the healer's actor silently drops the hit on their clients.
    const auto confirms_at = source.find("void GameServer::confirm_pet_heal(");
    const auto confirms_end = source.find("void GameServer::sync_pet_status_effects(", confirms_at);
    assert(confirms_at != std::string::npos && confirms_end != std::string::npos);
    const auto confirms = source.substr(confirms_at, confirms_end - confirms_at);
    assert(confirms.find("hit_source_for_viewer(caster, *cs, owner_records)")
           < confirms.find("send_hit_confirmation(*cs"));
    assert(confirms.find("hit_source_for_viewer(caster, viewer, shown)")
           < confirms.find("send_hit_confirmation(viewer"));
    assert(confirms.find("key == *owner") != std::string::npos);  // the owner is told once
    assert(confirms.find("!rule.third_party_hits || !viewer.position_current") != std::string::npos);
    assert(confirms.find("dx * dx + dy * dy + dz * dz > radius * radius") != std::string::npos);
    const auto inventory = read(root / "src/features/inventory/net/game_server_inventory.cpp");
    assert(inventory.find("sync_pet_actor_views(cs, client_key)") != std::string::npos);
    assert(inventory.find("close_pet_actor_views(pet.actor.ObjectId)") != std::string::npos);
    const auto combat = read(root / "src/features/combat/net/game_server_combat.cpp");
    assert(combat.find("pet->second.known(pet_effects_.generation(actor))") != std::string::npos);
    const auto connection = read(root / "src/net/connection/client_state.h");
    assert(connection.find("pet_actor_views.clear()") != std::string::npos);
    std::cout << "Pet references wait for complete opens and cannot cross generations or retirement\n";
}
