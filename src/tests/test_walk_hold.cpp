// A lock's walk hold and the release it owes (net/character/walk_hold.h; docs/moving-a-player.md, "A lock's walk hold and its release").
//
// A stun, a root or a trip holds the character where the server last put it: every move it sends is answered with a reliable
// correction into MOVE_None at that spot. When the lock ended, the client was left frozen in MOVE_None -- the end of the lock only
// brought the acknowledgements back, and a MOVE_None client does not leave that mode by itself (Board MR 8, client round 1,
// 2026-10-22, the stun-walk step: "cant move anymore"). The hold now ends as a teleport's does: with a correction into MOVE_Falling at
// the same spot, reliable first and unreliable every `PlayerTeleport::kRetry` after it, which is the Release stage of
// `PlayerTeleport` (`let_fall`) and not a copy of it.
//
// The rules are driven here on a clock of the test's own, move by move. GameServer needs a live database, so what it does with them
// is pinned at its call sites by reading the source, as test_login_refresh_pins does: that the receive path asks the hold for the
// packet's moves, what it hands over, that a move is answered by a teleport's correction first, then the hold's, then its ack, and
// that a pawn opened again forgets the hold. The first pin, R4, is the one that fails on the code before the hold existed as a class:
// its ack loop built the correction itself and had no release.
#include "source_pins.h"

#include "net/character/walk_hold.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

using aoc::net::CharacterPosition;
using aoc::net::PlayerTeleport;
using aoc::net::WalkHold;
using Codec = aoc::protocol::emit::MoveResponseCodec;
using namespace std::chrono_literals;

namespace {

constexpr uint8_t kNone = Codec::kMoveNone;
constexpr uint8_t kFalling = Codec::kMoveFalling;
constexpr uint8_t kWalking = PlayerTeleport::kMoveWalking;

/// Where the lock caught the character: the default spawn.
const CharacterPosition kHeld{-777762.0, 616611.0, 15944.0};
const auto t0 = PlayerTeleport::Clock::time_point{} + 1000s;

/// One of the character's own moves, by what the hold reads of it: its timestamp, the mode it reports, and where.
aoc::wire::PackedCharacterMove move_at(uint32_t timestamp, uint8_t mode, const CharacterPosition& at = kHeld) {
    aoc::wire::PackedCharacterMove move;
    move.timestamp_bits = timestamp;
    move.location = at;
    move.movement_mode = mode;
    return move;
}

/// What the hold answered the move with this timestamp with, if it did.
const WalkHold::Answer* answered(const WalkHold::Moves& moves, uint32_t timestamp) {
    const auto found = moves.corrections.find(timestamp);
    return found == moves.corrections.end() ? nullptr : &found->second;
}

/// A correction of that move: its reliability, the mode it puts the character in, and the spot.
bool corrects(const WalkHold::Moves& moves, uint32_t timestamp, bool reliable, uint8_t mode, const CharacterPosition& at = kHeld) {
    const auto* answer = answered(moves, timestamp);
    return answer && answer->reliable == reliable && answer->correction.movement_mode == mode
        && answer->correction.timestamp_bits == timestamp && answer->correction.location == at;
}

/// The hold, asked about the moves of one packet by a player who is alive and not being teleported, `kHeld` the spot it is held at.
WalkHold::Moves hear(WalkHold& hold, const std::vector<aoc::wire::PackedCharacterMove>& moves, bool locked, PlayerTeleport::Clock::time_point now,
                     bool teleporting = false, bool alive = true, const CharacterPosition& at = kHeld) {
    return hold.answer(moves, locked, at, teleporting, alive, "Tester", now);
}

/// A move that is not corrected gets its ack.
bool silent(const WalkHold::Moves& moves) { return moves.corrections.empty(); }

void check(bool ok, const std::string& what) { source_pins::pin(ok, "walk hold", what); }

}  // namespace

int main() {
    using namespace source_pins;

    // ---- R4 first: the receive path's ack loop knows nothing of the lock ---------------------------------
    //
    // Before the hold was a class, the loop that answers the packet's moves looked at the lock itself (`hold_walks`) and built the
    // correction into MOVE_None in place, field by field, and the lock's end sent nothing at all. Now the hold answers, and the loop
    // only sends what the teleport and the hold said. (The comments are dropped from what the pins read: they may speak of the lock.)
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto receive = without_comments(read_source(root / "src/net/game_server/game_server_receive.cpp"));
    constexpr std::string_view kPlacedBegins = "bool placed = false;";
    constexpr std::string_view kPlacedEnds = "if (placed) stand_up_after_placing";
    pin(occurrences(receive, kPlacedBegins) == 1 && occurrences(receive, kPlacedEnds) == 1,
        "R4: the ack loop stands between one `bool placed = false;` and one `if (placed) stand_up_after_placing`");
    const auto loop = between(receive, kPlacedBegins, kPlacedEnds, "R4: the ack loop");
    pin(!has(loop, "hold_walks"), "R4: the ack loop does not look at the lock: the walk hold answers for it", "hold_walks");
    pin(!has(loop, ".movement_mode = "), "R4: the ack loop builds no correction of its own: the teleport's and the hold's are built "
        "where they are decided", ".movement_mode = ");
    // The hold's own letting go is not built by hand either: it is `put_back` with the release's reliable flag (a correction written out in
    // `answer` again would leave the walker's, the mount's and the release's corrections free to differ).
    const auto hold_code = without_comments(read_source(root / "src/net/character/walk_hold.cpp"));
    pin(has(hold_code, "put_back(move.timestamp_bits, release_->to())") && !has(hold_code, "movement_mode = Codec::kMoveFalling"),
        "R5: WalkHold::answer lets the pawn fall with a put-back, and builds no Falling correction of its own", "movement_mode = Codec::kMoveFalling");

    // ---- The put-back: what every refused move is answered with ------------------------------------------
    //
    // The movement judge's refusals (a restricted volume's, the gate's, the position check's) and a mount's move a volume refused all answer with
    // this one correction, so they cannot differ: the refused move's own stamp, the place the pawn is put back at, MOVE_Falling with no velocity
    // and no yaw (a teleport's release, docs/moving-a-player.md:273-276), on the reliable field so that it is not lost with the datagram it rode.
    {
        const CharacterPosition at{-516500.0, 449030.0, 21215.0};
        const auto answer = WalkHold::put_back(0x3f800000u, at);
        check(answer.reliable && answer.correction.timestamp_bits == 0x3f800000u && answer.correction.location == at &&
                  answer.correction.movement_mode == kFalling && answer.correction.velocity == CharacterPosition{} && !answer.correction.yaw_deg,
              "a put-back is the reliable correction into MOVE_Falling at the place, under the refused move's own stamp");
    }

    // ---- A stun walk, move by move ------------------------------------------------------------------------
    {
        WalkHold hold;
        check(!hold.owes_release() && !hold.releasing(), "a hold that was never used owes nothing");
        // Three moves under the lock, the character still walking and drifting from the spot: each is corrected back into MOVE_None
        // at the spot, reliably, naming that move -- not the place it drifted to.
        for (uint32_t i = 0; i < 3; ++i) {
            const CharacterPosition drifting{kHeld[0] + 35.0 * (i + 1), kHeld[1] - 12.0 * (i + 1), kHeld[2]};
            const auto out = hear(hold, {move_at(100 + i, kWalking, drifting)}, true, t0 + i * 100ms);
            check(out.corrections.size() == 1 && corrects(out, 100 + i, true, kNone), "a move under the lock gets the reliable MOVE_None at the held spot");
        }
        check(hold.owes_release() && !hold.releasing(), "the lock owes the release, and none is on its way yet");

        // The lock ends. The client took the corrections and is frozen: its first move reports MOVE_None, and it is let fall at the held
        // spot with a reliable correction naming that move (on the code before the hold ended with a release it was only acknowledged).
        const auto freed = t0 + 3s;
        auto out = hear(hold, {move_at(200, kNone)}, false, freed);
        check(out.corrections.size() == 1 && corrects(out, 200, true, kFalling), "the first unlocked MOVE_None move gets the reliable MOVE_Falling at the held spot");
        check(hold.owes_release() && hold.releasing(), "the release is on its way until the client is seen free of MOVE_None");
        // That correction is WalkHold::put_back's, field for field (velocity and yaw included, which `corrects` does not read): the release's own is
        // the reliable flag, nothing else.
        const auto is_put_back = [](const WalkHold::Moves& moves, uint32_t timestamp, bool reliable) {
            const auto* got = answered(moves, timestamp);
            const auto want = WalkHold::put_back(timestamp, kHeld);
            return got != nullptr && got->reliable == reliable && got->correction.timestamp_bits == want.correction.timestamp_bits &&
                   got->correction.location == want.correction.location && got->correction.velocity == want.correction.velocity &&
                   got->correction.movement_mode == want.correction.movement_mode && got->correction.yaw_deg == want.correction.yaw_deg;
        };
        check(is_put_back(out, 200, true), "the release's first correction is a put-back at the held spot, reliable");

        // A move sent before that reached the client still reports MOVE_None: acknowledged, the retry waits for its second.
        out = hear(hold, {move_at(201, kNone)}, false, freed + 500ms);
        check(silent(out), "a MOVE_None move 500 ms on gets its ack");
        out = hear(hold, {move_at(202, kNone)}, false, freed + 1s);
        check(out.corrections.size() == 1 && corrects(out, 202, false, kFalling), "and one a second on gets the unreliable MOVE_Falling again");
        check(is_put_back(out, 202, false), "which is the same put-back, unreliable: the retry differs from the first in the flag alone");

        // The client took it: its first move in any other mode says it is free. Nothing to say, nothing owed.
        out = hear(hold, {move_at(203, kFalling, {kHeld[0], kHeld[1], kHeld[2] - 30.0})}, false, freed + 1200ms);
        check(silent(out), "the first move in another mode gets its ack");
        check(!hold.owes_release() && !hold.releasing(), "and the release is paid");
        out = hear(hold, {move_at(204, kNone)}, false, freed + 3s);
        check(silent(out), "a MOVE_None move after that (a player who stood still) gets its ack: nothing is owed");
    }

    // ---- Pre-hold Walking cannot prove that a short lock's correction was taken -------------------------------
    {
        WalkHold hold;
        check(corrects(hear(hold, {move_at(10, kWalking)}, true, t0), 10, true, kNone), "short lock sends its hold");
        // These are admitted, higher-sequence packets, but the moves were made before the hold reached the client.
        // They get ACKs, not a forced Falling correction, and cannot pay a release that has not started.
        for (const auto delay : {500ms, 501ms, 1000ms, 11000ms}) {
            check(silent(hear(hold, {move_at(11, kWalking), move_at(12, kWalking)}, false, t0 + delay))
                      && hold.owes_release() && !hold.releasing(),
                  "pre-hold Walking ACKs retain debt without starting the release timeout");
        }
        // No packets while disconnected/idle must neither send anything nor consume that debt.
        check(silent(hear(hold, {}, false, t0 + 20s)) && hold.owes_release() && !hold.releasing(), "idle debt survives without a reset");
        const auto began = t0 + 21s;
        auto out = hear(hold, {move_at(13, kWalking), move_at(14, kNone), move_at(15, kNone)}, false, began);
        check(out.corrections.size() == 1 && corrects(out, 14, true, kFalling) && hold.owes_release() && hold.releasing(),
              "Walking then delayed None in one packet releases the actual held move, reliably once");
        check(silent(hear(hold, {move_at(16, kNone)}, false, began + PlayerTeleport::kRetry - 1ms)), "no retry before its boundary");
        check(corrects(hear(hold, {move_at(17, kNone)}, false, began + PlayerTeleport::kRetry), 17, false, kFalling), "retry at its boundary");
        check(silent(hear(hold, {move_at(18, kWalking)}, false, began + PlayerTeleport::kRetry + 1ms)) && !hold.owes_release(),
              "Walking after release still pays the debt without a forced correction");
    }

    // ---- A second lock before the delayed held move, or no current position ---------------------------------
    {
        WalkHold hold;
        hear(hold, {move_at(1, kWalking)}, true, t0);
        check(silent(hear(hold, {move_at(2, kWalking)}, false, t0 + 500ms)) && hold.owes_release(), "early Walking retains debt");
        check(corrects(hear(hold, {move_at(3, kWalking)}, true, t0 + 600ms), 3, true, kNone) && hold.owes_release(),
              "another lock still sends None, never an early release");
        check(silent(hold.answer({move_at(4, kNone)}, false, std::nullopt, false, true, "Tester", t0 + 700ms))
                  && hold.owes_release() && !hold.releasing(), "missing current position cannot send or consume release");
        check(corrects(hear(hold, {move_at(5, kNone)}, false, t0 + 800ms), 5, true, kFalling), "available position permits the delayed release");
    }

    // ---- A packet of several moves ---------------------------------------------------------------------------
    {
        WalkHold hold;
        auto out = hear(hold, {move_at(10, kWalking), move_at(11, kWalking), move_at(12, kNone)}, true, t0);
        check(out.corrections.size() == 3 && corrects(out, 10, true, kNone) && corrects(out, 11, true, kNone) && corrects(out, 12, true, kNone),
              "every move of a packet under the lock is corrected");
        // Let go in one packet: the first MOVE_None move is let fall, the rest of the packet is acknowledged.
        out = hear(hold, {move_at(20, kNone), move_at(21, kNone), move_at(22, kNone)}, false, t0 + 2s);
        check(out.corrections.size() == 1 && corrects(out, 20, true, kFalling), "the first move of a packet after the lock is let fall; the others are acknowledged");
    }

    // ---- A lock that saw no move owes nothing ---------------------------------------------------------------
    {
        WalkHold hold;
        check(silent(hear(hold, {}, true, t0)) && !hold.owes_release(), "a lock under which the client sent no move corrected nothing, so it owes nothing");
        check(silent(hear(hold, {move_at(1, kNone)}, false, t0 + 1s)), "and an unlocked MOVE_None move is acknowledged");
        // And a lock with no spot to hold the character at corrected nothing either.
        check(silent(hold.answer({move_at(2, kWalking)}, true, std::nullopt, false, true, "Tester", t0 + 2s)) && !hold.owes_release(),
              "a lock with nowhere to hold the character corrects nothing and owes nothing");
    }

    // ---- A second lock while a release is under way ----------------------------------------------------------
    {
        WalkHold hold;
        hear(hold, {move_at(1, kWalking)}, true, t0);
        auto out = hear(hold, {move_at(2, kNone)}, false, t0 + 2s);
        check(corrects(out, 2, true, kFalling) && hold.releasing(), "let fall");
        // Stunned again before the client reported anything else: the client was let fall, and is held again. The release under way is
        // dropped, and the debt is a new one.
        out = hear(hold, {move_at(3, kWalking)}, true, t0 + 2s + 300ms);
        check(corrects(out, 3, true, kNone) && !hold.releasing() && hold.owes_release(), "a second lock gets MOVE_None again and drops the release under way");
        out = hear(hold, {move_at(4, kNone)}, false, t0 + 5s);
        check(corrects(out, 4, true, kFalling) && hold.releasing(), "and its end gets a fresh reliable MOVE_Falling, not the unreliable retry of the first");
    }

    // ---- A teleport, or a dead player, is not let fall by the hold -----------------------------------------------
    //
    // A teleport lets the pawn fall by itself (its own Release), and a dead player is not let fall at all (docs/moving-a-player.md:289-293).
    // The debt stays; a release under way holds a spot the player has left and is dropped, to be made again from where the player is.
    {
        const CharacterPosition arrived{-1269229.2, -449566.2, 6021.3};
        for (const bool dead : {false, true}) {
            WalkHold hold;
            hear(hold, {move_at(1, kWalking)}, true, t0);
            // Let fall once, the client still frozen...
            check(corrects(hear(hold, {move_at(2, kNone)}, false, t0 + 2s), 2, true, kFalling) && hold.releasing(), "let fall");
            // ...then the teleport (or the death): nothing is sent, and the release under way is gone.
            auto out = hear(hold, {move_at(3, kNone, arrived)}, false, t0 + 4s, /*teleporting=*/!dead, /*alive=*/!dead, arrived);
            check(silent(out) && hold.owes_release() && !hold.releasing(), "while teleported (or dead) an owed release sends nothing and stays owed");
            out = hear(hold, {move_at(4, kNone, arrived)}, false, t0 + 6s, !dead, !dead, arrived);
            check(silent(out) && hold.owes_release(), "however long it lasts");
            // Over: Walking alone cannot prove the previous hold was taken, even after a teleport or death.
            WalkHold walking = hold;
            out = hear(walking, {move_at(5, kWalking, arrived)}, false, t0 + 8s, false, true, arrived);
            check(silent(out) && walking.owes_release() && !walking.releasing(), "afterwards Walking is acknowledged without forgetting an unsent release");
            check(corrects(hear(walking, {move_at(6, kNone, arrived)}, false, t0 + 9s, false, true, arrived), 6, true, kFalling, arrived),
                  "delayed None after the wait still gets its reliable release at the new position");
            // ...and one that is still frozen is let fall, at the spot the player is at now, not the one it was held at.
            out = hear(hold, {move_at(6, kNone, arrived)}, false, t0 + 8s, false, true, arrived);
            check(out.corrections.size() == 1 && corrects(out, 6, true, kFalling, arrived) && hold.releasing(),
                  "afterwards a MOVE_None move is let fall with a reliable MOVE_Falling at the spot the player is at");
        }
    }

    // ---- #2055: a teleport in Guard or Displaced does not hold movement, so WalkHold must release immediately ----
    //
    // After an Emberspring respawn releases into MOVE_Falling and enters Stage::Guard, a CC or cast lock catching
    // the falling pawn in mid-air sends MOVE_None at the +3 m arrival spot. Once that lock ends, Stage::Guard will
    // never emit MOVE_Falling again — it waits 20 s (`kFallGuard`) for MOVE_Walking. Passing `holds_movement()`
    // instead of `cs.teleport.has_value()` lets WalkHold immediately release the pawn out of MOVE_None.
    {
        const CharacterPosition shrine_from{-1956980.8, 38076.7, 4557.9};
        const CharacterPosition shrine_air{-1962560.0, 35955.0, 4860.1};
        const auto never = PlayerTeleport::Clock::time_point{};
        PlayerTeleport respawn(shrine_from, shrine_air, std::nullopt, t0, /*respawn=*/true);
        check(respawn.holds_movement(), "Place owns movement");
        respawn.answer(shrine_from, kNone, false, never, t0);
        respawn.answer(shrine_air, kNone, true, never, t0 + 500ms);
        check(respawn.stage() == PlayerTeleport::Stage::Hold && respawn.holds_movement(), "Hold owns movement");
        respawn.client_ready_to_phase_in();
        respawn.answer(shrine_air, kNone, true, never, t0 + 600ms);
        check(respawn.stage() == PlayerTeleport::Stage::Release && respawn.holds_movement(), "Release owns movement");
        respawn.answer({shrine_air[0], shrine_air[1], shrine_air[2] - 1.0}, kFalling, true, never, t0 + 700ms);
        check(respawn.stage() == PlayerTeleport::Stage::Guard && !respawn.holds_movement(),
              "Guard has already released the pawn and does not hold movement");

        WalkHold hold;
        // Lock catches the pawn during Guard at +3 m and freezes it in MOVE_None.
        auto out = hear(hold, {move_at(10, kFalling, shrine_air)}, true, t0 + 800ms, respawn.holds_movement(), true, shrine_air);
        check(corrects(out, 10, true, kNone, shrine_air) && hold.owes_release(), "lock during Guard holds in MOVE_None");
        // Lock ends 1 s later while Guard is still active (well short of 20 s kFallGuard).
        respawn.answer(shrine_air, kNone, true, never, t0 + 1800ms);
        check(respawn.stage() == PlayerTeleport::Stage::Guard && !respawn.holds_movement(), "Guard stays active while frozen");
        out = hear(hold, {move_at(11, kNone, shrine_air)}, false, t0 + 1800ms, respawn.holds_movement(), true, shrine_air);
        check(corrects(out, 11, true, kFalling, shrine_air) && hold.releasing(),
              "WalkHold releases immediately during Guard instead of deadlocking for kFallGuard");
        out = hear(hold, {move_at(12, kFalling, {shrine_air[0], shrine_air[1], shrine_air[2] - 50.0})},
                   false, t0 + 1900ms, respawn.holds_movement(), true, shrine_air);
        check(silent(out) && !hold.owes_release() && !hold.releasing(), "falling move pays WalkHold release");

        auto launch = PlayerTeleport::launched(shrine_air, {1000.0, 0.0, 500.0}, 0.0, 1500ms, t0);
        check(!launch.holds_movement(), "Displaced does not hold MOVE_None either");
    }

    // ---- A release the client never takes is given up --------------------------------------------------------
    {
        WalkHold hold;
        hear(hold, {move_at(1, kWalking)}, true, t0);
        const auto began = t0 + 2s;
        check(corrects(hear(hold, {move_at(2, kNone)}, false, began), 2, true, kFalling), "let fall");
        for (auto at = began + PlayerTeleport::kRetry; at < began + PlayerTeleport::kGiveUp; at += PlayerTeleport::kRetry)
            check(corrects(hear(hold, {move_at(3, kNone)}, false, at), 3, false, kFalling), "and each second the client stays frozen it is let fall again, unreliably");
        check(hold.releasing(), "still under way just short of the limit");
        auto out = hear(hold, {move_at(4, kNone)}, false, began + PlayerTeleport::kGiveUp);
        check(silent(out) && !hold.owes_release() && !hold.releasing(), "at kGiveUp nothing more is sent and nothing is owed");
        check(silent(hear(hold, {move_at(5, kNone)}, false, began + PlayerTeleport::kGiveUp + 1s)), "and a later MOVE_None move is acknowledged");
    }

    // ---- A fall out of the world is not the hold's to mend ------------------------------------------------------------
    {
        WalkHold hold;
        hear(hold, {move_at(1, kWalking)}, true, t0);
        // More than `kFallTolerance` below the held spot, in the first move after the lock: the teleport's guard would place the pawn
        // again (a correction into MOVE_None). Before release starts, this is still potentially pre-hold movement: ACK only, debt retained.
        const CharacterPosition fallen{kHeld[0], kHeld[1], kHeld[2] - PlayerTeleport::kFallTolerance - 100.0};
        const auto out = hear(hold, {move_at(2, kFalling, fallen)}, false, t0 + 2s);
        check(silent(out) && hold.owes_release() && !hold.releasing(), "a first Falling move far under the held spot gets its ack without discarding unsent release");
        check(corrects(hear(hold, {move_at(3, kNone)}, false, t0 + 3s), 3, true, kFalling), "the delayed held move starts the release");
        check(silent(hear(hold, {move_at(4, kFalling, fallen)}, false, t0 + 4s)) && !hold.owes_release(),
              "after release a fall ends the debt without placing the pawn again");
    }

    // ---- GameServer's call sites ---------------------------------------------------------------------------------
    // R1: the receive path asks the hold once, for the packet's moves, after it has judged the lock and before it holds the walk.
    constexpr std::string_view kAsk = "cs.walk_hold.answer(";
    constexpr std::string_view kLock = "const bool hold_walks";
    constexpr std::string_view kHeldWalk = "if (!hold_walks && !judged) {";   // the walk is held by the lock, or by a move the movement judge corrects
    pin(occurrences(receive, kAsk) == 1, "R1: the receive path asks the hold once", std::string(kAsk));
    pin(occurrences(receive, kLock) == 1 && occurrences(receive, kHeldWalk) == 1,
        "R1: the lock is judged once and the walk is held once", std::string(kLock) + " / " + std::string(kHeldWalk));
    pin(receive.find(kLock) < receive.find(kAsk) && receive.find(kAsk) < receive.find(kHeldWalk),
        "R1: the hold is asked after the lock is judged and before the walk is held");
    // R2: and is given the character's own moves, the lock, where the server believes the player is, and whether a teleport actively
    // holds movement (`Place`/`Hold`/`Release`, via `holds_movement()` — NOT `Stage::Guard` or `Stage::Displaced`, which have already
    // released the pawn and would otherwise deadlock a post-respawn CC lock for `kFallGuard`, #2055) -- whether the player is alive,
    // and who it is, as EmberspringService::answer_teleport_moves works them out.
    pin(has(receive, "const bool teleport_holding_before = cs.teleport && cs.teleport->holds_movement();") &&
            has(receive, "const bool teleport_holding = teleport_holding_before || (cs.teleport && cs.teleport->holds_movement());"),
        "R2: teleport_holding is gated on holds_movement() before and after answer_teleport_moves");
    const auto call = squash(between(receive, kAsk, ");", "R2: the hold's call"));
    pin(has(call, "position_moves, hold_walks, cs.position_current, teleport_holding"),
        "R2: the hold is given the moves, the lock, the position and whether a teleport holds movement", call);
    pin(has(call, "!(held_now && held_now->dead)") && has(call, "held_now ? held_now->name : key"),
        "R2: and whether the player is alive and its name, as the teleport service works them out", call);
    // R3: a move is answered by a teleport's correction first, then the hold's, and only then by its ack; one lambda decides what a
    // correction places.
    const auto by_teleport = loop.find("teleport.corrections.find(");
    const auto by_walk = loop.find("walk.corrections.find(");
    const auto by_ack = loop.find("send_client_ack_good_move(");
    pin(occurrences(loop, "teleport.corrections.find(") == 1 && occurrences(loop, "walk.corrections.find(") == 1 &&
            occurrences(loop, "send_client_ack_good_move(") == 1,
        "R3: the loop looks up each answer once");
    pin(by_teleport < by_walk && by_walk < by_ack, "R3: a teleport's correction for a move wins over the hold's, which wins over the ack");
    pin(occurrences(loop, "placed = true;") == 1, "R3: one place decides what a correction places, for the teleport's and the hold's alike");

    // W1: a pawn opened again forgets what the last one owed.
    const auto world_entry = without_comments(read_source(root / "src/net/game_server/game_server_world_entry.cpp"));
    pin(occurrences(world_entry, "cs.player_death.reset()") == 1 && occurrences(world_entry, "cs.mount_cosmetics_told.reset();") == 1,
        "W1: the reset of a pawn opened again stands between one `cs.player_death.reset()` and one `cs.mount_cosmetics_told.reset();`");
    pin(has(between(world_entry, "cs.player_death.reset()", "cs.mount_cosmetics_told.reset();", "W1: the new pawn's reset"), "cs.walk_hold = {};"),
        "W1: a pawn opened again forgets the release the last one was owed");

    std::cout << "A lock's walk hold ends with the release a teleport ends with, and the receive path asks it for every move\n";
}
