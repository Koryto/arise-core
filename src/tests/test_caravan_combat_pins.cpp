// The wagon is hittable in the running server (docs/caravans.md "Hitting the wagon", docs/caravans-kill.md section 8). GameServer needs a database, so the places where its strike roads meet
// the wagon are pinned by reading the source, like test_class_pass_pins and test_kill_credit do; what the pairs of alignments and the state machine say is held for real in test_caravan_damage (the real
// relationship catalog, through CaravanDamage::side) and test_caravan_death (the service against a recording sink).
//
//   * Each DISPATCH sits FIRST in its function, so that no creature road runs for a wagon before it is told apart: `publish_npc_health` (the one door of `land_hit` and `land_effect_damage`: a wagon's Health goes to
//     CaravanService, the bar is not sent), `queue_npc_death` (a wagon has no creature death), `credit_kill` and `award_kill` (a wagon pays nothing, whichever road killed it), and the three questions "what may
//     a player do to this NPC" (`player_permissions_toward`, both `player_may_harm`).
//   * The roads that do NOT come through `publish_npc_health` tell the wagon themselves, right after their strike: `burn` (its own loop), the pet's blow and the pet's kit hit, and the GM's `creature.kill`
//     (after `npc_combat_.kill`, whose body at Health 0 is the wagon's death only once the service is told).
//   * `pair_permissions` asks the service for the wagon's side BEFORE the creature branch, whose answer for an NPC with no definition is nothing (CaravanDamage::side, test_caravan_damage).
//   * The body: the service says when it stands, moves and is gone (every write of the wagon's place, `raise`, `retire`, `finish_turn_in`), and the relay does nothing but forward.
//
// The text has its carriage returns dropped (source_pins.h), so a CRLF checkout reads the same.
#include "source_pins.h"

#include <filesystem>
#include <string>
#include <string_view>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

namespace {

using namespace source_pins;

const std::filesystem::path kRoot = AOC_REPO_ROOT;

/// What a function does first: the text from its opening brace to the first closing brace in column 0, comments dropped and white space squashed, so that the pin does not depend on how a statement is wrapped.
/// `signature` is the start of its definition; the opening brace ends a line.
std::string opening(std::string_view source, std::string_view signature, const std::string& rule) {
    const auto begin = source.find(signature);
    if (begin == std::string_view::npos) fail(rule + ": the function is gone", std::string(signature));
    const auto brace = source.find("{\n", begin);
    if (brace == std::string_view::npos) fail(rule + ": the function has no body", std::string(signature));
    const auto end = source.find("\n}", brace);
    if (end == std::string_view::npos) fail(rule + ": the function ends nowhere", std::string(signature));
    return squash(without_comments(source.substr(brace + 1, end - brace - 1)));
}

/// The function as `squash(without_comments(...))`, from its signature to the closing brace in column 0.
std::string squashed(std::string_view source, std::string_view signature, const std::string& rule) {
    const auto begin = source.find(signature);
    if (begin == std::string_view::npos) fail(rule + ": the function is gone", std::string(signature));
    const auto end = source.find("\n}", begin);
    if (end == std::string_view::npos) fail(rule + ": the function ends nowhere", std::string(signature));
    return squash(without_comments(source.substr(begin, end - begin)));
}

bool starts_with(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }

void first_statement(std::string_view source, std::string_view signature, std::string_view statement, const std::string& rule) {
    const auto body = opening(source, signature, rule);
    pin(starts_with(body, statement), rule, "the function does not start with " + std::string(statement) + ", it starts with " + body.substr(0, 160));
}

std::string source_of(const char* relative) { return read_source(kRoot / relative); }

void test_each_dispatch_sits_first_in_its_function() {
    const auto population = source_of("src/net/game_server/monster_population.cpp");
    first_statement(population, "void GameServer::publish_npc_health(ClientState& owner,", "if (wagon_struck(actor)) return;",
                    "a strike on a wagon is told to CaravanService before a creature's bar is sent (publish_npc_health)");
    first_statement(population, "void GameServer::queue_npc_death(ClientState& owner, uint64_t actor) {", "if (caravans_.is_wagon(actor)) return;",
                    "a wagon has no creature death: the fall, the burst and the corpse are not queued (queue_npc_death)");

    const auto combat = source_of("src/features/combat/net/game_server_combat.cpp");
    first_statement(combat, "void GameServer::credit_kill(", "if (caravans_.is_wagon(killed)) { damage_ledger_.erase(killed); return; }",
                    "a wagon's kill pays no experience, loot or commission, and its ledger row is let go of (credit_kill)");
    first_statement(combat, "void GameServer::award_kill(", "if (caravans_.is_wagon(killed)) return;",
                    "the pet's blow pays through award_kill and a wagon pays nothing by it either (award_kill)");

    const auto attacks = source_of("src/net/game_server/npc_attacks.cpp");
    first_statement(attacks, "std::optional<uint8_t> GameServer::player_permissions_toward(const aoc::world::NpcCombatant& npc) {",
                    "if (const auto bot = bots_.permissions_of(npc.id)) return bot; if (caravans_.is_wagon(npc.actor_guid)) return uint8_t{0};",
                    "the class answer toward a wagon is nothing: 0, never the undefined of an NPC with no definition (player_permissions_toward)");
    first_statement(attacks, "bool GameServer::player_may_harm(const aoc::world::RelationshipSide& player, const aoc::world::NpcCombatant& npc) {",
                    "if (caravans_.is_wagon(npc.actor_guid)) return false;",
                    "a bare side cannot say whom the wagon's event sets against it: refused (player_may_harm, side)");
    first_statement(attacks, "bool GameServer::player_may_harm(const ClientState& cs, const aoc::world::NpcCombatant& npc) {",
                    "return pair_permissions(cs.char_id, npc.actor_guid, false, {}, true).value_or(0) & aoc::world::combat_action::kHarm;",
                    "a player may harm a wagon by the pair rule on the wagon's alignments, for every class (player_may_harm, connection)");
    std::puts("  [ok] every dispatch is the first statement of its function");
}

void test_the_roads_that_skip_publish_npc_health_tell_the_wagon() {
    const auto combat = source_of("src/features/combat/net/game_server_combat.cpp");
    const auto burn = squashed(combat, "void GameServer::burn(", "burn");
    pin(in_order(burn, "const bool wagon = caravans_.is_wagon(actor);", "for (auto& [key, client] : clients_) {"), "burn asks whether the struck is a wagon before the connections' loop");
    pin(in_order(burn, "confirm_hit(client, client.addr, key, actor, records, strike.damage,", "if (wagon) continue;"), "the owner is still sent the hit confirmation of a tick on a wagon");
    pin(in_order(burn, "if (wagon) continue;", "replicate_npc_health(client, client.addr, key, actor);") && in_order(burn, "if (wagon) continue;", "client.deaths_to_send.push_back(actor);"),
        "a tick on a wagon sends no creature bar and queues no fall");
    pin(in_order(burn, "client.deaths_to_send.push_back(actor);", "if (wagon_struck(actor)) return;") && in_order(burn, "if (wagon_struck(actor)) return;", "credit_kill("),
        "a tick on a wagon is told to CaravanService after the loop and before any experience is paid");

    const auto inventory = source_of("src/features/inventory/net/game_server_inventory.cpp");
    const auto flat = squash(without_comments(inventory));
    pin(occurrences(flat, "replicate_npc_health(cs, cs.addr, client_key, victim);") == 2,
        "the pet's roads that send a creature bar are two (the kit's hit and the pet's blow): a third is a road a wagon would meet without being told apart");
    pin(occurrences(flat, "replicate_npc_health(cs, cs.addr, client_key, victim); wagon_struck(victim);") == 2, "and each tells the wagon right after the bar it sends (the bar of a wagon is not sent: its guids are zero)");
    std::puts("  [ok] burn and the pet's two roads tell a wagon's Health to CaravanService");
}

void test_the_gm_kill_of_a_wagon_ends_in_the_wagons_own_death_path() {
    // The handler runs in test_gm_dev_api_pins against a recording host (wagon_struck after the kill, nothing sent for a wagon); this pins that the server's own text keeps the order the host stands for.
    // The kill's body moved out of gm_dev_api.inl's creature.kill into gm_creature_kill.inl, which `GameServer::gm_kill_creature` and the host of test_gm_dev_api_pins both compile, so `!slay` and `creature.kill` are one death; the pins read it there.
    const auto handler = squash(without_comments(source_of("src/features/gm_tools/net/gm_creature_kill.inl")));   // the file is one function's body
    const auto gm = source_of("src/features/gm_tools/net/gm_dev_api.inl");
    const std::string rule = "creature.kill";
    const auto op = squash(without_comments(between(gm, "api.add({\"creature.kill\"", "api.add({\"player.set_level\"", rule)));
    pin(in_order(op, "const auto kill = gm_kill_creature(actor);", "{\"dead\", kill.dead}") && !has(op, "npc_combat_.kill(") && !has(op, "wagon_struck("),
        "the dev API's creature.kill runs the shared gm_kill_creature and answers what it returns");
    pin(in_order(handler, "if (!npc || !npc_combat_.kill(actor)) return GmKill{};", "const bool wagon = wagon_struck(actor);"),
        "the GM's kill tells the wagon's death to CaravanService after the body is killed (wagon_struck): the body at Health 0 is not a death the service has heard of");
    pin(in_order(handler, "const bool wagon = wagon_struck(actor);", "if (wagon || !watching(cs, *npc)) continue;") && in_order(handler, "if (wagon || !watching(cs, *npc)) continue;", "replicate_npc_health(cs, cs.addr, key, actor);") &&
            in_order(handler, "if (wagon || !watching(cs, *npc)) continue;", "cs.deaths_to_send.push_back(actor);"),
        "and a wagon is sent no creature bar and no creature fall by it (queue_npc_death: a wagon has none)");
    pin(occurrences(handler, "wagon_struck(actor)") == 1, "the handler asks once");
    std::puts("  [ok] the GM's creature.kill ends a wagon in its own death path");
}

void test_the_pair_rule_knows_the_wagon_before_the_creature_branch() {
    const auto pairs = source_of("src/features/pvp/net/game_server_pair_permissions.cpp");
    const auto text = squash(without_comments(pairs));
    pin(in_order(text, "else if (auto wagon = caravans_.wagon_side(target_actor)) {", "else if (const auto* npc = npc_combat().find(target_actor)) {"),
        "the wagon's side is asked BEFORE the creature branch, which answers nothing for an NPC with no definition");
    pin(has(text, "target->side = std::move(*wagon);"), "and the target's side is the wagon's");

    const auto abilities = source_of("src/net/game_server/game_server_abilities.cpp");
    const auto selection = squashed(abilities, "std::optional<aoc::world::Selection> GameServer::selection_of(const ClientState& cs) {", "selection_of");
    pin(in_order(selection, "caravans_.is_wagon(aimed->actor_guid)", "pair_permissions(cs.char_id, aimed->actor_guid, false, {}, true).value_or(0)") &&
            in_order(selection, "pair_permissions(cs.char_id, aimed->actor_guid, false, {}, true).value_or(0)", ": player_permissions_toward(*aimed);"),
        "an aimed wagon is what this player's pair makes it, not the undefined of a creature (selected_creature(nullopt) is an enemy)");
    std::puts("  [ok] the pair rule and the selection read the wagon's own side");
}

void test_the_wagon_is_observed_where_its_view_is_open() {
    const auto population = source_of("src/net/game_server/monster_population.cpp");
    const auto observed = squashed(population, "bool GameServer::npc_observed(const ClientState& cs, uint64_t actor) const {", "npc_observed");
    pin(in_order(observed, "if (!population_actors_.count(actor)) { if (caravans_.is_wagon(actor)) {", "plot_actors_->npc_position(actor)") &&
            in_order(observed, "cs.caravan_views.views.find(actor)", "view->second.delivery.opened"),
        "a wagon's body is observed by the connection that holds its open whole, before the 'everything else is observed' fall-through");

    const auto caravans = source_of("src/net/game_server/caravans.cpp");
    const auto struck = squashed(caravans, "bool GameServer::wagon_struck(uint64_t actor) {", "wagon_struck");
    pin(starts_with(struck, "bool GameServer::wagon_struck(uint64_t actor) { if (!caravans_.is_wagon(actor)) return false;") &&
            has(struck, "caravans_.hit(actor, static_cast<float>(body->health));") && has(struck, "return true;"),
        "wagon_struck: false for every other actor, and for a wagon the body's Health goes to CaravanService::hit");
    pin(has(squashed(caravans, "bool GameServer::wagon_stands(uint64_t actor) const {", "wagon_stands"), "bool GameServer::wagon_stands(uint64_t actor) const { return caravans_.alive(actor); }"),
        "wagon_stands: whether the wagon is standing after the blow is the service's answer (a wagon whose turn-in's outcome is not known took none), not the body's");
    const auto kill = squash(without_comments(source_of("src/features/gm_tools/net/gm_creature_kill.inl")));   // the GM's kill, shared by creature.kill and !slay: the file is one function's body
    pin(in_order(kill, "const bool wagon = wagon_struck(actor);", "const bool dead = !(wagon && wagon_stands(actor));") &&
            in_order(kill, "const bool dead = !(wagon && wagon_stands(actor));", "return GmKill{true, dead};"),
        "the GM's creature.kill answers for a wagon what the service says of it: a wagon that took no blow is not dead");
    std::puts("  [ok] a wagon is observed where its view is open, wagon_struck hands its Health to the service, and wagon_stands answers whether it stands");
}

void test_the_relay_forwards_the_body_and_the_service_says_when() {
    const auto server = source_of("src/net/game_server/game_server.h");
    const auto text = squash(without_comments(server));
    pin(has(text, "void body_stood(const aoc::net::WagonBody& body) override { aoc::net::stand_in(server.npc_combat_, body); }"),
        "the relay stands the body through stand_in, which is the one place a body is stood");
    const auto damage_h = squash(without_comments(source_of("src/features/caravans/net/caravan_damage.h")));
    pin(in_order(damage_h, "world.add(body.placement, body.actor);", "world.bind(body.actor, body.stats_guid, body.combat_guid, body.floating_text_guid, body.capsule_guid, body.server_id, body.randomizer, 0, body.ability_guid);") &&
            in_order(damage_h, "world.bind(body.actor,", "standing->health = body.health;"),
        "stand_in adds the body, binds it with the four zero guids and no channel (the channel is per view), and sets the Health the wagon has");
    pin(has(text, "void body_moved(uint64_t actor, double x_cm, double y_cm, double z_cm) override {") && has(text, "server.npc_combat_.moved(actor);"),
        "the relay moves the body and tells the combat world's grid");
    pin(in_order(text, "void body_gone(uint64_t actor) override { server.npc_combat_.forget(actor);", "server.damage_ledger_.erase(actor);"),
        "the relay lets go of the body and of the blows dealt to it");

    const auto service = source_of("src/features/caravans/net/caravan_service.cpp");
    const auto raise = squashed(service, "CaravanService::Spawned CaravanService::raise(", "raise");
    pin(in_order(raise, "damage_.stand(event_key(out.actor.ObjectId), made.params.stats)", "stand_body(made);") && in_order(raise, "stand_body(made);", "start_event(made, owner_key);"),
        "the body stands when CaravanDamage holds the wagon, and before its event starts");
    pin(occurrences(without_comments(service), "sink_.body_stood(") == 1 &&
            has(squashed(service, "void CaravanService::stand_body(", "stand_body"),
                "sink_.body_stood(CaravanDamage::body(wagon.params, wagon.sheet.physical_mitigation_rating, wagon.sheet.magical_mitigation_rating));"),
        "stand_body is the only place the service stands a body, at the Health and armor ratings the wagon has");
    const auto settled = squashed(service, "CaravanService::Settled CaravanService::settle_turn_in(", "settle_turn_in");
    pin(in_order(settled, "turn_in_.abandon(turn_in_wagon(wagon, at), owner_key, why);", "sink_.body_gone(actor); stand_body(wagon); return Settled::Abandoned;"),
        "a turn-in that is abandoned lets the body go and stands it again at the wagon's Health: the blows it refused did not count");
    const auto retire = squashed(service, "CaravanService::retire(", "retire");
    pin(in_order(retire, "damage_.forget(event_key(it->first));", "sink_.body_gone(it->first);"), "retire lets go of CaravanDamage's hold and of the body together");
    const auto turned = squashed(service, "void CaravanService::finish_turn_in(", "finish_turn_in");
    pin(in_order(turned, "damage_.forget(event_key(actor));", "sink_.body_gone(actor);"), "a wagon that is in the stable is nobody's to hit: its body goes with CaravanDamage's hold");

    // Every write of the wagon's place tells the body (the combat world keeps the grid cell the strike roads search by).
    pin(occurrences(without_comments(service), "params.z_cm = ") == 4, "the wagon's place is written in four places (drove, finish, place_wagon, unstuck_placed): a fifth is a place the body does not follow");
    const auto drove = squashed(service, "void CaravanService::drove(", "drove");
    const auto finish = squashed(service, "void CaravanService::finish(::ClientTable& clients, Wagon& wagon) {", "finish");
    const auto placed = squashed(service, "void CaravanService::place_wagon(", "place_wagon");
    const auto unstuck = squashed(service, "bool CaravanService::unstuck_placed(", "unstuck_placed");
    pin(in_order(drove, "wagon->params.z_cm = at[2];", "body_follows(*wagon);"), "the ride's drive moves the body");
    pin(in_order(finish, "wagon.params.z_cm = done.spot[2];", "body_follows(wagon);"), "the end of a conversion moves the body");
    pin(in_order(placed, "wagon.params.z_cm = to[2];", "body_follows(wagon);"), "a teleport's placing moves the body");
    pin(in_order(unstuck, "wagon->params.z_cm = rest[2];", "body_follows(*wagon);"), "the Unstuck's placing moves the body");
    std::puts("  [ok] the service says when the body stands, moves and goes, and the relay forwards it");
}

void test_clicking_and_sweeping_the_trailer_reaches_the_wagon() {
    const auto server_cpp = source_of("src/net/game_server/game_server.cpp");
    const auto active = squashed(server_cpp, "void GameServer::handle_active_target(", "handle_active_target");
    pin(in_order(active, "caravans_.wagon_for_target(*call.target)", "cs.defensive_target = target.value_or(") &&
            in_order(active, "caravans_.wagon_for_target(*call.target)", "cs.active_target = *target;"),
        "ServerSetActiveTarget canonicalizes a TrailerTargetCollision click to the live wagon's actor (#1157)");

    const auto service = source_of("src/features/caravans/net/caravan_service.cpp");
    const auto for_target = squashed(service, "std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> CaravanService::wagon_for_target(", "wagon_for_target");
    pin(has(for_target, "direct != wagons_.end() && !direct->second.dead") &&
            has(for_target, "CaravanOpenCodec::trailer_target_collision(wagon.params.actor).ObjectId == target.ObjectId"),
        "wagon_for_target maps both the live wagon's actor and its TrailerTargetCollision box");
    const auto yaw = squashed(service, "std::optional<double> CaravanService::wagon_yaw_deg(", "wagon_yaw_deg");
    pin(has(yaw, "return found->second.params.yaw_deg;"), "wagon_yaw_deg reads the wagon's live heading");

    const auto movement = source_of("src/net/game_server/npc_movement.cpp");
    first_statement(movement, "double GameServer::npc_facing(const aoc::world::NpcCombatant& npc) {",
                    "if (const auto yaw = caravans_.wagon_yaw_deg(npc.actor_guid)) return *yaw;",
                    "npc_facing asks CaravanService for a wagon's live yaw before the creature tables");

    const auto geometry = squash(without_comments(source_of("src/features/combat/net/game_server_target_geometry.cpp")));
    pin(in_order(geometry, "if (!definition && caravans_.is_wagon(target_actor)) {",
                 "capsule_target_component({npc->x, npc->y, npc->z}, actor_rotation, 34.0, 96.0);") &&
            in_order(geometry, "rotate(actor_rotation, {-370.0, 0.0, 129.0})", "const Point half_extents{280.0, 180.0, 200.0};") &&
            in_order(geometry, "box.shape = aoc::combat::TargetCollisionPrimitive::Shape::Box;", "additional_components.push_back(std::move(trailer));"),
        "target_volume_contains tests both the horse capsule and the rotated TrailerTargetCollision box for a wagon (#1157)");
    std::puts("  [ok] clicking or sweeping TrailerTargetCollision resolves to the live wagon and its rotated trailer box");
}

}  // namespace

int main() {
    test_each_dispatch_sits_first_in_its_function();
    test_the_roads_that_skip_publish_npc_health_tell_the_wagon();
    test_the_gm_kill_of_a_wagon_ends_in_the_wagons_own_death_path();
    test_the_pair_rule_knows_the_wagon_before_the_creature_branch();
    test_the_wagon_is_observed_where_its_view_is_open();
    test_the_relay_forwards_the_body_and_the_service_says_when();
    test_clicking_and_sweeping_the_trailer_reaches_the_wagon();
    std::puts("test_caravan_combat_pins: all passed");
    return 0;
}
