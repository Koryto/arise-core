// Ship damage (docs/boats.md 4.15): the repair a sunk ship owes before it sails again (world/boats/stabled_vehicles.h), the
// switches config/boats.json carries for it, and pins on the server's use of them -- the hull stands in the combat world as a
// vehicle body the creature roads skip, its side is asked before the creature branch and only with the live rate on, its Health
// goes out on the ship's own row 17, and a sinking charges, drops and stores in that order. Running the hull needs a GameServer;
// the two-client round is docs/boats.md 4.15 "In-game check".
#include "net/boats/parked_ships.h"
#include "net/boats/ship_open.h"
#include "tests/source_pins.h"
#include "world/boats/boat_settings.h"
#include "world/boats/stabled_vehicles.h"

#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>

using namespace source_pins;
namespace boats = aoc::world::boats;

namespace {

boats::StabledVehicle ship_at(uint64_t node) {
    boats::StabledVehicle ship;
    ship.guid = std::string(32, 'a');
    ship.character_id = "c1";
    ship.template_id = 1;
    ship.home_node = node;
    return ship;
}

void the_repair() {
    auto ship = ship_at(7);
    assert(boats::repair_left_seconds(ship, 1000, 1800) == 0);   // sound
    ship.sunk_at = 1000;
    assert(boats::repair_left_seconds(ship, 1000, 1800) == 1800);
    assert(boats::repair_left_seconds(ship, 2799, 1800) == 1);
    assert(boats::repair_left_seconds(ship, 2800, 1800) == 0);
    assert(boats::repair_left_seconds(ship, 9000, 1800) == 0);

    std::vector<boats::StabledVehicle> ships{ship};
    boats::LaunchAsk ask;
    ask.guid = ship.guid;
    ask.window_node = 7;
    ask.within_harbour = true;
    ask.copper_held = 1000000;
    ask.fee = 1000 + 18000;
    ask.repair_seconds = 1800;
    ask.now = 1000 + 90;   // 1710 s left: 29 minutes, rounded up
    const auto waiting = boats::launch_refusal(ships, ask);
    assert(waiting && waiting->error == boats::StabledVehicleError::GeneralError);
    assert(waiting->callout == "That vessel sank and is under repair; it can sail again in 29 minutes.");
    ask.now = 2800 - 30;
    assert(boats::launch_refusal(ships, ask)->callout == "That vessel sank and is under repair; it can sail again in 1 minute.");
    // Once the wait is over the launch goes on, and the repair is paid with the fee: too little copper for both is refused.
    ask.now = 2800;
    assert(!boats::launch_refusal(ships, ask));
    ask.copper_held = 1000 + 17999;
    const auto poor = boats::launch_refusal(ships, ask);
    assert(poor && poor->error == boats::StabledVehicleError::InsufficientCurrencyLaunch);
    // A sunk ship is still the owner's and listed at its harbour (Destroyed would take it off: listed_at).
    assert(boats::listed_at(ships, 7).size() == 1 && boats::kept(ships) == 1);
    std::puts("  [ok] a sunk ship waits its repair at its harbour, then launches paying it with the fee");
}

void the_switches(const std::filesystem::path& root) {
    const boats::BoatSettings defaults;
    const auto shipped = boats::BoatSettings::load(root / "config/boats.json");
    assert(defaults.sunk_repair_seconds == 1800 && defaults.sunk_repair_copper == 18000 && defaults.ship_hull_radius_cm == 1000);
    assert(shipped.sunk_repair_seconds == defaults.sunk_repair_seconds && shipped.sunk_repair_copper == defaults.sunk_repair_copper &&
           shipped.ship_hull_radius_cm == defaults.ship_hull_radius_cm);
    bool refused = false;
    try { boats::BoatSettings::from_json(nlohmann::json{{"ship_hull_radius_cm", -1}}); } catch (const std::exception&) { refused = true; }
    assert(refused);
    // The Health the hull is told on: row 17 of the open's nine (deploy_open_corsair_pkt2669 block 6, held by test_boat_codecs).
    const auto rows = aoc::net::boats::everyone_stats(300000.0f, 1, 1.0f);
    assert(rows[0].id == 17 && rows[0].stat == aoc::net::boats::kHealthStat && rows[0].value == 300000.0f);
    std::puts("  [ok] config/boats.json carries the repair and the hull's reach, and the hull's Health is row 17");
}

void the_server(const std::filesystem::path& root) {
    const auto damage = squash(without_comments(read_source(root / "src/net/game_server/ship_damage.cpp")));
    // The hull: a dummy with zero stats and combat guids (the creature roads send it nothing), the ship actor what a hit names.
    pin(has(damage, "aoc::net::WagonBody body;") && has(damage, "body.placement.dummy = true;") &&
            has(damage, "body.capsule_guid = actor.ObjectId;") && has(damage, "aoc::net::stand_in(npc_combat_, body);") &&
            !has(damage, "body.stats_guid =") && !has(damage, "body.combat_guid ="),
        "the hull stands as a vehicle body with zero stats and combat guids");
    // Its Health on the ship's own chain: row 17 on StatRepInt32EveryoneProxy, the anchor's writer.
    pin(occurrences(damage, "ShipOpenCodec::stat_rows(ShipOpenCodec::kEveryoneStats, ++boat.everyone_stat_key") == 1 &&
            occurrences(damage, "ShipOpenCodec::stat_rows(ShipOpenCodec::kEveryoneStats, ++view.stat_key") == 1 &&
            occurrences(damage, "{{17, aoc::net::boats::kHealthStat, boat.hull_health}}") == 2,
        "the owner's and a viewer's Health go on row 17, each on its own key chain");
    // The sinking: read off the body on the heartbeat, never inside a strike; then the charge, the row with the crates, the close.
    const auto settle = between(damage, "void GameServer::settle_ship_hull(", "bool GameServer::send_ship_health_to_view(", "settle_ship_hull");
    pin(in_order(settle, "boat.hull_health = static_cast<float>(std::max(0, body->health));", "return sink_ship(cs, client_key);"),
        "the heartbeat reads the hull's Health off its body and sinks a hull at 0");
    const auto sink = between(damage, "void GameServer::sink_ship(", "void GameServer::sweep_ship_hulls()", "sink_ship");
    pin(in_order(sink, "pvp_flags_.killed(boat.last_striker,", "drop_ship_cargo(cs.char_id, owner_name, boat, *ship, synchronized_seconds())") &&
            in_order(sink, "drop_ship_cargo(", "close_boat_actors(cs, client_key, \"it sank\");"),
        "a sinking charges its striker, then lays its crates and stores the row, then closes");
    const auto drop = without_comments(read_source(root / "src/net/game_server/crate_drop.cpp"));
    const auto cargo = squash(between(drop, "std::optional<size_t> GameServer::drop_ship_cargo(", "\n}", "drop_ship_cargo"));
    pin(has(cargo, "staged.state = world::boats::CaravanState::Stabled;") && has(cargo, "staged.sunk_at = sunk_at;") &&
            has(cargo, "added.mule_lost = true;") && has(cargo, "crate_ground_relay_.lay_row(session, *crate);") &&
            in_order(cargo, "dropped_crates_.add(", "stabled_ship_store().save(staged, ground_rows);") &&
            in_order(cargo, "stabled_ship_store().save(staged, ground_rows);", "remove_dropped_crate(serial,"),
        "the crates lie in memory first, the row is stored sunk with their ground rows in one transaction, and a refusal takes them back");

    const auto boats_cpp = squash(without_comments(read_source(root / "src/net/game_server/boats.cpp")));
    pin(in_order(boats_cpp, "boat.observer_open = std::move(observer_open);", "stand_ship_hull(boat, client_key);"),
        "a ship that rises stands its hull");
    const auto park_body = between(boats_cpp, "void GameServer::park_departing_ship(", "void GameServer::settle_parked_ships(", "park");
    pin(in_order(between(boats_cpp, "void GameServer::close_boat_actors(", "void GameServer::finish_boat(", "close_boat_actors"),
                 "forget_ship_hull(boat);", "cs.active_boat.reset();") &&
            !has(park_body, "forget_ship_hull(*cs.active_boat);") &&
            has(park_body, "parked_ship_owners_[cs.char_id] ="),
        "closing forgets the hull while parking keeps the hull live with snapshotted owner metadata (#1939)");
    pin(has(boats_cpp, "staged.sunk_at.reset();") && has(boats_cpp, "ask.fee = (vessel ? vessel->launch_fee_copper : 0) + repair;") &&
            has(boats_cpp, "const auto fee = static_cast<int64_t>(vessel->launch_fee_copper + repair);"),
        "the launch that ends the wait takes the repair with the fee and clears sunk_at in the same transaction");
    const auto server = squash(without_comments(read_source(root / "src/net/game_server/game_server.cpp")));
    pin(in_order(server, "tick_ship_relays();", "settle_parked_ship_hulls();") &&
            in_order(server, "settle_parked_ship_hulls();", "sweep_ship_hulls();"),
        "parked ship hulls settle before stale hulls are swept on the world tick");

    // The pair: the hull's side is the ship's (online or parked), asked before the creature branch, and nothing at all with the switch off.
    const auto pair = squash(without_comments(read_source(root / "src/features/pvp/net/game_server_pair_permissions.cpp")));
    pin(in_order(pair, "} else if (is_ship_hull(target_actor)) {", "} else if (const auto* npc = npc_combat().find(target_actor)) {") &&
            has(pair, "if (!aoc::live_rates::ship_damage_on() || (!owner && !parked_owner)) return std::nullopt;") &&
            has(pair, "parked_ship_side_for(*parked_owner, target_actor)"),
        "pair_permissions answers for online and parked ship hulls before the creature branch, only while ship_damage is on");
    // The creature roads skip it, as they skip a wagon.
    const auto population = squash(without_comments(read_source(root / "src/net/game_server/monster_population.cpp")));
    pin(has(population, "if (is_ship_hull(actor)) return;") &&
            has(population, "return client && ship_known_to(cs, *client->active_boat);") &&
            has(population, "return ship_known_to(cs, parked->boat);"),
        "no creature death for a hull, and connections holding an online or parked ship observe its hull");
    const auto combat = squash(without_comments(read_source(root / "src/features/combat/net/game_server_combat.cpp")));
    pin(has(combat, "if (is_ship_hull(killed)) { damage_ledger_.erase(killed); return; }") &&
            has(combat, "if (is_ship_hull(killed)) return;") &&
            in_order(combat, "const bool hull = is_ship_hull(actor);", "if (hull) continue; replicate_npc_health(") &&
            in_order(combat, "if (wagon_struck(actor)) return; if (hull) return;", "credit_kill("),
        "a hull pays no kill and gets no creature bar on any road");
    const auto attacks = squash(without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp")));
    pin(has(attacks, "if (is_ship_hull(actor)) note_ship_blow(actor, payer, damage);") &&
            has(attacks, "if (is_ship_hull(npc.actor_guid)) return uint8_t{0};") && has(attacks, "if (is_ship_hull(npc.actor_guid)) return false;"),
        "blame names a hull's striker and the class-only answers refuse a hull");
    pin(has(pair, "party_service_.same_group(source->character, target->character)"), "its owner's party has nothing to do with a hull");
    std::puts("  [ok] the server stands, tells, sinks and forgets the hull where it should");
}

void the_parked_combat_pause() {
    using namespace std::chrono;
    using aoc::net::ActiveBoat;
    using aoc::net::BoatKind;
    using aoc::net::BoatPhase;
    using aoc::net::ParkedShips;

    ParkedShips parked;
    ActiveBoat boat;
    boat.kind = BoatKind::Ship;
    boat.phase = BoatPhase::Afloat;
    boat.name = "Corsair";
    boat.vehicle_guid = "ship-guid-1";
    boat.hull_body = true;
    boat.hull_health = 10000.0f;
    boat.hull_max = 10000.0f;
    boat.ship.emplace();
    boat.ship->actor = {0x9001, 1, 2};

    const auto t0 = steady_clock::time_point{seconds(100)};
    assert(!parked.park("owner-1", std::move(boat), 3, t0, seconds(30)).has_value());
    auto* live = parked.find_by_actor(0x9001);
    assert(live != nullptr && live->owner_char_id == "owner-1");

    // 10s elapsed, ship takes a blow -> 15s combat lock pauses the logout timer.
    live->boat.combat.stamp(t0 + seconds(10), 15.0);
    assert(parked.expire(t0 + seconds(10)).empty());
    assert(live->logout_paused_at.has_value());

    // Even past original t0 + 30s, sustained combat prevents despawn.
    live->boat.combat.stamp(t0 + seconds(24), 15.0);
    assert(parked.expire(t0 + seconds(35)).empty());
    assert(parked.find_by_actor(0x9001) != nullptr);

    // Combat ends at t0 + 39s -> 29s of pause added to despawn_at (now t0 + 59s).
    assert(parked.expire(t0 + seconds(40)).empty());
    assert(!live->logout_paused_at.has_value());
    assert(parked.expire(t0 + seconds(59)).empty());
    const auto gone = parked.expire(t0 + seconds(60));
    assert(gone.size() == 1 && gone[0].owner_char_id == "owner-1");
    assert(parked.find_by_actor(0x9001) == nullptr);
    std::puts("  [ok] parked ships stay indexed by actor and pause logout despawn during active combat (#1939)");
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path root = argc > 1 ? argv[1] : AOC_REPO_ROOT;
    the_repair();
    the_switches(root);
    the_server(root);
    the_parked_combat_pause();
    std::puts("test_ship_damage: all passed");
    return 0;
}
