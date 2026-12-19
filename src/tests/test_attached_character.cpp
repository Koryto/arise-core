// Tumok's totem tree (t_fb1ebfac). The catalog already reads AttachedCharacterSpawnData; this pins the three things
// that card still owed: the companion is stood, its AttachmentReplication is seated_on, and it closes with the owner.
// The pins fail if those calls are removed. The packet check fails if seated_on stops carrying the socket.
// The rules of the link are net/npc/attached_character_service.h's, driven by test_attached_character_service; what is
// pinned here is GameServer's part of it: the heads that forward to the component, the places that ask it, the relay
// that answers it, and the calls that carry the sends (GameServer needs a database, so these are read from the source).
#include "protocol/emit/mount_link_codec.h"
#include "tests/source_pins.h"

#include <cassert>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

namespace {

using source_pins::between;
using source_pins::has;
using source_pins::occurrences;
using source_pins::in_order;
using source_pins::pin;
using source_pins::read_source;
using source_pins::squash;
using source_pins::without_comments;

void pin_spawn_attach_and_close() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto population = without_comments(read_source(root / "src/net/game_server/monster_population.cpp"));
    const auto members = without_comments(read_source(root / "src/net/game_server/monster_population.inl"));
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto service = without_comments(read_source(root / "src/net/npc/attached_character_service.cpp"));
    const auto emitter = without_comments(read_source(root / "src/net/npc/npc_emitter.h"));
    // (a) A companion stands at load, on a placed creature, on a redraw and on a successor. The same call stands in
    // three functions, so each is pinned inside its own: deleting any one of them fails.
    pin(has(population, "stand_attached_character(owner)"), "load stands the attached character");
    pin(has(between(population, "GameServer::stand_placed_creature(", "GameServer::stand_attached_character(",
                    "a placed creature stands it"),
            "stand_attached_character(actor)"),
        "a placed creature stands it");
    pin(has(between(population, "GameServer::stand_population_alternative(", "GameServer::let_go_of_population_view(",
                    "a redraw stands it"),
            "stand_attached_character(actor)"),
        "a redraw stands it");
    pin(has(between(population, "GameServer::stand_population_successor(", "GameServer::retire_population_view(",
                    "a successor stands it"),
            "stand_attached_character(actor)"),
        "a successor stands it");
    // (b) Once both are open, the tree's channel carries seated_on on the blueprint socket: offered to a viewer that
    // already sees the owner, and on the owner's own open, both in the population tick.
    pin(occurrences(between(population, "GameServer::tick_monster_population(", "GameServer::publish_npc_health(",
                            "an open offers the attachment"),
                    "offer_carried_attachment(cs, client_key, actor)") == 2,
        "an open offers the attachment, to a viewer of the owner and on the owner's open");
    pin(has(population, "MountLinkCodec::seated_on("), "the attachment is seated_on");
    pin(has(population, "NpcEmitter::kCharacterMeshOffset"), "AttachComponent is the population mesh export");
    pin(has(population, "def->attached_character_socket"), "the socket is the blueprint's");
    // (c) It closes when the owner dies, when the corpse is retired, and when the owner is redrawn. The deaths loop is the
    // component's, and the tick hands it the deaths before the respawn switch.
    pin(has(service, "detach(actor, \"its owner died\")"), "death closes the attached character");
    pin(has(service, "detach(actor, \"the attached character died\")"), "the death of the attached character drops the link");
    pin(in_order(between(population, "void GameServer::tick_population_slots(", "stand_population_successor(point, now);",
                         "the attached characters close with their owners"),
                 "attached_characters_.deaths(deaths);", "if (!creature_ai().respawn.independent_of_corpse"),
        "the attached characters close with their owners before the respawn switch");
    pin(has(population, "detach_attached_character(actor, why)"), "a corpse close closes it");
    pin(has(population, "detach_attached_character(actor, \"its owner was redrawn\")"), "a redraw closes the old one");
    // A pull keeps the owner open on hate. The tree must stay with that view, not close on the spawn radius.
    pin(has(population, "carried_owner_still_watched(it->first, cs, client_key)"),
        "a pull does not close the attached character while its owner is watched");
    pin(has(population, "carried_owner_still_watched(actor, cs, client_key)"),
        "a pull reopens the attached character with its owner");
    // That a tree is not targetable, is untouchable and never stands another tree is test_attached_character_service's
    // ("the tree is not targetable", "the tree is untouchable", "stand clears the tree's own attached character").
    // The heads that forward to the component, each in its own function.
    const auto head = [&](std::string_view first, const std::string& rule) {
        return squash(between(population, first, "\n}\n", rule));
    };
    pin(has(head("uint64_t GameServer::stand_attached_character(", "stand_attached_character is a head"),
            "return attached_characters_.stand(owner);"),
        "stand_attached_character hands the stand to the component");
    pin(has(head("void GameServer::detach_attached_character(", "detach_attached_character is a head"),
            "attached_characters_.detach(actor, why);"),
        "detach_attached_character hands the close to the component");
    pin(has(head("void GameServer::offer_carried_attachment(", "offer_carried_attachment is a head"),
            "attached_characters_.offer(client_key, actor, cs.population_views, cs.population_attach_sent);"),
        "offer_carried_attachment hands the offer to the component, with this connection's views and sent marks");
    pin(has(head("bool GameServer::carried_owner_still_watched(", "carried_owner_still_watched is a head"),
            "return attached_characters_.owner_watched(actor, cs.population_views, client_key);"),
        "carried_owner_still_watched asks the component, with this connection's views");
    // The places that ask the component: the open candidates, both lets-go, the gate, the open pass.
    pin(has(head("void GameServer::population_open_candidates(", "population_open_candidates asks for the tree"),
            "attached_characters_.tree_of(out[i]->first)"),
        "a candidate owner's tree is a candidate with it");
    pin(has(head("void GameServer::let_go_of_population_view(", "let_go_of_population_view forgets the sent mark"),
            "attached_characters_.forget_sent(actor, cs.population_attach_sent);"),
        "a let-go forgets the sent mark of the actor and of its tree");
    pin(has(head("void GameServer::retire_population_view(", "retire_population_view forgets the sent mark"),
            "attached_characters_.forget_sent(actor, cs.population_attach_sent);"),
        "a retire forgets the sent mark of the actor and of its tree");
    pin(has(head("void GameServer::judge_population_gate(uint64_t actor, const PopulationActor& entry, const",
                 "judge_population_gate moves the tree"),
            "attached_characters_.follow_gate(actor, open);"),
        "the tree follows its owner's gate");
    const auto open_pass = between(population, "GameServer::tick_monster_population(", "GameServer::publish_npc_health(",
                                   "the open pass asks the component");
    pin(has(squash(open_pass), "if (attached_characters_.linked(actor)) offer_carried_attachment(cs, client_key, actor);"),
        "an observed actor with a link is offered its attachment");
    pin(in_order(open_pass, "if (population_gate_closed_.count(actor)) continue;",
                 "if (attached_characters_.held_back(actor)) continue;"),
        "a tree is held out of the world with its owner, after the actor's own gate");
    // What the component asks of the server: a stand is a placed creature (which stands its own tree, and so calls the
    // component again), a retire is a corpse (which detaches the tree, and so calls it again).
    pin(has(head("aoc::net::StoodAttachedCharacter GameServer::AttachedCharacterRelay::stand(", "the relay stands the tree"),
            "server.stand_placed_creature(std::move(placement))"),
        "the sink stands a tree as a placed creature");
    pin(has(head("void GameServer::AttachedCharacterRelay::retire(", "the relay retires the tree"),
            "server.retire_population_corpse(tree, why);"),
        "the sink retires a tree as a corpse");
    // The link lives in the component alone, and the component is built on the relay declared before it.
    pin(!has(population, "population_attached_") && !has(population, "population_carried_") &&
            !has(members, "population_attached_") && !has(members, "population_carried_"),
        "GameServer keeps no link maps of its own");
    pin(in_order(members, "AttachedCharacterRelay attached_character_relay_{*this};",
                 "aoc::net::AttachedCharacterService attached_characters_{attached_character_relay_};"),
        "the component is built on the relay, declared before it");
    // The in-place respawn (the switch off) stands the tree again.
    pin(has(server, "stand_attached_character(actor)"), "an in-place respawn stands it again");
    // +16 is stats in this mint. The mesh export must not be that.
    pin(has(emitter, "kCharacterMeshOffset = 18"), "the mesh export is +18, not the stats guid");
    // Round 2 Fix 1: planting invalidates spawn_ground_ so ground_unopened / late open never snaps the planted tree
    // back to Tumok's initial spawn; broadcast_detached marks notified watchers in population_attach_sent; planted trees
    // never rotate via face_target.
    const auto move_body = head("std::array<double, 3> GameServer::AttachedCharacterRelay::move_attached(",
                                "move_attached invalidates spawn_ground_ and grounds to tree standing height");
    pin(has(move_body, "server.spawn_ground_.erase(entry->second.placement.id);"),
        "move_attached erases stale spawn_ground_ cache entry");
    pin(has(move_body, "aoc::world::standing_height_of(tree_def)"),
        "move_attached grounds using the tree's standing height");
    pin(!has(move_body, "send_npc_movement_to_watchers("),
        "move_attached does not broadcast movement before broadcast_detached");
    const auto detach_body = head("void GameServer::AttachedCharacterRelay::broadcast_detached(",
                                  "broadcast_detached marks notified watchers in population_attach_sent");
    pin(has(detach_body, "cs.population_attach_sent.insert(tree);"),
        "broadcast_detached inserts tree into population_attach_sent when detach block went out");
    const auto movement = without_comments(read_source(root / "src/net/game_server/npc_movement.cpp"));
    const auto ground_unopened = squash(between(movement, "void GameServer::ground_unopened(", "\n}\n",
                                                "ground_unopened skips planted trees"));
    pin(has(ground_unopened, "if (attached_characters_.is_planted_tree(npc.actor_guid)) return;"),
        "ground_unopened returns early for planted trees");
    const auto face_target = squash(between(movement, "void GameServer::face_target(", "\n}\n",
                                            "face_target skips planted trees and zero-speed actors"));
    pin(has(face_target, "if (attached_characters_.is_planted_tree(npc.actor_guid) || !(run_speed(npc) > 0.0)) return;"),
        "face_target returns early for stationary planted trees");
    // Round 2 Fix 4: initial population open replays standing visible or FX-bearing NPC effects.
    pin(has(open_pass, "EffectInstanceCodec::effects_delta_at("),
        "tick_monster_population replays standing NPC effects on initial open");
}

void attachment_bytes_carry_the_socket() {
    const aoc::protocol::emit::MountLinkCodec::Reference mesh{0x1000612, 7, 9};
    const auto right = aoc::protocol::emit::MountLinkCodec::seated_on(
        0x1000600, 7, 9, mesh, "hand_weapon_rSocket");
    const auto left = aoc::protocol::emit::MountLinkCodec::seated_on(
        0x1000600, 7, 9, mesh, "hand_weapon_lSocket");
    pin(right.bit_pos() > 64, "seated_on writes the six attachment commands");
    pin(right.bytes() != left.bytes(), "seated_on carries the socket, so a different socket is a different bunch");
}

}  // namespace

int main() {
    pin_spawn_attach_and_close();
    attachment_bytes_carry_the_socket();
    std::cout << "attached character: stood, seated_on, closed with the owner\n";
    return 0;
}
