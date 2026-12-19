#pragma once
// config/boats.json (docs/boats.md 10): a switch for every part of the boat
// flow retail never showed, and the few numbers this server had to choose.
// An absent file is the defaults; a value this server does not know is
// refused rather than guessed at. Read with a file-time reload, as
// config/trade.json is (boats.inl, `boat_settings()`).
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

namespace aoc::world::boats {

struct BoatSettings {
    /// Everything off: no window answer, no deed use, no Rowboat.
    bool enabled = true;
    /// 510 answered with the ships stabled at that harbour (235, captured).
    bool harbour_window = true;
    /// 752 ServerPurchaseStabledVehicle: INFERRED, never captured (the
    /// layout follows the verified RPC parameter rule, docs/boats.md 5.1).
    bool purchase = true;
    /// NoAvailableVehicleSlots: how many ships a character may keep at one
    /// harbour and in all. Not in the client's data; this server's numbers.
    uint32_t max_ships_per_harbour = 2;
    uint32_t max_ships_total = 4;
    /// 700 ServerLaunchStabledVehicle (captured).
    bool launch = true;
    /// The Caravel: template data only, never captured; off, it is neither
    /// sold nor launched.
    bool caravel = false;
    /// Where 286 starts the preview: this far ahead of the player, along
    /// their facing. Retail's is 0 -- both captured 286s carry the player's
    /// own location and yaw (the Corsair's pkt1986 (-1975612.45, 25919.83,
    /// 4172.18) yaw -150.45, where Chadnar stood; the Rowboat's pkt65) -- and
    /// the client moves it with the mouse from there.
    double deploy_preview_distance_cm = 0;
    /// The GameState node table's VehicleDeployRadius (docs/boats.md 4.2):
    /// the client refuses every placement farther than it from the launch
    /// node, so 0 -- what the table carried before -- refuses them all.
    /// Retail's values, captured on every node of every GameState open: 20000
    /// on each of the ten harbours, 40000 on every node at Village (level 3)
    /// or above. The level rule is read off those captures (every Village and
    /// Town carries it, nothing below); retail's own source,
    /// NodeModification.VehicleDeployRadius, has no export here. Read when
    /// the node levels are, so a change takes a restart. Only the harbours'
    /// radius is a setting: the settlements' 40000 from level 3 is the
    /// caravans' constant (features/caravans/data/node_deploy_radii.h), which
    /// the node table carries whether the boats are on or not.
    bool node_deploy_radius = true;
    double harbour_deploy_radius_cm = 20000;
    /// Pawn 151 ServerCancelDeployFromItem(EItemActivationAction) -- the
    /// client's cancel of a preview: answered with 136
    /// ClientCleanUpClientDeployPreview and the preview forgotten. INFERRED:
    /// no capture holds a cancel; the RPC and its parameter are the SDK's.
    bool preview_cancel = true;
    /// The EDeployableStatus that 136 carries for a cancel: 0 Success (no
    /// status written, as after a placement) unless set (INFERRED).
    uint32_t cancel_preview_status = 0;
    /// The deed or the Rowboat used again while its preview stands: "cancel"
    /// takes the preview down (136), "ignore" keeps the one up. Never a
    /// second 286 -- the client stacks every one it is sent. INFERRED.
    std::string deed_use_again = "cancel";
    /// 467 ServerDesummonMount while a preview stands also takes it down
    /// (INFERRED: the mount key is the one a player reaches for).
    bool cancel_preview_on_desummon_mount = true;
    /// The Corsair's open: "retail" yaw 0, as retail's (pkt2669), or
    /// "placement", the yaw the player placed it at.
    std::string corsair_spawn_yaw = "retail";
    /// The Corsair deployable closed when the ship rises (INFERRED for the
    /// Corsair; the Rowboat's is, captured).
    bool close_deployable_on_spawn = true;
    /// The climb splines, ramp interactables and the attachment ports after
    /// the Corsair's open, in one bunch of their own (docs/boats.md 5.3).
    bool ship_extra_components = true;
    /// The ship's parts (StabledVehicleComponent's CaravanComponents, the Sail among them; #1821) after its body,
    /// five a bunch. INFERRED that the client draws them from there; false: the component carries none, as before.
    bool ship_parts = true;
    /// 157 ServerFetchStabledVehicleInventoriesAtNode: false logs it and
    /// answers nothing (the Corsair carries no cargo).
    bool stabled_inventory_reply = false;
    /// The Corsair's fish tanks: F on one opens 203, a crate on the back goes in.
    bool fish_tank = true;
    /// A Titanic fish's crate (Crate_Fishing_Large_*) in a Medium tank;
    /// retail's AllowedFishSizes says no.
    bool fish_tank_allow_titanic = false;
    /// The Rowboat item: deploy, ride, anchor, despawn.
    bool rowboat = true;
    /// Anyone may sit in another's Rowboat (retail's ride input is Public);
    /// false keeps it to its owner.
    bool rowboat_public = true;
    /// Require a harbour or the native shallow-water check; false keeps the legacy anywhere override.
    bool dock_requires_harbour = true;
    /// How far past a harbour's own turn-in radius a dock is still taken
    /// (0: the radius alone).
    double dock_range_slack_cm = 0;
    /// How long after a dock the ship's actors are closed (retail 10.1 s).
    uint32_t dock_close_ms = 10000;
    /// 695 ServerInstallStabledVehicleComponent: INFERRED, never captured.
    bool install_components = false;
    /// 991 ServerTryRecoverVehicle and Vehicle_Recovery: INFERRED.
    bool recovery = false;
    /// The Harbor Master's "Yes, please destroy my active or deploying
    /// ships." (AR_ResetShips): its dialogue is decoded, the effect INFERRED.
    bool reset_ships_dialogue = true;
    /// Vehicle_TurnIn and the 282 toast: INFERRED, off.
    bool turn_in = false;
    /// A ship at sea when its player's session ended goes back to its
    /// harbour (retail's AR_ResetShips does the same on request).
    bool reset_on_disconnect = true;
    /// How long a ship at sea stays in the world after its owner logs off, in ms: retail's ABaseVehicle
    /// LogoutDespawnTime (client type layout). The length is the server's choice: it matches CaravanConstants DespawnTime 600000
    /// (docs/caravans-rules.md:44). 0: it goes with its owner (net/boats/parked_ships.h, #1247).
    uint32_t logout_despawn_ms = 600000;
    /// The owner sheet sent at boarding: "naval" the six naval rows
    /// (docs/boats.md 5.5 #9), "none" nothing.
    std::string owner_stats = "naval";
    /// How near the Harbor Master's dialogue NPC a harbour's own Harbor
    /// Master must stand to be the harbour the window is for.
    double harbor_master_reach_cm = 1000;
    /// A ship sunk at sea (docs/boats.md 4.15): how long it waits at its harbour before it may be launched again, in seconds, and
    /// the copper its repair costs, taken with the launch fee by the launch that ends the wait. Both are this server's choice
    /// (owner decision 2026-12-06: "gold + wait"; no capture holds a sunk ship): half an hour, and a tenth of the Corsair's
    /// 180000 copper purchase (docs/boats.md 2).
    uint32_t sunk_repair_seconds = 1800;
    uint32_t sunk_repair_copper = 18000;
    /// The reach of a ship's hull body in the combat world, in cm (docs/boats.md 4.15): what a blow measures to past the ship's
    /// middle. INFERRED, a calibration knob: no capture holds a hit on a ship; the Corsair's cooked climb points span 1232 cm aft
    /// and 390 cm abeam of its root (net/boats/ship_view.cpp kShipClimbs, BP_CorsairBase), so 1000 takes in most of its deck.
    double ship_hull_radius_cm = 1000;
    /// How long a ship stays locked in combat after taking hull damage or firing its weapon in PvP, in seconds.
    /// Exceeds PotionLauncher_Explosive's 6 s cooldown + 5 s max flight so a ship cannot dock or recover between volleys.
    double combat_lock_seconds = 15.0;

    static BoatSettings from_json(const nlohmann::json& document) {
        BoatSettings s;
        if (!document.is_object()) throw std::runtime_error("config/boats.json is a JSON object");
        const auto boolean = [&](const char* key, bool& into) {
            if (const auto it = document.find(key); it != document.end()) {
                if (!it->is_boolean()) throw std::runtime_error(std::string(key) + " is true or false");
                into = it->get<bool>();
            }
        };
        const auto count = [&](const char* key, uint32_t& into) {
            if (const auto it = document.find(key); it != document.end()) {
                if (!it->is_number_unsigned()) throw std::runtime_error(std::string(key) + " is a whole number");
                into = it->get<uint32_t>();
            }
        };
        const auto real = [&](const char* key, double& into) {
            if (const auto it = document.find(key); it != document.end()) {
                if (!it->is_number() || it->get<double>() < 0)
                    throw std::runtime_error(std::string(key) + " is a number, 0 or more");
                into = it->get<double>();
            }
        };
        const auto choice = [&](const char* key, std::string& into, std::initializer_list<const char*> allowed) {
            if (const auto it = document.find(key); it != document.end()) {
                const auto text = it->is_string() ? it->get<std::string>() : std::string{};
                std::string listed;
                for (const auto* each : allowed) {
                    if (text == each) { into = text; return; }
                    listed += (listed.empty() ? "" : ", ") + std::string(each);
                }
                throw std::runtime_error(std::string(key) + " is one of " + listed);
            }
        };
        boolean("enabled", s.enabled);
        boolean("harbour_window", s.harbour_window);
        boolean("purchase", s.purchase);
        count("max_ships_per_harbour", s.max_ships_per_harbour);
        count("max_ships_total", s.max_ships_total);
        boolean("launch", s.launch);
        boolean("caravel", s.caravel);
        real("deploy_preview_distance_cm", s.deploy_preview_distance_cm);
        boolean("node_deploy_radius", s.node_deploy_radius);
        real("harbour_deploy_radius_cm", s.harbour_deploy_radius_cm);
        boolean("preview_cancel", s.preview_cancel);
        count("cancel_preview_status", s.cancel_preview_status);
        if (s.cancel_preview_status > 19)
            throw std::runtime_error("cancel_preview_status is an EDeployableStatus, 0 to 19");
        choice("deed_use_again", s.deed_use_again, {"cancel", "ignore"});
        boolean("cancel_preview_on_desummon_mount", s.cancel_preview_on_desummon_mount);
        choice("corsair_spawn_yaw", s.corsair_spawn_yaw, {"retail", "placement"});
        boolean("close_deployable_on_spawn", s.close_deployable_on_spawn);
        boolean("ship_extra_components", s.ship_extra_components);
        boolean("ship_parts", s.ship_parts);
        boolean("stabled_inventory_reply", s.stabled_inventory_reply);
        boolean("fish_tank", s.fish_tank);
        boolean("fish_tank_allow_titanic", s.fish_tank_allow_titanic);
        boolean("rowboat", s.rowboat);
        boolean("rowboat_public", s.rowboat_public);
        boolean("dock_requires_harbour", s.dock_requires_harbour);
        real("dock_range_slack_cm", s.dock_range_slack_cm);
        count("dock_close_ms", s.dock_close_ms);
        boolean("install_components", s.install_components);
        boolean("recovery", s.recovery);
        boolean("reset_ships_dialogue", s.reset_ships_dialogue);
        boolean("turn_in", s.turn_in);
        boolean("reset_on_disconnect", s.reset_on_disconnect);
        count("logout_despawn_ms", s.logout_despawn_ms);
        choice("owner_stats", s.owner_stats, {"naval", "none"});
        real("harbor_master_reach_cm", s.harbor_master_reach_cm);
        count("sunk_repair_seconds", s.sunk_repair_seconds);
        count("sunk_repair_copper", s.sunk_repair_copper);
        real("ship_hull_radius_cm", s.ship_hull_radius_cm);
        real("combat_lock_seconds", s.combat_lock_seconds);
        return s;
    }

    /// The file; the defaults when there is none. Throws on one that cannot
    /// be read, so the caller can say so and keep what it had.
    static BoatSettings load(const std::filesystem::path& path) {
        std::ifstream in(path);
        if (!in) return {};
        return from_json(nlohmann::json::parse(in));
    }
};

}  // namespace aoc::world::boats
