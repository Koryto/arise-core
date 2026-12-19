#pragma once
// What a delivery of the containers does to Health, Mana and Stamina
// (GameServer::restore_equipment, features/inventory/net/game_server_inventory.cpp).
//
// The login's delivery fills them. The `Character` constructor filled the
// pools before any gear was worn, and a starting kit granted by that very
// delivery raises MaxHealth/MaxMana/MaxStamina without ever raising `current`
// with them (`VitalPool::set_maximum`): without the fill a character would
// come into the world short of full (docs/open-defects.md, "Worn gear's
// MaxHealth/MaxMana/MaxStamina reached nothing").
//
// Every later delivery on the same connection is a re-delivery: a path set
// `ClientState::equipment_restore_sent` back to false to have the containers
// go out whole again -- a craft or a bag move whose storage event did not go,
// a failed vendor or trade transaction, the client's own data request. None
// of those is a reason to heal, and each one used to put a player in a fight
// back at full health. They leave the pools where they are.
#include "net/connection/client_state.h"

namespace aoc::net {

/// Whether the delivery of the containers beginning now is the login's: true
/// for the first one on this connection, false for every re-delivery after
/// it. The first is the login's whatever its sends then do, so a login whose
/// containers did not go out is not filled later by a re-delivery that may
/// come in a fight. The latch is `ClientState::login_delivery_begun`, cleared
/// with `equipment_restore_sent` at a new login (`ClientState::init_sequences`).
inline bool take_login_delivery(ClientState& cs) {
    if (cs.login_delivery_begun) return false;
    cs.login_delivery_begun = true;
    return true;
}

}  // namespace aoc::net
