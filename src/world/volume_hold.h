// ============================================================================
//  world/volume_hold.h
//
//  What the restricted volumes (world/restricted_volumes.h) remember of ONE player between two moves, and the one
//  question every move of that player asks (`ask`): a member of ClientState, so no global state. Two things need it.
//
//  1. A refusal that stands (the review of #1565/#1566, second round).
//     A refused move leaves the server's copy of the player where the last accepted move put it, `held_at`, while the
//     player's own screen may carry on: a walker and a mount's rider are corrected back there, but nothing says a boat's
//     helmsman or a wagon's driver is (no correction is captured for either), and a client may ignore the correction
//     it is sent. `RestrictedVolumes::refuses` measures every later move by the straight line from `held_at`,
//     which is not the path the client took: ridden past the corner of carphin_vines from
//     A = (-516500, 449030, 21215) and dismounted at D = (-515000, 451000, 21215), the line A-D passes the box's corner
//     (-516475, 449044) by 11 cm, so the move to D was accepted and the player stood 25 m past it. So a refusal STANDS: while it
//     does, a move that lands farther than `kStepCm` from `held_at` is refused too (and the player corrected or held
//     there as for any refusal), whether it is a ridden move or the first step on foot after getting off. The hold ends
//     with the first move within reach that no volume refuses -- a client that obeyed its correction is back at
//     `held_at` and sends exactly that -- or when the server has placed the player elsewhere (`placed` is no longer
//     `held_at`: a teleport, a respawn), or for a GM walking through the world (`!noclip`).
//
//  2. A start the server does not know.
//     `refuses` asks "does the straight line from where the server last accepted the player to where the move
//     ends cross a box?", which is only the path taken when the move really started there. It did not in two cases, and
//     the line then refused a player who had walked AROUND the box, or put a client back at a place it never took:
//       * datagrams were lost before the move (`drop_epoch` changed since this player's last question): after a stall of
//         the server the path since the last move is unknown (12 000+ cm in 22 s, game_server_receive.cpp,
//         `movement_wall`), so the player may have walked all of it, around the box;
//       * a teleport whose Place stage the client never took was given up after PlayerTeleport::kGiveUp
//         (player_teleport.cpp: `Stage::Place` to `Stage::Abandoned`; EmberspringService::answer_teleport_moves), while
//         `position_current` was already the destination (`EmberspringService::teleport_player`): the client is at the
//         origin, and a line from the destination back to it is nobody's path (`place_not_taken`, set there).
//     For such a move only the DESTINATION can be judged: it is refused when it lies inside a box
//     (`RestrictedVolumes::refuses_arrival`; not a box the server has placed the player in, whose way out stays open),
//     and a hold that stood is dropped, as the place it was measured from is no longer where the player's moves start.
//     A player whose start IS known -- the move after a position check's put-back, a dismount's first step -- keeps
//     the line test.
//
//  Whose question it is: every move of a player the volumes are asked of -- the pawn's own (GameServer::judge_movement)
//  and a mount's, a boat's and a wagon's (GameServer::try_parse_bunch). docs/restricted-volumes.md "Who is asked".
//
//  Pure data and arithmetic: no globals, no clock, no I/O.
// ============================================================================
#pragma once
#include "features/players/net/move_stream.h"

#include <array>
#include <cstdint>
#include <optional>

namespace aoc::world {

class RestrictedVolumes;
struct RestrictedVolume;

class VolumeHold {
public:
    /// How far from the place it holds a player a move may land while a refusal stands: one step, MoveStream::kMaxStepCm
    /// (features/players/net/move_stream.h:31), the client's own NoSmoothUpdateDistance, 1000 cm: over it the client's own proxy of a
    /// neighbouring move snaps instead of gliding, so a move that lands farther from the held place is a jump, not a step
    /// (docs/remote-players.md "Movement", read from the live client's memory). Referenced, not copied: src/world already includes
    /// features/players headers (world/fall_damage.h).
    static constexpr double kStepCm = aoc::players::MoveStream::kMaxStepCm;

    struct Answer {
        /// The box the move ends in or crosses. Null for a move only the hold kept back (out of reach of the held place).
        const RestrictedVolume* volume = nullptr;
        bool refused = false;
    };

    /// Whether a move of this player is refused, and by what. `placed` is where the server last accepted the player (`ClientState::position_current`),
    /// `to` where the move ends, `no_clip` a GM walking through the world, `drop_epoch` the server's count of inbound stretches that lost
    /// datagrams (`GameServer::inbound_drop_epoch_`). Nothing is refused for a player the server has not placed or a GM at !noclip.
    /// A refusal sets the hold at `placed`; the first move within reach of it that nothing refuses ends it (see above).
    Answer ask(const RestrictedVolumes& volumes, const std::optional<std::array<double, 3>>& placed, const std::array<double, 3>& to, bool no_clip,
               uint64_t drop_epoch);

    /// A teleport the client never took was given up: `position_current` is its destination and the client is somewhere else, so the next move's start
    /// is not known (above). EmberspringService::answer_teleport_moves.
    void place_not_taken() { place_not_taken_ = true; }

    /// A refusal stands (the place it holds the player at is `held_at()`).
    bool standing() const { return held_.has_value(); }
    const std::optional<std::array<double, 3>>& held_at() const { return held_; }

private:
    std::optional<std::array<double, 3>> held_;
    std::optional<uint64_t> seen_epoch_;
    bool place_not_taken_ = false;
};

} // namespace aoc::world
