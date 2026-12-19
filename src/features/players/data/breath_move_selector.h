#pragma once
// Pure move-selection rule for `GameServer::observe_breath` (#1930):
// picks the newest world-space foot or based move (ship boarding net, ship deck,
// or elevator platform) to feed into `BreathService::observe`.

#include "protocol/wire/packed_character_move.h"

#include <vector>

namespace aoc::players {

/// Selects the world-space character move that `GameServer::observe_breath`
/// feeds to `BreathService::observe` for an on-foot / climbing / deck-standing
/// player.
///
/// Unbased moves (`trusted`, from `position_moves`) take precedence when present
/// in the same packet (matching `take_elevator_rides`, where stepping off a deck
/// has the last word). When a packet carries only based ship-net / ship-deck /
/// elevator moves (`elevator_rides`, already converted to world coordinates by
/// `deck_move` / `ride_elevator`), the newest such move is returned so latching
/// onto a fishing boat's boarding net or standing on its deck clears
/// `head_under_water` instead of leaving it stuck true from prior swimming.
class BreathMoveSelector final {
public:
    /// Returns a pointer to the move to observe, or `nullptr` when the packet
    /// must not update breath (teleport in flight, movement judge corrected the
    /// move, or neither `trusted` nor `elevator_rides` carries a move).
    static const aoc::wire::PackedCharacterMove* select_foot_move(
        bool placed, bool judged,
        const aoc::wire::PackedCharacterMove* trusted,
        const std::vector<aoc::wire::PackedCharacterMove>& elevator_rides);
};

}  // namespace aoc::players
