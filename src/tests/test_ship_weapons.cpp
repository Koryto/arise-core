// A ship's weapon seat (docs/boats.md 4.16, #1785): who may man the Corsair's radar station, where its potion launcher's shot
// lands and when (world/boats/ship_weapons.h), the design records those numbers are read from, and pins on the server's use of
// them -- the 78 on a station is the radar's before the helm's, the trigger on it is the seat's before the ship's, the seat goes
// with a dismount, a departure, a closing ship and the switch, and the shot lands by the roads every other blow takes. Running
// the seat needs a GameServer and two clients: the probe is docs/boats.md 4.16.
#include "net/boats/ship_layout.h"
#include "net/boats/ship_view.h"
#include "tests/source_pins.h"
#include "world/boats/boat_catalog.h"
#include "world/boats/ship_weapons.h"

#include <nlohmann/json.hpp>

#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace source_pins;
namespace boats = aoc::world::boats;
using boats::PotionLauncher;

namespace {

bool near(double a, double b) { return std::abs(a - b) < 1e-6; }

nlohmann::json load(const std::filesystem::path& path) {
    std::ifstream in(path);
    pin(static_cast<bool>(in), "a design file the test reads is missing", path.string());
    return nlohmann::json::parse(in);
}

/// The entry of `list` whose `key` is `value`.
const nlohmann::json& named(const nlohmann::json& list, const std::string& key, const std::string& value) {
    for (const auto& entry : list)
        if (entry.value(key, "") == value) return entry;
    fail("no design record named", value);
    static const nlohmann::json none;
    return none;
}

uint64_t id_of(const nlohmann::json& text) { return std::stoull(text.get<std::string>(), nullptr, 16); }

void the_crew() {
    assert(boats::may_man("owner", "owner", {}));
    assert(boats::may_man("friend", "owner", {"owner", "friend"}));   // #1785: the owner's party mans it
    assert(!boats::may_man("stranger", "owner", {"owner", "friend"}));
    assert(!boats::may_man("", "owner", {""}));
    std::puts("  [ok] the owner and the owner's party man the station, nobody else");
}

void the_shot() {
    // The station on a ship facing east (yaw 0) and north (yaw 90): its offset turns with the ship.
    const auto east = boats::part_at({100, 200, 300}, 0, {-1010, 0, 455});
    assert(near(east[0], -910) && near(east[1], 200) && near(east[2], 755));
    const auto north = boats::part_at({100, 200, 300}, 90, {-1010, 0, 455});
    assert(near(north[0], 100) && near(north[1], -810) && near(north[2], 755));
    // The fire notify, then 2000 cm/s: 100 m lands 5.0372 s after the trigger.
    assert(near(boats::impact_seconds(10000), 5.0372) && near(boats::impact_seconds(0), 0.0372));
    assert(boats::in_range(10000) && !boats::in_range(10000.5));
    // The 500 cm blast, in three dimensions, with the target's own reach.
    assert(boats::in_blast({0, 0, 0}, {300, 400, 0}) && !boats::in_blast({0, 0, 0}, {300, 400, 1}));
    assert(boats::in_blast({0, 0, 0}, {0, 0, 1400}, 1000) && !boats::in_blast({0, 0, 0}, {0, 0, 1501}, 1000));
    std::puts("  [ok] the shot leaves the station, flies at its speed and strikes inside its blast");
}

void the_records(const std::filesystem::path& root) {
    const auto design = root / "design";
    const auto definition = named(load(design / "ability-definitions.json")["abilities"], "name", "PotionLauncher_Explosive");
    pin(id_of(definition["ability_id"]) == PotionLauncher::kAbility && std::stod(definition["cooldown"].get<std::string>()) ==
            PotionLauncher::kCooldownSeconds,
        "PotionLauncher_Explosive: its id and its 6 s cooldown");
    const auto gate = named(load(design / "ability-gates.json")["records"], "name", "PotionLauncher_Explosive");
    pin(gate["fire_times"].size() == 1 && near(gate["fire_times"][0].get<double>(), PotionLauncher::kFireSeconds),
        "PotionLauncher_Explosive's montage fires its projectile at 0.0372 s");
    const auto projectile = named(load(design / "projectile-records.json")["records"], "name", "PotionLauncher_Projectile");
    pin(projectile["speed"].get<double>() == PotionLauncher::kSpeedCmPerS && projectile["range"].get<double>() == PotionLauncher::kRangeCm,
        "PotionLauncher_Projectile flies 2000 cm/s, 10000 cm far");
    const auto volume = named(load(design / "targeting-volumes.json")["records"], "name", "PotionLauncher_Explosive");
    pin(volume["volumes"].size() == 1 && volume["volumes"][0]["shape"] == "SHAPE_Sphere" &&
            volume["volumes"][0]["sphere_radius"].get<double>() == PotionLauncher::kRadiusCm,
        "where it lands, a 500 cm sphere");
    const auto damage = named(load(design / "ability-damage.json")["abilities"], "name", "PotionLauncher_Explosive");
    pin(damage["hits"].size() == 1 && damage["hits"][0]["key"] == PotionLauncher::kDamageKey &&
            id_of(damage["hits"][0]["hit_id"]) == PotionLauncher::kDamageHit && damage["hits"][0]["stat"] == "Health",
        "its key 2, PotionLauncher_Explosive_Damage, is the Health hit");
    const auto catalog = load(design / "boats.json");
    pin(id_of(catalog["abilities"]["dismount_grounded"]) == PotionLauncher::kDismountGrounded, "General_Dismount_Grounded's id");
    const auto corsair = named(catalog["vessels"], "name", "Corsair");
    const auto radar = named(corsair["attachments"], "kind", "radar");
    pin(radar["offset_cm"] == nlohmann::json::array({-1010.0, 0.0, 455.0}), "the station stands where retail's open puts it (pkt2705)");
    pin(radar["dismount_offset_cm"] == nlohmann::json::array({-940.0, 0.0, -9.509}) &&
            near(radar["dismount_yaw"].get<double>(), 180.0),
        "Corsair radar dismount_offset_cm and dismount_yaw match retail corsair_ship_entering_radar.pcap pkt=908 (#2040)");
    const auto caravel = named(catalog["vessels"], "name", "Caravel");
    pin(caravel["attachments"].size() == 4, "the Caravel defines all four potion launcher spawners (BP_NodeCaravel)");
    for (size_t i = 0; i < 4; ++i) {
        const auto& att = caravel["attachments"][i];
        pin(att["kind"] == "potion_launcher" && att["slot"] == "Auxiliary_" + std::to_string(i + 1) &&
                att["class_path"] == "/Game/Vehicle/Ballistas/PotionLaunchers/BP_PotionLauncherBase.BP_PotionLauncherBase_C" &&
                near(att["offset_cm"][2].get<double>(), 338.0),
            "each Caravel potion launcher mounts BP_PotionLauncherBase at spawner Z 210 + capsule half-height 128 = 338 cm");
        pin(att.contains("dismount_offset_cm") && att["dismount_offset_cm"].size() == 3 &&
                near(att["dismount_offset_cm"][2].get<double>(), 129.522),
            "each Caravel potion launcher defines an inboard deck dismount_offset_cm at Z = 129.522 cm (#2040)");
    }
    // Verify BoatCatalog loading and retail PCAP / Caravel inboard dismount geometry (#2040).
    const auto loaded = boats::BoatCatalog::load(design / "boats.json");
    const auto* loaded_corsair = loaded.vessel_named("Corsair");
    const auto* loaded_caravel = loaded.vessel_named("Caravel");
    pin(loaded_corsair && loaded_caravel, "BoatCatalog loads Corsair and Caravel");
    const boats::BoatAttachment* loaded_radar = nullptr;
    for (const auto& att : loaded_corsair->attachments)
        if (att.kind == boats::BoatAttachment::Kind::Radar) loaded_radar = &att;
    pin(loaded_radar && loaded_radar->dismount_offset_cm &&
            std::abs((*loaded_radar->dismount_offset_cm)[0] + 940.0) < 1e-6 &&
            std::abs((*loaded_radar->dismount_offset_cm)[1]) < 1e-6 &&
            std::abs((*loaded_radar->dismount_offset_cm)[2] + 9.509) < 1e-6 &&
            near(loaded_radar->dismount_yaw, 180.0),
        "BoatCatalog loads Corsair radar dismount_offset_cm and dismount_yaw (#2040)");
    // Retail PCAP corsair_ship_entering_radar.pcap pkt=908: vessel (-2056925.94, 4461.71, 4222.17), yaw 157.89 deg
    // unseats at (-2056055.02, 4107.94, 4212.65) -- must match within 1.0 cm (exact error ~0.06 cm).
    const auto retail_detach = aoc::net::ship_helm_dismount_point(
        {-2056925.94, 4461.71, 4222.17}, 157.89, loaded_radar->dismount_offset_cm);
    const double retail_err_cm = std::hypot(retail_detach[0] - (-2056055.02),
                                            retail_detach[1] - 4107.94,
                                            retail_detach[2] - 4212.65);
    assert(retail_err_cm < 1.0);
    // Corsair radar world point includes kShipMeshBelowRootCm (502.10852 cm) mesh drop.
    const auto corsair_radar_world = aoc::net::ship_deck_world_point(
        {0.0, 0.0, 4222.17}, 0.0, loaded_radar->offset_cm, aoc::net::ShipLayout::kMesh, false, false);
    assert(std::abs(corsair_radar_world[0] - (-1010.0)) < 1e-6 &&
           std::abs(corsair_radar_world[1]) < 1e-6 &&
           std::abs(corsair_radar_world[2] - (4222.17 + 455.0 - aoc::net::kShipMeshBelowRootCm)) < 1e-6);
    // Caravel Auxiliary_1..4 dismount points sit inboard of launcher offset_cm at Z = +129.522 cm (ship-root local).
    for (const auto& att : loaded_caravel->attachments) {
        pin(att.kind == boats::BoatAttachment::Kind::PotionLauncher && att.dismount_offset_cm.has_value() &&
                near(att.dismount_yaw, 0.0),
            "BoatCatalog loads Caravel launcher dismount_offset_cm (#2040)");
        const auto dismount_at_origin = aoc::net::ship_helm_dismount_point({0.0, 0.0, 0.0}, 0.0, att.dismount_offset_cm);
        assert(std::abs(dismount_at_origin[1]) < std::abs(att.offset_cm[1]));
        assert((dismount_at_origin[1] > 0.0) == (att.offset_cm[1] > 0.0));
        assert(std::abs(dismount_at_origin[2] - 129.522) < 1e-6);
    }
    std::puts("  [ok] every number is the client's own record");
}

void the_server(const std::filesystem::path& root) {
    const auto weapons = squash(without_comments(read_source(root / "src/net/game_server/ship_weapons.cpp")));
    const auto at = between(weapons, "std::optional<std::array<double, 3>> GameServer::ship_weapon_at(",
                            "bool GameServer::handle_radar_interact(", "ship_weapon_at");
    pin(has(at, "is_caravel_vessel(") &&
            has(at, "ship_deck_world_point(boat.where, boat.facing, attachment->offset_cm, aoc::net::ShipLayout::kMesh, false, is_caravel)") &&
            !has(at, "part_at("),
        "ship_weapon_at uses ship_deck_world_point with ShipLayout::kMesh for both Corsair and Caravel (#2040)");
    const auto leave = between(weapons, "void GameServer::leave_ship_weapon(", "void GameServer::release_ship_gunner(", "leave_ship_weapon");
    pin(has(leave, "aoc::net::ship_helm_dismount_point(boat->where, boat->facing, attachment->dismount_offset_cm)") &&
            has(leave, "attachment->dismount_yaw") &&
            has(leave, "emit::MountLinkCodec::unseated(detach_at[0], detach_at[1], detach_at[2], facing,") &&
            !has(leave, "unseated(at[0], at[1], at[2] + emit::MountLinkCodec::kRiderSeatHeightCm") &&
            has(leave, "cs.position_current = detach_at;"),
        "leave_ship_weapon unseats at ship_helm_dismount_point without extra +197 cm and updates cs.position_current (#2040)");
    const auto interact = between(weapons, "bool GameServer::handle_radar_interact(", "void GameServer::man_ship_weapon(", "interact");
    pin(in_order(interact, "aoc::live_rates::ship_weapons_on()", "man_ship_weapon(cs, client_key, *owner_cs, owner_key, weapon_actor, channel, zone);") &&
            in_order(interact, "aoc::world::boats::may_man(cs.char_id, owner_cs->char_id, party)", "man_ship_weapon(") &&
            has(interact, "if (!weapon->gunner_key.empty())") && has(interact, "part.opened"),
        "the seat: the switch, the crew, a free station, held by this connection");
    const auto trigger = between(weapons, "bool GameServer::handle_ship_weapon_rpc(", "void GameServer::land_launcher_shot(", "trigger");
    pin(in_order(trigger, "if (!aoc::live_rates::ship_weapons_on()) return refuse(", "cs.launcher_shots.push_back(") &&
            in_order(trigger, "if (now < seat.ready_at) return refuse(", "seat.ready_at = now + PotionLauncher::kCooldownSeconds;") &&
            has(trigger, "if (!aoc::world::boats::in_range(distance)) return refuse(") &&
            has(trigger, "EndAbilityCodec::client_end_ability_at(ability_component,"),
        "a shot: the switch, the cooldown and the range, a refusal ended on the station's component");
    const auto land = between(weapons, "void GameServer::land_launcher_shot(", "void GameServer::settle_ship_weapons(", "land");
    pin(in_order(land, "if (!player_may_harm(cs, npc)) continue;", "burn(tick, records, actor, damage, client_key, false);") &&
            in_order(land, "pair_permissions(cs.char_id, player.actor, false, {}, false)", "land_on_player(") &&
            occurrences(land, "ability_damage(*state, PotionLauncher::kAbility,") == 2,
        "a landing asks the gunner's pair rule and prices both roads off PotionLauncher_Explosive");
    const auto settle = squash(between(without_comments(read_source(root / "src/net/game_server/ship_weapons.cpp")),
                                       "void GameServer::settle_ship_weapons(", "\n}", "settle"));
    pin(in_order(settle, "land_launcher_shot(cs, client_key, shot);", "if (!cs.manning) return;") &&
            has(settle, "if (!aoc::live_rates::ship_weapons_on()) return") && has(settle, "aoc::world::boats::may_man(") &&
            has(settle, "return leave_ship_weapon(cs, client_key, why);"),
        "the heartbeat lands due shots whoever sits, and takes a gunner off when the station, the party or the switch is gone");

    const auto boats_raw = without_comments(read_source(root / "src/net/game_server/boats.cpp"));
    const auto boats_cpp = squash(boats_raw);
    const auto body = [&](std::string_view head, const char* what) { return squash(between(boats_raw, head, "\n}", what)); };
    const auto boat_interact = between(boats_cpp, "bool GameServer::handle_boat_interact(", "void GameServer::board_boat(", "boat interact");
    pin(in_order(boat_interact, "if (handle_radar_interact(cs, client_key, target, zone)) return true;", "board_boat(cs, client_key, zone, cs, client_key);") &&
            !has(boat_interact, "is not this server's yet"),
        "a 78 on any ship's radar station is the seat's, owner and viewer alike");
    pin(in_order(body("bool GameServer::handle_boat_component_rpc(", "component"),
                 "if (handle_ship_weapon_rpc(cs, client_key, channel, data, data_len, pos, end)) return true;",
                 "cs.active_boat->ship->channel != channel"),
        "a block on the manned station's channel is the station's");
    pin(in_order(body("bool GameServer::boat_dismount(", "dismount"), "if (cs.manning) {", "if (cs.riding_boat) {"),
        "a dismount takes the gunner off the station first");
    pin(in_order(between(boats_cpp, "void GameServer::close_boat_actors(", "void GameServer::finish_boat(", "close"),
                 "release_ship_gunner(*cs.active_boat, why);", "send_channel_close("),
        "a closing ship takes its gunner off before the station's channel closes");
    pin(in_order(body("void GameServer::settle_boats(", "settle_boats"), "settle_ship_weapons(cs, client_key);",
                 "if (!cs.active_boat) return;"),
        "every connection's seat and shots are settled, with or without a boat of its own");
    const auto server = squash(without_comments(read_source(root / "src/net/game_server/game_server.cpp")));
    pin(has(server, "if (leaving_cs->riding_boat || leaving_cs->manning) {"), "a departing gunner gets off");
    const auto inbound = squash(without_comments(read_source(root / "src/net/game_server/game_server_inbound.cpp")));
    pin(has(inbound, "if (cs && cs->manning && cs->manning->channel == ch_idx) boat_rider_move_channel = true;"),
        "a party member's moves on the station's population channel are answered");
    std::puts("  [ok] the server seats, fires, lands and lets go where it should");
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path root = argc > 1 ? argv[1] : AOC_REPO_ROOT;
    the_crew();
    the_shot();
    the_records(root);
    the_server(root);
    std::puts("test_ship_weapons: all passed");
    return 0;
}
