// Member function bodies for WalkHold.
// See net/character/walk_hold.h for the class declaration and what a lock's walk hold and its release are on the wire
// (docs/moving-a-player.md, "A lock's walk hold and its release").

#include "net/character/walk_hold.h"

#include <spdlog/spdlog.h>

namespace aoc::net {

WalkHold::Answer WalkHold::put_back(uint32_t timestamp_bits, const CharacterPosition& at) {
    Answer answer;
    answer.correction.timestamp_bits = timestamp_bits;
    answer.correction.location = at;
    answer.correction.movement_mode = aoc::protocol::emit::MoveResponseCodec::kMoveFalling;
    answer.reliable = true;
    return answer;
}

WalkHold::Moves WalkHold::answer(const std::vector<aoc::wire::PackedCharacterMove>& moves, bool locked,
                                 const std::optional<CharacterPosition>& at, bool teleporting, bool alive,
                                 std::string_view who, Clock::time_point now) {
    using Codec = aoc::protocol::emit::MoveResponseCodec;
    using Stage = PlayerTeleport::Stage;
    Moves out;
    // A move that is not locked ends the stretch the log line below speaks of, whether or not the packet carries any.
    if (!locked) held_ = false;
    for (const auto& move : moves) {
        if (locked) {
            // Nowhere to hold it: the move gets its acknowledgement, and nothing is owed for a hold that was never sent.
            if (!at) continue;
            if (!held_) {
                held_ = true;
                spdlog::info("[WalkHold] {} held at ({:.1f}, {:.1f}, {:.1f}): a lock stands, so its moves are corrected back into "
                             "MOVE_None there until it ends", who, (*at)[0], (*at)[1], (*at)[2]);
            }
            owed_ = true;
            release_.reset();
            Codec::Correction correction;
            correction.timestamp_bits = move.timestamp_bits;
            correction.location = *at;
            correction.movement_mode = Codec::kMoveNone;
            out.corrections[move.timestamp_bits] = {correction, true};
            continue;
        }
        if (!owed_) continue;
        if (teleporting || !alive) {
            // The teleport lets the pawn fall by itself, and a dead player is not let fall. A release under way holds the spot the
            // player has left: it is made again from where the player is, when it can go.
            release_.reset();
            continue;
        }
        if (!at) continue;
        // `at` is still the held spot: no walk was followed under the lock, so letting the pawn fall there does not move it.
        if (!release_) {
            // A short lock can expire before its reliable MOVE_None reaches the client. Walking (or Falling) made before
            // that correction is not proof of release. ACK it without starting the release clock or forgetting the debt;
            // the first MOVE_None that actually reflects the hold must still get its reliable MOVE_Falling.
            if (move.movement_mode != Codec::kMoveNone) continue;
            release_.emplace(PlayerTeleport::let_fall(*at, now));
        }
        const int sent = release_->stage_corrections();
        const auto step = release_->answer(move.location, move.movement_mode, /*may_release=*/true, /*level_visibility_at=*/now, now);
        // Only the letting go: the guard's placing again, for a pawn that fell out of the world, is not this hold's to send.
        if (step.correct && step.movement_mode == Codec::kMoveFalling) {
            auto letting_go = put_back(move.timestamp_bits, release_->to());
            letting_go.reliable = step.reliable;   // the first is reliable, the retries after it are not
            out.corrections[move.timestamp_bits] = letting_go;
        }
        if (release_->stage() == Stage::Release) continue;
        // The stage is over. Abandoned: the client stayed in MOVE_None for `kGiveUp`, the teleport's own rule. Any other stage: it
        // reported a mode other than MOVE_None, so it is free (Guard, Done), or it fell out of the world, which is not the hold's to mend.
        if (release_->stage() == Stage::Abandoned) {
            spdlog::warn("[WalkHold] {} stayed in MOVE_None through {} release correction(s) in {} s: given up, so its client may stay "
                         "frozen at ({:.1f}, {:.1f}, {:.1f})", who, sent, PlayerTeleport::kGiveUp.count(),
                         release_->to()[0], release_->to()[1], release_->to()[2]);
        } else {
            spdlog::info("[WalkHold] {} released: its move at ({:.1f}, {:.1f}, {:.1f}) is in movement mode {}, after {} release "
                         "correction(s)", who, move.location[0], move.location[1], move.location[2], move.movement_mode, sent);
        }
        owed_ = false;
        release_.reset();
    }
    return out;
}

}  // namespace aoc::net
