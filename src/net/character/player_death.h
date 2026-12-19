#pragma once
// A player's death and the way back, as far as one connection is concerned
// (docs/open-defects.md, "A player dies and gets up where they fell";
// docs/abilities.md, "A player's death").
//
// The character knows whether it is dead (`world::Character::dead`). What
// this keeps is the other half: what the client has been *shown*. The two
// must not drift apart in either direction -- a client showing a corpse
// while the server regenerates it is a player stuck on the floor at full
// health, and a server that clears its flag without telling the client is
// one standing at zero -- so one reconciler per connection owns the wire
// side, and it asks only two questions of the character: dead or not, and
// since when.
//
// Nothing here sends anything. `GameServer::settle_player_death` asks
// `plan` for one pass, carries its actions out in the order given, and
// reports each step that went out with `done`. The order is the part the
// captures settle, so it is decided here where a test can hold it.
//
// Where the player gets up is not decided here: at the Emberspring the
// respawn window chose, or the one the server picks for the window's argless
// `Respawn` and for the timer (net/character/player_respawn.h); in place only
// when there is none to go to, and for resurrection.
#include <chrono>
#include <cstdint>
#include <vector>

namespace aoc::net {

/// Retail's own respawn timer: `APlayerCharacter::AutoRespawnTime` (+0x26F0),
/// 360.0f, stored by the character's constructor (game client RVA 0x6BEE450,
/// `mov dword [r15+26F0h], 43B40000h`; no blueprint overrides it). Its only
/// reader, `SendClientRespawnChoices_Implementation` (RVA 0x6C41E20), hands it
/// to the HUD with the choices, and the window counts it down. When it runs
/// out the window's `HandleForceRespawn` (RVA 0x665D040) calls the argless
/// `Respawn()` if nothing is selected, `SendServerRespawnChoice(id)`
/// otherwise. So a dead player lies where it fell for up to six minutes and
/// then gets up at a respawn point -- never in place. The value is the
/// client's; the server sends no timeout of its own.
inline constexpr double kRetailAutoRespawnSeconds = 360.0;

/// How long after the client's own timer the server stops waiting for it.
/// The client's count starts when the choices reach it, a round trip after
/// the death; the server's from `died_at`. The grace keeps the client's
/// `Respawn` first whenever it can send one.
inline constexpr double kAutoRespawnGraceSeconds = 5.0;

/// The way back that nothing on the client can hold up.
///
/// Every other one depends on an RPC reaching the server -- the chat
/// `!revive`, the window's choice, the client's timer. A death this server
/// cannot undo on its own is a character that has to be fixed in the
/// database, so the server's timer is always on and counts from the
/// character's own `died_at`, not from anything a reconnect could replace.
/// It is the client's timer plus a grace, and it does what the client's
/// would have done: the argless `Respawn` -- the server's pick of a respawn
/// point (`PlayerRespawn::announced`), in place only when there is none
/// (`GameServer::settle_player_death`). `--player-revive-seconds` sets it.
inline constexpr double kDefaultPlayerReviveSeconds = kRetailAutoRespawnSeconds + kAutoRespawnGraceSeconds;

bool revive_due(bool dead, std::chrono::steady_clock::time_point died_at,
                std::chrono::steady_clock::time_point now, double after_seconds);

/// One thing `GameServer::settle_player_death` does, in the order `plan`
/// lists them. A send that fails ends the pass there, and the next pass
/// asks again from the start.
enum class DeathAction {
    Revive,          // the timer has run out: the server's Respawn (a respawn point; in place if none)
    PutMountAway,    // a rider's mount, before anything of the death goes out
    SendLocation,    // `ClientSetLastDeathLocation` (pawn 112), an idempotent setter
    SendDead,        // `bIsDead` 1; the death is shown once this has gone out
    ResetForDeath,   // `EStatResetBehavior` at `Death`
    ResetForRevive,  // `EStatResetBehavior` at `Revive`: every pool full
    ReplicateStats,  // the refilled pools; nothing further unless they went out
    SendAlive,       // `bIsDead` 0; the revive is shown once this has gone out
};

class PlayerDeathReconciler {
public:
    using Clock = std::chrono::steady_clock;
    enum class Step { None, Die, Revive };

    /// How long a death waits before it is shown: one combat tick.
    ///
    /// The killing blow's confirmation leaves in the frame the blow lands.
    /// A mob's death once went out in that same frame and every killing
    /// number was swallowed with it, which is why `flush_deaths` holds a
    /// mob's death to the next tick (docs/abilities.md). A player's is held
    /// the same way, by the clock rather than by a queue, because the roads
    /// to zero are several and run on different threads.
    static constexpr auto kSettle = std::chrono::milliseconds(16);

    /// What the client is owed now.
    Step next(bool dead, Clock::time_point died_at, Clock::time_point now) const;
    /// What was sent. A step that could not be sent is not reported, and is
    /// asked for again on the next pass.
    void done(Step step) {
        if (step == Step::Die) shown_dead_ = true;
        else if (step == Step::Revive) shown_dead_ = false;
    }
    bool shown_dead() const { return shown_dead_; }

    /// One pass, decided. The timer first, whether or not the client has a
    /// pawn to be told on, because it must not depend on anything else here
    /// being able to run; what the client is told then assumes the revive
    /// happened, and the server checks that it did. The timer's revive takes
    /// its reset with it, pawn or no pawn: the reset is the character's and
    /// not the client's, and left to the wire steps it was lost whenever they
    /// could not run as the timer fired. A connection whose ClientRestart
    /// chain failed after login is never ready, and a death that keeps
    /// failing to send is never shown; either way no wire step asks for the
    /// revive. (A relog is not such a case: it builds a fresh, living
    /// character, which is owed nothing.) `timer_held` skips the timer for
    /// this pass: the player chose an Emberspring and the revive is coming
    /// with the move there (net/character/player_respawn.h), which the timer
    /// must not beat to it -- for a few seconds at most, after which the
    /// respawn no longer holds it.
    ///
    ///  * The death: 112, *then* `bIsDead` 1. All three retail deaths put
    ///    112 first -- guard 328 (the 216-bit block at `ch=14 R seq=593`
    ///    before the unreliable bunch carrying `14 02 00`), PvP 308 before
    ///    310/311, tank 2067 before 2071 -- so the client's `OnRep_IsDead`
    ///    finds `LastDeathLocation` already set. Only the flag decides
    ///    whether the death was shown: a 112 sent again on a retry is the
    ///    same setter with the same point.
    ///  * A rider's death (`mounted`: the connection has a mount out) puts
    ///    the mount away before the 112. Left seated, the corpse rode on --
    ///    the controller still drove the mount for the thirty seconds down
    ///    -- and was revived in the saddle wherever the mount had got to
    ///    (live 2026-09-23, docs/open-defects.md). The dismount puts the
    ///    rider down where the mount was, and that is the point the 112
    ///    then names. It ends the ride, so a pass that retries a flag which
    ///    did not go out is planned on foot. What retail does with a dead
    ///    rider's mount has not been looked up.
    ///  * The revive: the refill, the stats, *then* `bIsDead` 0 -- a mob's
    ///    respawn order, and the tank capture's respawn chain (3080-3111)
    ///    carries both in one reliable bunch. A flag cleared over pools
    ///    that did not go out is a client standing at zero.
    struct Pass {
        Step step = Step::None;
        std::vector<DeathAction> actions;
    };
    Pass plan(bool dead, Clock::time_point died_at, Clock::time_point now,
              bool ready, double revive_after_seconds, bool mounted = false, bool timer_held = false) const;

    /// Whether a request refused because the character is dead is the first
    /// of this death, which is the one worth an info line. The client offers
    /// a held ability every 30 ms, so a client that is never shown the death
    /// would otherwise log a thousand refusals before the timer stands it up.
    bool first_refusal(Clock::time_point died_at);

    /// The pawn and its components were opened again. A client that opens
    /// them believes `bIsDead` is false -- its default -- so a death still
    /// standing has to be sent again rather than assumed to be on screen.
    void reset() { shown_dead_ = false; }

private:
    bool shown_dead_ = false;
    Clock::time_point refused_for_{};
};

}
