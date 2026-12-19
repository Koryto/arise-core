#pragma once
// `IsMoving` for a player character, as the server answers it: for the
// effect world's view of the character (`CharacterEffectWorld::set_moving`,
// what `IsMoving(GetTarget())` and `IsMoving(GetOwner())` read for a player)
// and for a held ability's drain (`GameServer::drain_held_costs`).
#include <chrono>

struct ClientState;

namespace aoc::net {

/// Whether the character moves: a step within the moving window
/// (`abilities::moving`, which bridges the gaps between the client's batches
/// of moves), unless the player has already let go of the movement keys --
/// the character's own newest move asks to move no more
/// (`MoveStream::wants_move`) and is where the character stands. A ride's
/// moves are the vehicle's and never reach `ClientState::moves`, so on a ride
/// the window alone answers (#1620).
bool player_moving(const ClientState& cs, std::chrono::steady_clock::time_point now);

}  // namespace aoc::net
