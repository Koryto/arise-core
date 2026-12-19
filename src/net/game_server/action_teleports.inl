// Included inside GameServer (game_server.h), after dialogue.inl.
//
// The action responses that move the player (EActionResponse::Teleport,
// world/action_teleports.h, design/action-teleports.json, docs/elevators.md).
// Two things fire one here:
//   * a dialogue choice (dialogue.inl): the BOTTOM Elevator Attendant's
//     "The elevators aren't working..." -> "Again?! Well, let's see if I can
//     help you out here." -> "Ok.", ANV_Hammerrest_elevator_1, which takes the
//     player up the first lift to the Hand of the Just's level;
//   * F on an input whose PlayerInteractionDef completes with one
//     (starter_npcs.inl): the TOP attendant's
//     ANV_FTUE_Dunir_ElevatorAttendant_teleporter_2, ANV_Hammerrest_elevator_2,
//     up the second lift to Hammer Rest.
// Either way the dialogue open closes first, then the player is moved as
// `!goto` moves one (EmberspringService::teleport_player,
// docs/moving-a-player.md): placed over the response's point, held while the
// client loads what is there, and let fall onto it.

const aoc::world::ActionTeleportCatalog& action_teleports() {
    return catalogs_.action_teleports(config_.design_directory);
}

/// Carries out Teleport action response `teleport` for this connection: the
/// dialogue open closes, then the player is moved to the response's place
/// (`ActionTeleport::arrival`), facing its LandingForwardDirection. `via` is
/// what fired it, for the log. True when the move is under way; a refusal
/// (on a mount, not in the world yet) is said to the player.
bool run_action_teleport(ClientState& cs, const std::string& client_key, const std::string& who,
                         const aoc::world::ActionTeleport& teleport, const std::string& via) {
    close_dialogue(cs, client_key, teleport.name + " moves the player");
    const auto to = teleport.arrival();
    const std::string place = fmt::format("{} {:#x}{} at ({:.0f}, {:.0f}, {:.0f})", teleport.destination_name,
                                          teleport.destination,
                                          teleport.description.empty() ? "" : " \"" + teleport.description + "\"",
                                          teleport.position_cm[0], teleport.position_cm[1], teleport.position_cm[2]);
    if (const auto refused = emberspring_.teleport_player(cs, client_key, to[0], to[1], to[2], teleport.yaw_deg)) {
        spdlog::info("[Teleport] {}: {} fires {} {:#x}, to {}; refused: {}", who, via, teleport.name,
                     teleport.response, place, *refused);
        send_trade_callout(cs, client_key, *refused);
        return false;
    }
    spdlog::info("[Teleport] {}: {} fires {} {:#x}, to {}: put {:.0f} cm over it{}, facing {:.0f}", who, via,
                 teleport.name, teleport.response, place, aoc::world::ActionTeleport::kArrivalAboveCm,
                 teleport.snap_to_ground ? " and let fall (SnapToGround)" : " and let fall", teleport.yaw_deg);
    return true;
}
