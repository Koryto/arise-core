#pragma once
// A player being moved somewhere else, as far as one connection is concerned
// (docs/moving-a-player.md).
//
// The server cannot put a player anywhere by saying so. The client moves its
// own character, and what the server can do is *correct* one of the moves the
// character sends (protocol/emit/move_response_codec.h): name the move by its
// timestamp and say where the character really is. So a teleport is not one
// message but a short conversation with the client's movement, and this is
// the half of it that decides, for every move the character sends while one
// is under way, whether to acknowledge the move or answer it with a
// correction, and whether the position it reports is where the player is.
// Nothing here sends anything: `EmberspringService::answer_teleport_moves`
// (net/emberspring_service.h) asks `answer` for each move and carries the
// answer out.
//
// It runs the way retail's respawn runs (Revive Home 251-1585, Unstuck
// 3372-3706, tank 2883-4553; docs/moving-a-player.md has the captures):
//
//   Place    the next move is answered with the reliable correction (76)
//            that puts the character at the destination in MOVE_None --
//            frozen, no gravity. Moves that still report the old place were
//            sent before the client took it and are acknowledged; a move
//            still reporting it a second later is corrected again, unreliably
//            (35), the way retail follows its 76 with a 35. A dead player or
//            a respawn placement is never taken before that first correction
//            has gone out: 54 of the 64 shipped arrival points sit off the
//            0.01 cm grid the client reports positions on
//            (protocol/wire/packed_character_move.h:78,80), so a `to_` that
//            already lies within a grid step of `from_` -- the body already
//            at, or rounded onto, where it is going -- would otherwise read
//            as instant arrival, before the client has been told to move at
//            all. Once a correction is out, only a MOVE_None report of the
//            new place is taken as arrival, exactly (a stale Walking move
//            that merely passed the midpoint is not: it may not have taken
//            the correction yet). A report of the new place in any other
//            mode is a client that took the placing and has been stood up
//            since: it is placed again at once (below).
//   Hold     the client has taken it. Its world is still streaming in around
//            the new place -- after Revive Home 251 the client asked for
//            level after level for eight seconds -- and a character let fall
//            before the ground under it has loaded falls through it. So a
//            living player stays frozen until the client has gone quiet about
//            level visibility, with a minimum and a maximum hold. A player
//            who dies while held, or a respawn placement not yet stood up,
//            waits here too, instead of ending the teleport: nothing shows a
//            client leaving MOVE_None by itself while dead -- the tank
//            stayed alive and frozen in MOVE_None for 11.6 s after its own
//            revive, until retail's own correction into MOVE_Falling at
//            4546 (docs/moving-a-player.md). The hold and quiet clock
//            restart from the revive, not from when the death began. A
//            client out of MOVE_None while held goes back to Place (below).
//   Release  a correction into MOVE_Falling at the same place, reliable
//            first again: what retail sent the tank at 4546, alive and held
//            in MOVE_None for 11.6 s since its revive, and the respawned
//            player at Revive Home 1569. It lands on whatever is under it.
//   Guard    the client, let fall, reports a movement mode other than
//            MOVE_None -- for EVERY teleport -- and the pawn is watched until
//            it stands. A hold cannot know how long a client takes to load the
//            ground under it (the live round of 2026-10-03: a `!goto` 3.5 km
//            away, the client loaded 773 packages for 11 s with no level
//            request to wait for, and its first move after the release was
//            500 cm under the held spot, still falling), so a move reporting
//            the pawn more than a tolerance below the held z is a fall through
//            ground that is not there yet: the pawn is placed at the held spot
//            again (a reliable correction into MOVE_None, `fell`), held
//            briefly (`kRehold`, no level request to wait for) and let fall
//            again. The tolerance of a teleport that is no login's is 500
//            METRES (`kFallTolerance`): the guard is a net for a character
//            that has fallen out of the world, not for a drop. A shrine's
//            arrival point, which lies 253 to 327 cm over its ground, and any
//            ordinary fall of a few metres or a few tens of metres after a
//            teleport are never touched by it; a place with no ground under it
//            puts the pawn back `kGuardReplacings` times and no more. A login's
//            is 300 cm (`kLoginFallTolerance`): it restores a place the
//            character stood on, and what is built under it is a town's floor
//            -- or, for a first load, a start of its starting area, every one
//            of which lies less than 1.5 m over its floor.
//            It ends when a Walking move says the pawn stands, when a move
//            comes `kFallGuard` after the first move that followed the last
//            release, or `kGuardTotal` after the first move that followed the
//            first release (`kLoginFallGuard` and `kLoginGuardTotal` for a
//            login) -- and, for a teleport that is no login's, when the pawn
//            has been placed `kGuardReplacings` times and falls again: the
//            destination has no ground the client loads, and a pawn put back
//            up at every fall would never come down. A login's fall is always
//            ground not loaded, so only the total ends it
//            (docs/node-layout-wire.md, "Login hold"; docs/moving-a-player.md,
//            "The fall guard").
//   Done     the pawn, let fall, stands or its guard has run out; or a stage
//            the client has not finished in `kGiveUp` was given up.
//
// A dead player is placed and held, not let fall, until it is revived: the
// release then follows the same quiet-or-longest-hold rule as any living
// player's, and the correction into MOVE_Falling is this server's.
//
// **Stood up before it is let fall.** A revive frees the client by itself.
// Its local resurrection calls the movement component's
// SetDefaultMovementMode (protocol notes, protocol-ref),
// and AoC's keeps MOVE_None only for a rider or a character whose
// CharacterInfo says bIsPhasedOut (client_routine.txt); anyone else gets
// Walking, which is MOVE_Falling at once with nothing underfoot. Retail
// phases a respawned player out no later than it revives it, and its clients
// stayed in MOVE_None until their own 77 (Unstuck 3425-3675). This server
// phased nobody out until #1743 (now EmberspringService::phase_out, switch
// respawn_phase_out; the 77 releases the hold, `client_ready_to_phase_in`),
// and with the switch off still does not: the 2026-09-27 respawn's first move after the placing
// and the revive was MOVE_Falling at the arrival point, and, acknowledged
// for the second a retry waits, the player fell 253 cm to the ground before
// the retry put it back up (docs/moving-a-player.md, "Stood up by its own
// revive"). So until it is let fall, a client that reports the new place out
// of MOVE_None is placed again at once: in Place its move is answered with
// the placing instead of an acknowledgement, and in Hold it goes back to
// Place. Placed after its revive, it stays placed -- that client took the
// retry and stood frozen for 4.4 s, keys pressed, until it was let fall.
#include "net/character/character_position.h"

#include <chrono>
#include <cstdint>
#include <optional>

namespace aoc::net {

/// What to do with one of the character's own moves.
struct TeleportAnswer {
    /// Answer the move with a correction rather than the good-move ack.
    bool correct = false;
    /// 76 rather than 35: the first correction of a stage is the reliable one.
    bool reliable = false;
    /// The movement mode the correction puts the character in.
    uint8_t movement_mode = 0;
    /// Whether the move's location is where the player is. A move sent
    /// before the client took the teleport is not: it reports the place the
    /// player has left, and the server already knows better.
    bool trusted = true;
    /// The correction places again a client that took the placing and has
    /// been stood up since, before it was let fall (the top of this file).
    bool stood_up = false;
    /// A released pawn reported a fall out of the world -- more than
    /// `kFallTolerance` (500 m; `kLoginFallTolerance` for a login) below the
    /// held spot -- and is placed there again (`Stage::Guard`).
    bool fell = false;
};

class PlayerTeleport {
public:
    using Clock = std::chrono::steady_clock;
    enum class Stage { Place, Hold, Release, Guard, Done, Abandoned, Displaced };

    /// `EMovementMode`, as the correction carries it.
    static constexpr uint8_t kMoveNone = 0;
    static constexpr uint8_t kMoveFalling = 3;
    static constexpr uint8_t kMoveFlying = 5;

    /// How long a correction is given to arrive before the next move is
    /// corrected again. The client sends several moves a second, and one
    /// sent before our correction reached it is acknowledged, not corrected:
    /// correcting every one would hold back the acks its saved moves wait on.
    static constexpr auto kRetry = std::chrono::milliseconds(1000);
    /// A living player is held at least this long, so the first levels the
    /// new place asks for are seen before the quiet is judged: after Revive
    /// Home 251 the first came 0.45 s after the teleport.
    static constexpr auto kMinimumHold = std::chrono::milliseconds(1000);
    /// ...and until the client has asked for no level for this long. The
    /// longest pause between two of its bursts of requests after Revive Home
    /// 251 was 1.86 s, in eight seconds of streaming.
    static constexpr auto kStreamingQuiet = std::chrono::milliseconds(2500);
    /// ...but never longer than this. Retail's respawns held their players
    /// 2.1 s (a 280 m hop), 9.3 s (17 km) and 12.4 s (10 km and a server).
    static constexpr auto kMaximumHold = std::chrono::seconds(15);
    // Login hold (docs/node-layout-wire.md, "Login hold"). Evidence, Kal
    // Torhum relog 2026-09-30 (UTC client log): the layout open was delivered
    // and acked well before the floor existed -- OnRep + "Beginning asset load"
    // 19:42:16.739, "Beginning node instantiation" 19:42:22.931, still
    // spawning 19:42:24.359; delivery to finished took 4.6 s on one login and
    // ~7.7 s on the next. A 5 s hold released mid-instantiation and the pawn
    // fell, so delivery is only the clock's start, not the signal.
    /// A login hold lasts at least this long after the node layouts near the
    /// player were delivered and acknowledged.
    static constexpr auto kLoginLayoutSettle = std::chrono::seconds(10);
    /// ...and never longer than this, measured from the client taking the placing.
    static constexpr auto kLoginHoldMax = std::chrono::seconds(25);
    // The fall guard (`Stage::Guard`), which every teleport has after its release (docs/moving-a-player.md, "The fall guard"). A login's numbers are for a town's floor, which the
    // layout actors build (the evidence is above), and a login keeps the ones its guard was written with; every other teleport's are for a pawn that has fallen out of the world.
    /// After a LOGIN hold releases, a move reporting the pawn this far below the held z (cm) is a fall through a floor not yet there: a login restores a
    /// place the character stood on, so what lies this far under it is not that floor. A first load is held at a start of its starting area instead,
    /// a PlayerStart's location: all 241 of design/starting-zones.json lie 71 to 142 cm over the walkable floor under them, which
    /// test_structure_collision_world keeps under this tolerance...
    static constexpr double kLoginFallTolerance = 300.0;
    /// ...and the pawn is watched this long from the first move that followed its last release,
    static constexpr auto kLoginFallGuard = std::chrono::seconds(8);
    /// and this long from the first move that followed its first release: eight placings of a floor that never comes are about 25 s. A login has no cap on them.
    static constexpr auto kLoginGuardTotal = std::chrono::seconds(30);
    /// For every other teleport the tolerance is 500 METRES: the guard is a net for a character that has fallen out of the world, and a drop of any ordinary size is not what it is for.
    /// It began as 500 cm, and the user, who saw its 5 m at a far teleport in the live round of 2026-10-03, said "there is no ground and keep teleporting would cause other issues" and
    /// then "no I mean 500 m": a place with no ground under it must not have the pawn put back over and over. What lies under a destination is not known (the client's moves do not tell a
    /// place with no ground from ground that has not loaded yet), so what a destination may be above is not either. A shrine's arrival point is three metres above the shrine
    /// (`EmberspringSet::kArrivalAboveCm`) and the ground under it lies 253 to 327 cm below -- the respawns came down onto it: 253.1 cm under our arrival point at the Aelan Divine Gate
    /// (this server's own respawn, seen in the MR #40 live check), 276.6 at Wildport and 326.7 at Kal Torhum (where retail's came down, from points of its own that were 286.5 and
    /// 278.5/297.9 cm over it); docs/moving-a-player.md, "Stood up by its own revive"; test_player_teleport computes them from the shrines' own data. A tolerance of 300, a login's, sends a
    /// respawn at Kal Torhum back up into the air at every landing, which is why the first guard's was 500 cm. At 500 m no shrine's landing is touched, nor is any ordinary fall of a few
    /// metres or a few tens of metres after a teleport, nor the live round's own 500.5 cm: the pawn is watched until it lands.
    static constexpr double kFallTolerance = 50000.0;
    /// A respawn always lands at a grounded Emberspring or corruption respawn (at most ~327 cm above ground),
    /// never in mid-air. Catch falls through unloaded terrain/water at 10 m instead of waiting 500 m.
    static constexpr double kRespawnFallTolerance = 1000.0;
    /// A pawn the guard has watched this long, from the first move that followed its last release, is believed again. A pawn let fall from rest takes sqrt(2 * 500 / 9.8) = 10.1 s to fall
    /// 500 m at 9.8 m/s^2, and the window has to outlast that fall with room for a client whose simulation runs slower than the clock while it loads: 20 s is the free fall and ten seconds
    /// more, which is what a stage of the conversation is given (`kGiveUp`). The other paces a fall of 500 m may have -- 6.4 s with the GravityScale of 2.5 that was read off a client, 14.5 s
    /// at the engine's default terminal velocity of 40 m/s, which is not read from this game -- are inside it (docs/moving-a-player.md, "The fall guard").
    static constexpr auto kFallGuard = std::chrono::seconds(20);
    /// A pawn placed again after a fall, a login's or any other's, is held this long (no layout condition, no level request to wait for) and let fall again.
    static constexpr auto kRehold = std::chrono::seconds(2);
    /// The guarding ends this long after the first move that followed the first release, whatever the pawn does (before that a Walking move not below the tolerance ends it). It is long
    /// enough for the cap below: four falls of a full window each and the three holds between them are 4 * 20 + 3 * 2.2 = 87 s, and 47 s at the free-fall pace of the tolerance, so that the
    /// cap, with its warning, and not the clock, ends a place with no ground at all.
    static constexpr auto kGuardTotal = std::chrono::seconds(90);
    /// A teleport that is no login's is placed again at most this many times after a fall: a place with no ground at all would otherwise have the pawn put back at every fall for the whole
    /// total. A fall of the tolerance takes 10.1 s, so three placings are about 47 s, four times the live round's 11 s of loading; the fall that follows the third is let go, with one warning
    /// in the log. So a `!tp` to a place with no ground falls 500 m, is put back, and does so three times before it is let fall for good. A login has no cap: only its total ends it.
    static constexpr int kGuardReplacings = 3;
    /// `EMovementMode` Walking, as a move reports it.
    static constexpr uint8_t kMoveWalking = 1;
    /// A stage the client has not finished by now is given up.
    static constexpr auto kGiveUp = std::chrono::seconds(10);
    /// A report this close to `to_` counts as arrived outright, once a
    /// correction is out, ahead of the midpoint test: the client rounds
    /// every reported position to a 0.01 cm grid
    /// (protocol/wire/packed_character_move.h:78,80), two orders of
    /// magnitude finer, so a report that lands on an off-grid arrival point
    /// is never bit-exact for it.
    static constexpr double kArrivalToleranceCm = 1.0;

    /// A login's hold (`ClientState::position_last_saved`, the place the
    /// server restored the pawn at, or for a new character's first load
    /// `position_login_start`, its start): the client sends moves during its loading
    /// screen, seconds before the town's floor (spawned NLR actors, not streamed
    /// levels) is instantiated, and a pawn let fall by them falls through it
    /// (docs/node-layout-wire.md, "Login hold"). Placed and held like a
    /// respawn placement -- from == to, so `respawn` keeps the guarded path,
    /// or the first move would read as arrived -- but released only after
    /// `kLoginLayoutSettle` since once `answer`'s `world_ready` is true.
    static PlayerTeleport login(const CharacterPosition& at, Clock::time_point now) {
        PlayerTeleport hold(at, at, std::nullopt, now, /*respawn=*/true);
        hold.login_ = true;
        return hold;
    }
    bool is_login() const { return login_; }

    /// The Release stage on its own, for a pawn that something else holds in MOVE_None where it stands -- a lock's walk hold
    /// (net/character/walk_hold.h): `at` is both the spot it is held at and the spot it is let fall at, and the stage runs as it
    /// does after a teleport's hold -- the first move that reports MOVE_None is answered with the reliable correction into
    /// MOVE_Falling, one `kRetry` on with the unreliable one, a move in any other mode hands the pawn to the guard, and `kGiveUp`
    /// ends it. A teleport reaches Release together with its first correction (`answer`, in Hold), so this is the one way into
    /// the stage with none sent yet.
    static PlayerTeleport let_fall(const CharacterPosition& at, Clock::time_point now);

    // Short combat endpoint correction. Never enters the streaming Hold or
    // MOVE_None; ordinary teleport/respawn behavior is unchanged.
    static PlayerTeleport displaced(const CharacterPosition& from, const CharacterPosition& to,
                                   double yaw_deg, Clock::time_point now);
    bool is_displacement() const { return stage_ == Stage::Displaced; }
    // A knockback launch (#742): one correction in place, into MOVE_Falling,
    // carrying `velocity` (cm/s), so the client flies the arc on its own
    // movement and brakes where it lands. The stage stays open `airborne`
    // long -- the flight and the slide after it -- so the move judge takes
    // each move of it as a new place (a launch outruns any walk), then ends.
    static PlayerTeleport launched(const CharacterPosition& at, const std::array<double, 3>& velocity,
                                   double yaw_deg, Clock::duration airborne, Clock::time_point now);
    /// The velocity the correction carries: a launch's, zero for anything else.
    const std::array<double, 3>& velocity() const { return velocity_; }

    /// `respawn` is true for the teleport a chosen Emberspring respawn moves
    /// the corpse with (net/emberspring_service.h, `take_respawn_choice`): treated
    /// as a dead player's placement in `Place` even if `may_release` should
    /// ever say otherwise by the time a move answers it (a game master's
    /// `!revive` racing the first correction).
    PlayerTeleport(const CharacterPosition& from, const CharacterPosition& to,
                   std::optional<double> yaw_deg, Clock::time_point now, bool respawn = false)
        : from_(from), to_(to), yaw_deg_(yaw_deg), stage_since_(now), respawn_(respawn) {}

    /// One move of the character's own, in the order they arrive. `mode` is
    /// the movement mode it reports; `may_release` is false for a dead
    /// player; `level_visibility_at` is when the client last had a level made
    /// visible. `world_ready` is whether the node layouts near the player
    /// have all been opened, delivered and acknowledged: a login hold waits
    /// for it (`kLoginLayoutSettle`), any other hold for it and the quiet
    /// together -- its layouts open only once the levels are quiet
    /// (NodeLayoutReplicators::world_load_settled) -- both up to its cap.
    /// `flying` is true while GM no-clip (`bGmNoClip`) is active: release into
    /// `kMoveFlying` (5) instead of `kMoveFalling` (3) so collisionless flight
    /// does not fall straight through loaded terrain, and finish the fall guard
    /// once flying resumes.
    TeleportAnswer answer(const CharacterPosition& reported, uint8_t mode, bool may_release,
                          Clock::time_point level_visibility_at, Clock::time_point now,
                          bool world_ready = true, bool flying = false);

    Stage stage() const { return stage_; }
    bool finished() const { return stage_ == Stage::Done || stage_ == Stage::Abandoned; }
    /// Whether this teleport currently owns a `MOVE_None` hold or is emitting the
    /// release out of it (`Place`, `Hold`, `Release`). Once in `Guard` or
    /// `Displaced`, the teleport has already released the pawn and will not emit
    /// another release correction on its own, so a concurrent `WalkHold` must
    /// release the pawn itself when its lock ends rather than waiting out `kFallGuard`.
    bool holds_movement() const {
        return stage_ == Stage::Place || stage_ == Stage::Hold || stage_ == Stage::Release;
    }
    /// Whether the client has sent `ServerClientIsReadyToPhaseIn` (pawn field 77).
    bool phase_in_ready() const { return phase_in_ready_; }
    /// Whether the client's world at the new place may still be loading: from the placing until the pawn, let fall, has stood there (or the teleport was given up). A displacement (a
    /// knockback, a launch) loads nothing. What the client drops onto its own ground is not sent before this ends (`world::crate_opens_for`).
    bool world_may_be_loading() const { return !finished() && stage_ != Stage::Displaced; }
    Clock::time_point stage_since() const { return stage_since_; }
    const CharacterPosition& from() const { return from_; }
    const CharacterPosition& to() const { return to_; }
    const std::optional<double>& yaw_deg() const { return yaw_deg_; }
    /// Corrections sent in the current stage.
    int stage_corrections() const { return stage_corrections_; }
    /// How many times the guard has placed the pawn at the held spot again after a fall.
    int fall_replacings() const { return replacings_; }
    /// The guard ended because the pawn fell `kFallTolerance` below the held spot once more after `kGuardReplacings` placings (a teleport that is no login's): the destination
    /// has no ground the client loads, and the pawn was let fall for good.
    bool guard_spent() const { return guard_spent_; }
    /// What the guard judges by: a login's tolerance, a respawn's grounded tolerance, or any other teleport's.
    double fall_tolerance() const { return login_ ? kLoginFallTolerance : respawn_ ? kRespawnFallTolerance : kFallTolerance; }

    static const char* name(Stage stage);

    /// The client sent ServerClientIsReadyToPhaseIn (pawn 77) for a phased-out respawn (features/players/wire/phase_out_codec.h):
    /// a living player held here is let fall at its next move, without waiting for the level quiet. Not for a login's hold.
    void client_ready_to_phase_in() { phase_in_ready_ = true; }

private:
    /// A report of the new place: closer to where it was sent than to where
    /// it came from. A move sent before the client took the teleport reports
    /// the old place, one sent after it the new -- the two are a teleport
    /// apart, and the midpoint tells them apart at any distance.
    bool reports_new_place(const CharacterPosition& reported) const;
    /// Arrived: a report of the new place. `guarded` is true for a dead
    /// player or a respawn placement: before the first correction has gone out
    /// (`stage_corrections_ == 0`) it is never taken as arrived, whatever
    /// `reported` says -- otherwise a `to_` that already lies within a grid
    /// step of `from_` (the body already at, or rounded onto, the
    /// destination) reads as instant arrival, before the client has been
    /// told to move at all.
    ///
    /// Once a correction is out, only a MOVE_None report counts: a stale
    /// Walking move sent before the client took the correction can still
    /// pass the midpoint test on its own, and Place always corrects into
    /// MOVE_None, so a move that has really taken it reports that mode. A
    /// report within `kArrivalToleranceCm` of `to_` then counts outright,
    /// ahead of the midpoint test, for the off-grid arrival points the
    /// client can never report exactly.
    bool arrived(const CharacterPosition& reported, uint8_t mode, bool guarded) const;
    static double distance_squared(const CharacterPosition& a, const CharacterPosition& b);
    void enter(Stage stage, Clock::time_point now);
    TeleportAnswer correct(uint8_t mode, Clock::time_point now, bool trusted);
    /// The placing again, for a client stood up before it was let fall: the
    /// move it reports is not where the player is.
    TeleportAnswer place_again(Clock::time_point now);

    CharacterPosition from_, to_;
    std::optional<double> yaw_deg_;
    std::array<double, 3> velocity_{};
    std::optional<Clock::duration> airborne_;
    Stage stage_ = Stage::Place;
    Clock::time_point stage_since_;
    Clock::time_point last_correction_{};
    int stage_corrections_ = 0;
    bool respawn_ = false;
    bool login_ = false;
    bool rehold_ = false;
    bool taken_ = false;
    bool phase_in_ready_ = false;
    /// First time `world_ready` was seen true without a break; unset otherwise.
    std::optional<Clock::time_point> ready_since_;
    /// The first move after the first release that was not in MOVE_None: where the guard's total runs from.
    std::optional<Clock::time_point> first_release_;
    int replacings_ = 0;
    bool guard_spent_ = false;
    std::chrono::seconds fall_window() const { return login_ ? kLoginFallGuard : kFallGuard; }
    std::chrono::seconds guard_total() const { return login_ ? kLoginGuardTotal : kGuardTotal; }
    TeleportAnswer guard(const CharacterPosition& reported, uint8_t mode, Clock::time_point now, bool flying = false);
};
}
