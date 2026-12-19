#pragma once
// Who reaches a corpse's loot: F on a corpse, GameServer::handle_corpse_interact (net/game_server/mob_loot.inl).
//
// A looter stands within `reach_cm` (2D) of where the server has the corpse -- except the one whose corpse it is,
// when the corpse says so. That exception is a landed sport fish's (net/game_server/sport_fishing.inl sport_catch).
// The client offers F on a fish's corpse from much farther than on a creature's: in the live round of 2026-10-08 the
// fisher pressed F six times from 20.6 to 22.2 m off, each press sent and each refused here ("tries Tuna (Small)'s
// corpse from 2057 cm, past 800"), and retail's fishers took corpses lying up to 20.6 m from them
// (docs/sport-fishing.md 11). How far the client's own reach goes is not known, so the fisher's own F is taken as
// said; anyone else is measured as before.
//
// The same rule decides when an open loot window shuts (corpse_window_closes, GameServer::close_corpse_window_if_left).

namespace aoc::world {

inline bool corpse_in_reach(double distance_cm, double reach_cm, bool looter_is_killer, bool killer_reaches_anywhere) {
    return (looter_is_killer && killer_reaches_anywhere) || distance_cm <= reach_cm;
}

/// Whether the loot window a player has open on a corpse that is still there must be closed (docs/mob-drops.md, "Walked or taken
/// away"): the place of both is known and the player is out of the corpse's reach. A place not known leaves the window open -- the
/// window is a courtesy, not a check (the take is measured on its own, corpse_take_refused), so it is not tied to reach.enabled.
inline bool corpse_window_closes(bool place_known, double distance_cm, double reach_cm, bool looter_is_killer,
                                 bool killer_reaches_anywhere) {
    return place_known && !corpse_in_reach(distance_cm, reach_cm, looter_is_killer, killer_reaches_anywhere);
}

}  // namespace aoc::world
