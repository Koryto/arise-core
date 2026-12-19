#pragma once
// A lock's walk hold, and the release that ends it, as far as one connection is concerned (docs/moving-a-player.md, "A lock's walk
// hold and its release").
//
// While a stun, a root or a trip stands on a player (`aoc::world::locks_movement`), the server does not follow the character's own
// moves: it answers each with a reliable correction into MOVE_None at the spot the lock caught it, so that the character stands still
// on its own screen too (protocol/emit/move_response_codec.h; a correction applies only to a move the client still holds
// unacknowledged, docs/moving-a-player.md, "It is a correction of the client's own move"). MOVE_None is the frozen mode without
// gravity that a teleport holds a pawn in, and the client does not leave it by itself: a teleport ends its hold with a correction
// into MOVE_Falling at the same spot -- retail's tank stood alive and frozen for 11.6 s until it got one (docs/moving-a-player.md:273-276,
// the Release stage, and :297-304, the tank). The hold first ended with the lock and nothing else: the lock's end only brought the
// acknowledgements back, and a stunned player could not move again (Board MR 8, client round 1, 2026-10-22, the stun-walk step:
// "cant move anymore"). So a held stretch OWES the client that release, and this class is where it is paid.
//
// Nothing here sends anything: the receive path (`GameServer::handle_game_data`) asks `answer` for the moves of every packet and
// carries the corrections out in the acknowledgement's place, behind a teleport's own correction for the same move -- a teleport
// moves the player, the hold only keeps it still.
//
// Each move is answered by the first rule that fits:
//
//   Locked   a reliable correction into MOVE_None at the spot the lock caught the character (`at`, `ClientState::position_current`,
//            which the walk does not move under a lock). The release becomes owed, and a release under way is dropped: a second
//            lock catches a client that was let fall.
//   Waiting  owed, no lock, and the player is being teleported or is dead: nothing is sent and the release stays owed. A teleport
//            lets the pawn fall by itself, and a dead player is not let fall (docs/moving-a-player.md:289-293). A release under
//            way is dropped with it, because it holds the spot the player has left; it is made again, at the spot the player is
//            at, when it can go.
//   Release  owed, no lock: `PlayerTeleport::let_fall`, the Release stage a teleport ends with and not a copy of it. The first move
//            is answered with the reliable correction into MOVE_Falling at `at` (pawn field 76), and each move that still reports
//            MOVE_None a `PlayerTeleport::kRetry` later with an unreliable one (35), because a correction applies only to a move
//            the client still holds unacknowledged. Before the first MOVE_None, other modes only get ACKs and retain the debt:
//            they can predate the hold. Once release has started, a move in any other mode pays the debt, and so does
//            `PlayerTeleport::kGiveUp` -- with a warning: the client stays frozen. A teleport's fall guard is not used: nothing
//            is placed again here.
//   Nothing  otherwise: the move gets its acknowledgement.
//
// It is not a teleport. `ClientState::teleport` stays empty, because `judge_movement`, the login refresh, the caravans and the
// respawn all read it, and arming it would turn every stun into a teleport.
//
// A move ridden on an elevator goes to the rides and not to the moves this is given (game_server_inbound.cpp:1406), so under a lock
// it is acknowledged, as it was before the hold.
#include "net/character/character_position.h"
#include "net/character/player_teleport.h"
#include "protocol/emit/move_response_codec.h"
#include "protocol/wire/packed_character_move.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::net {

class WalkHold {
public:
    using Clock = PlayerTeleport::Clock;

    /// One correction and the field it goes out on: reliably (76) or not (35). The layout of `EmberspringService::TeleportMoves::Answer`,
    /// which this header cannot name -- emberspring_service.h needs client_state.h, and client_state.h holds a WalkHold.
    struct Answer {
        aoc::protocol::emit::MoveResponseCodec::Correction correction;
        bool reliable = false;
    };
    /// The answer that puts a refused move's pawn (or a mount) back: the correction at `at`, in MOVE_Falling with no velocity, so that the
    /// client is put back and let go as a teleport ends its hold (docs/moving-a-player.md:273-276; MoveResponseCodec::kMoveFalling), reliable
    /// like a lock's hold, so that it is not lost with the datagram it rode. `timestamp_bits` is the refused move's own. The movement judge's
    /// refusals (`GameServer::judge_movement`) and a mount's move a restricted volume refused (the receive path) both answer with it.
    static Answer put_back(uint32_t timestamp_bits, const CharacterPosition& at);

    /// How one packet's worth of the character's own moves is answered.
    struct Moves {
        /// By the answered move's timestamp (`PackedCharacterMove::timestamp_bits`): these moves get a correction instead of
        /// `ClientAckGoodMove`.
        std::map<uint32_t, Answer> corrections;
    };

    /// `moves` are the character's own moves of one packet, in the order they arrived; `locked` is whether a lock stands on the player
    /// now, `at` where the server believes it is (the spot a lock holds it at), `teleporting` whether a teleport is under way for it
    /// (`ClientState::teleport`, now or at the start of the packet) and `alive` whether it may be let fall. `who` is only logged.
    Moves answer(const std::vector<aoc::wire::PackedCharacterMove>& moves, bool locked, const std::optional<CharacterPosition>& at,
                 bool teleporting, bool alive, std::string_view who, Clock::time_point now);

    /// A held stretch has not been paid for yet: the client was held in MOVE_None, and has not been seen free of it, nor the release
    /// given up.
    bool owes_release() const { return owed_; }
    /// A release is under way: the stage a teleport ends with is running, and the next move that reports MOVE_None is answered with
    /// a correction into MOVE_Falling.
    bool releasing() const { return release_.has_value(); }

private:
    bool owed_ = false;
    /// The held stretch has been said in the log; a move that is not locked ends the stretch.
    bool held_ = false;
    std::optional<PlayerTeleport> release_;
};

}  // namespace aoc::net
