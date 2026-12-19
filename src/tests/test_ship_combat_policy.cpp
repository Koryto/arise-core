// Ship combat lock and PvP recall gates (world/boats/ship_combat_policy.h):
// unit tests for ShipCombatState, evaluate_ship_action, BoatSettings::combat_lock_seconds,
// ActiveBoat::forget_actors preserving combat_until while clearing combat_sent, and
// source pins verifying all five ship recall/removal paths and combat stamping/replication.
#include "net/boats/boat_state.h"
#include "tests/source_pins.h"
#include "world/boats/boat_settings.h"
#include "world/boats/ship_combat_policy.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>

using namespace source_pins;
namespace boats = aoc::world::boats;

namespace {

void test_ship_combat_state() {
    using Clock = boats::ShipCombatState::Clock;
    const auto t0 = Clock::now();

    boats::ShipCombatState state;
    assert(!state.active(t0));
    assert(state.remaining_seconds(t0) == 0);
    assert(!state.combat_sent);

    // Non-positive lock durations do not activate combat.
    state.stamp(t0, 0.0);
    assert(!state.active(t0));
    state.stamp(t0, -3.0);
    assert(!state.active(t0));

    // Standard 15 s combat lock.
    state.stamp(t0, 15.0);
    assert(state.active(t0));
    assert(state.remaining_seconds(t0) == 15);
    assert(state.remaining_seconds(t0 + std::chrono::milliseconds(1)) == 15);
    assert(state.remaining_seconds(t0 + std::chrono::milliseconds(1000)) == 14);
    assert(state.active(t0 + std::chrono::milliseconds(14999)));
    assert(state.remaining_seconds(t0 + std::chrono::milliseconds(14001)) == 1);
    assert(!state.active(t0 + std::chrono::milliseconds(15000)));
    assert(state.remaining_seconds(t0 + std::chrono::milliseconds(15000)) == 0);

    // Extending forward advances combat_until; a shorter stamp never shortens it.
    state.stamp(t0 + std::chrono::seconds(5), 15.0);
    assert(state.remaining_seconds(t0 + std::chrono::seconds(5)) == 15);
    state.stamp(t0 + std::chrono::seconds(6), 2.0);
    assert(state.remaining_seconds(t0 + std::chrono::seconds(6)) == 14);

    // ActiveBoat::forget_actors resets combat_sent for a fresh actor while preserving combat_until.
    aoc::net::ActiveBoat boat;
    boat.combat = state;
    boat.combat.combat_sent = true;
    boat.forget_actors();
    assert(!boat.combat.combat_sent);
    assert(boat.combat.active(t0 + std::chrono::seconds(6)));
    assert(boat.combat.remaining_seconds(t0 + std::chrono::seconds(6)) == 14);

    state.combat_sent = true;
    state.clear();
    assert(!state.active(t0));
    assert(!state.combat_sent);
    std::puts("  [ok] ShipCombatState stamps, extends, expires, and survives forget_actors");
}

void test_evaluate_ship_action() {
    const boats::ShipAction all_actions[] = {
        boats::ShipAction::Dock,
        boats::ShipAction::TurnIn,
        boats::ShipAction::RecoverPreview,
        boats::ShipAction::RecoverPlace,
        boats::ShipAction::ResetShips,
        boats::ShipAction::RowboatDesummon,
    };

    // Out of combat (including Lawless zones): every action is allowed.
    for (const auto action : all_actions) {
        boats::ShipActionContext ctx;
        ctx.action = action;
        const auto decision = boats::evaluate_ship_action(ctx);
        assert(decision.allowed);
        assert(decision.callout.empty());
        assert(decision.reason.empty());
    }

    // Active ship combat blocks every action and reports remaining seconds.
    for (const auto action : all_actions) {
        boats::ShipActionContext ctx;
        ctx.action = action;
        ctx.ship_in_combat = true;
        ctx.ship_combat_remaining_s = 12;
        const auto decision = boats::evaluate_ship_action(ctx);
        assert(!decision.allowed);
        assert(decision.callout.find("12s remaining") != std::string::npos);
        assert(decision.reason.find("ship in combat (12s left)") != std::string::npos);
    }

    // Player combat, PvP combat, and gunner combat each independently block every action.
    for (const auto action : all_actions) {
        {
            boats::ShipActionContext ctx;
            ctx.action = action;
            ctx.player_in_combat = true;
            const auto d = boats::evaluate_ship_action(ctx);
            assert(!d.allowed);
            assert(d.callout.find("remaining") == std::string::npos);
            assert(d.reason.find("player in combat") != std::string::npos);
        }
        {
            boats::ShipActionContext ctx;
            ctx.action = action;
            ctx.player_in_pvp_combat = true;
            const auto d = boats::evaluate_ship_action(ctx);
            assert(!d.allowed);
            assert(d.reason.find("player in PvP combat") != std::string::npos);
        }
        {
            boats::ShipActionContext ctx;
            ctx.action = action;
            ctx.gunner_in_combat = true;
            const auto d = boats::evaluate_ship_action(ctx);
            assert(!d.allowed);
            assert(d.reason.find("gunner in combat") != std::string::npos);
        }
    }

    // Recovery placement range cap: allowed within cap, refused beyond cap, combat checked first.
    {
        boats::ShipActionContext ctx;
        ctx.action = boats::ShipAction::RecoverPlace;
        ctx.recovery_distance_cm = 4999.0;
        ctx.max_recovery_range_cm = 5000.0;
        assert(boats::evaluate_ship_action(ctx).allowed);

        ctx.recovery_distance_cm = 5001.0;
        const auto too_far = boats::evaluate_ship_action(ctx);
        assert(!too_far.allowed);
        assert(too_far.callout.find("out of vessel recovery range") != std::string::npos);

        ctx.player_in_pvp_combat = true;
        const auto combat_first = boats::evaluate_ship_action(ctx);
        assert(!combat_first.allowed);
        assert(combat_first.callout.find("while in combat") != std::string::npos);
    }

    std::puts("  [ok] evaluate_ship_action enforces combat and recovery range across all 6 actions");
}

void test_settings_combat_lock(const std::filesystem::path& root) {
    const boats::BoatSettings defaults;
    const auto shipped = boats::BoatSettings::load(root / "config/boats.json");
    assert(defaults.combat_lock_seconds == 15.0);
    assert(shipped.combat_lock_seconds == 15.0);
    bool refused = false;
    try {
        boats::BoatSettings::from_json(nlohmann::json{{"combat_lock_seconds", -1}});
    } catch (const std::exception&) {
        refused = true;
    }
    assert(refused);
    std::puts("  [ok] config/boats.json carries combat_lock_seconds (15 s) and rejects negatives");
}

void test_server_pins(const std::filesystem::path& root) {
    const auto damage = squash(without_comments(read_source(root / "src/net/game_server/ship_damage.cpp")));
    const auto blow = between(damage, "void GameServer::note_ship_blow(", "void GameServer::settle_ship_hull(", "note_ship_blow");
    pin(has(blow, "boat.combat.stamp(now, lock_s);") &&
            has(blow, "note_player_harm(striker_actor, *owner_key);") &&
            has(blow, "mark_pvp_combat(*owner_cs, *owner_key, striker_actor, static_cast<double>(damage));") &&
            has(blow, "striker_cs->active_boat->combat.stamp(now, lock_s);"),
        "note_ship_blow stamps ship combat on both sides and marks PvP combat");

    const auto settle = between(damage, "void GameServer::settle_ship_hull(", "bool GameServer::send_ship_health_to_view(", "settle_ship_hull");
    pin(has(settle, "const bool in_combat = boat.combat.active(std::chrono::steady_clock::now()) || player_in_combat(client_key);") &&
            has(settle, "ShipLayout::kCombatInfo") &&
            has(settle, "NpcCombatCodec::in_combat(") &&
            has(settle, "boat.combat.combat_sent = in_combat;"),
        "settle_ship_hull replicates CombatInfo::bInCombat to the owner's client");

    const auto weapons = squash(without_comments(read_source(root / "src/net/game_server/ship_weapons.cpp")));
    const auto trigger = between(weapons, "bool GameServer::handle_ship_weapon_rpc(", "void GameServer::land_launcher_shot(", "handle_ship_weapon_rpc");
    pin(has(trigger, "impact, seat.owner_key"), "queued launcher shots remember the firing ship's owner");
    const auto land = between(weapons, "void GameServer::land_launcher_shot(", "void GameServer::settle_ship_weapons(", "land_launcher_shot");
    pin(has(land, "if (is_ship_hull(actor)) hit_pvp = true;") &&
            has(land, "if (hit_pvp)") &&
            has(land, "owner_cs->active_boat->combat.stamp("),
        "land_launcher_shot stamps the firing ship's combat timer on PvP hits");

    const auto boats_raw = without_comments(read_source(root / "src/net/game_server/boats.cpp"));
    const auto body = [&](std::string_view head, const char* what) { return squash(between(boats_raw, head, "\n}", what)); };

    const auto dock = body("void GameServer::boat_dock(", "boat_dock");
    pin(in_order(dock, "boat_action_decision(", "boat.docked = true;") && has(dock, "ShipAction::TurnIn") &&
            has(dock, "ShipAction::Dock"),
        "boat_dock enforces combat gate before docking or turning in");

    const auto try_recover = body("void GameServer::boat_try_recover(", "boat_try_recover");
    pin(in_order(try_recover, "ShipAction::RecoverPreview", "send_deploy_preview("),
        "boat_try_recover enforces combat gate before opening recovery preview");

    const auto recover_placed = body("void GameServer::boat_recover_placed(", "boat_recover_placed");
    pin(in_order(recover_placed, "ShipAction::RecoverPlace", "close_boat_actors("),
        "boat_recover_placed enforces combat and distance gates before recovering");

    const auto action_resp = body("bool GameServer::boats_action_response(", "boats_action_response");
    pin(in_order(action_resp, "ShipAction::ResetShips", "boats_reset_ships("),
        "boats_action_response enforces combat gate before AR_ResetShips");

    const auto harbour_hooks = body("void GameServer::boats_attach_harbour_hooks(", "boats_attach_harbour_hooks");
    pin(in_order(harbour_hooks, "ShipAction::ResetShips", "boats_reset_ships("),
        "boats_attach_harbour_hooks enforces combat gate before AR_ResetShips");

    const auto rowboat_use = body("bool GameServer::rowboat_used(", "rowboat_used");
    pin(in_order(rowboat_use, "ShipAction::RowboatDesummon", "kClientDesummonVehicle"),
        "rowboat_used enforces combat gate before desummoning a Rowboat");

    const auto boat_cast = body("void GameServer::boat_cast_from_trigger(", "boat_cast_from_trigger");
    pin(in_order(boat_cast, "ShipAction::RowboatDesummon", "cs.boats.pending_cast = cast;"),
        "boat_cast_from_trigger enforces combat gate on Desummon_Vehicle");

    const auto settle_boats = body("void GameServer::settle_boats(", "settle_boats");
    pin(in_order(settle_boats, "ShipAction::RowboatDesummon", "rowboat_put_away(cs, client_key, \"its Desummon_Vehicle cast ended\");"),
        "settle_boats re-checks combat gate when a Desummon_Vehicle cast completes");

    const auto commands = body("void GameServer::add_boat_commands(", "add_boat_commands");
    pin(has(commands, "boats_reset_ships(cs, client_key, \"!ship reset\")"),
        "GM !ship reset bypasses player combat gate");

    std::puts("  [ok] all five ship recall paths and combat stamping/replication are pinned");
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path root = argc > 1 ? argv[1] : AOC_REPO_ROOT;
    test_ship_combat_state();
    test_evaluate_ship_action();
    test_settings_combat_lock(root);
    test_server_pins(root);
    std::puts("test_ship_combat_policy: all passed");
    return 0;
}
