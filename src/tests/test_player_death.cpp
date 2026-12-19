// A player's death and the way back, as one connection sees them
// (net/character/player_death.h, docs/abilities.md "A player's death").
//
// The reconciler decides what the client is owed; the timer decides when
// the server stands a player up on its own. Both are pure, so the rules the
// investigation set are held here rather than in a live session:
//
//   * nothing goes out in the tick of the killing blow;
//   * one death and one revive, never two of either;
//   * a pawn opened again is told of a death still standing;
//   * a relog, which is a fresh and living character, is told nothing;
//   * a dead player is always stood up by the timer, whatever else fails,
//     even with no pawn to tell, and the revive's reset goes with it;
//   * the death goes out as 112 then `bIsDead` 1, the order of all three
//     retail deaths, and the revive as the refilled stats then `bIsDead` 0;
//   * a rider's death puts the mount away before any of it, once;
//   * a refusal is logged once per death, not once per offered ability;
//   * the skill tree's passives stand through a death, and what the skills
//     change while the player is down goes on or comes off at the revive
//     (net/character/granted_passives.h).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/character/granted_passives.h"
#include "net/character/player_death.h"
#include "world/character.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <vector>

using aoc::net::PlayerDeathReconciler;
using aoc::net::DeathAction;
using Step = PlayerDeathReconciler::Step;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

int main() {
    const auto t0 = Clock::now();

    // Nothing to show for somebody alive.
    {
        PlayerDeathReconciler shown;
        assert(shown.next(false, {}, t0) == Step::None && !shown.shown_dead());
    }
    // The death waits one combat tick, then goes out once.
    {
        PlayerDeathReconciler shown;
        assert(shown.next(true, t0, t0) == Step::None);                  // the killing blow's own tick
        assert(shown.next(true, t0, t0 + 15ms) == Step::None);
        assert(shown.next(true, t0, t0 + PlayerDeathReconciler::kSettle) == Step::Die);
        // A send that failed is not reported, and is asked for again.
        assert(shown.next(true, t0, t0 + 200ms) == Step::Die);
        shown.done(Step::Die);
        assert(shown.shown_dead());
        assert(shown.next(true, t0, t0 + 400ms) == Step::None);          // exactly one death
        // Revived: one revive, then nothing.
        assert(shown.next(false, {}, t0 + 30s) == Step::Revive);
        shown.done(Step::Revive);
        assert(!shown.shown_dead() && shown.next(false, {}, t0 + 31s) == Step::None);
        // `None` changes nothing.
        shown.done(Step::None);
        assert(!shown.shown_dead());
    }
    // A pawn opened again believes it is alive: the death is sent again
    // rather than assumed to be on screen.
    {
        PlayerDeathReconciler shown;
        shown.done(shown.next(true, t0, t0 + 1s));
        assert(shown.shown_dead());
        shown.reset();
        assert(shown.next(true, t0, t0 + 2s) == Step::Die);
        // And a pawn reopened after the revive is owed nothing at all.
        shown.reset();
        assert(shown.next(false, {}, t0 + 3s) == Step::None);
    }
    // A revive before the death was ever shown owes the client no revive:
    // it was never told, and the refilled stats go out with the ordinary
    // replication.
    {
        PlayerDeathReconciler shown;
        assert(shown.next(true, t0, t0 + 5ms) == Step::None);
        assert(shown.next(false, {}, t0 + 10ms) == Step::None);
    }

    // The timer: always on, counted from the character's own death.
    assert(!aoc::net::revive_due(false, t0, t0 + 1h, 30));
    assert(!aoc::net::revive_due(true, t0, t0 + 29s, 30));
    assert(aoc::net::revive_due(true, t0, t0 + 30s, 30));
    assert(aoc::net::revive_due(true, t0, t0 + 5s, 5));
    // A setting that would mean "never" or "at once" falls back to the
    // default: the timer cannot be switched off by mistake.
    for (const double nonsense : {0.0, -5.0, std::numeric_limits<double>::quiet_NaN(),
                                  std::numeric_limits<double>::infinity()}) {
        assert(!aoc::net::revive_due(true, t0, t0 + 364s, nonsense));
        assert(aoc::net::revive_due(true, t0, t0 + 365s, nonsense));
    }
    // Retail's AutoRespawnTime (APlayerCharacter +0x26F0, 360.0f from the
    // constructor): the dead lie six minutes before the client's own timer
    // sends Respawn, and the server's waits that long plus a grace, so the
    // client's is first whenever it can be. No longer the old 30 s revive.
    assert(aoc::net::kRetailAutoRespawnSeconds == 360.0);
    assert(aoc::net::kDefaultPlayerReviveSeconds > aoc::net::kRetailAutoRespawnSeconds);
    assert(aoc::net::kDefaultPlayerReviveSeconds == 365.0);
    assert(!aoc::net::revive_due(true, t0, t0 + 360s, aoc::net::kDefaultPlayerReviveSeconds));
    assert(!aoc::net::revive_due(true, t0, t0 + 30s, aoc::net::kDefaultPlayerReviveSeconds));

    // One pass, planned: what `GameServer::settle_player_death` carries out,
    // in the order it carries it out.
    {
        using Actions = std::vector<DeathAction>;
        PlayerDeathReconciler shown;
        // Alive, and nothing shown: nothing to do.
        assert(shown.plan(false, {}, t0, true, 30).actions.empty());
        // The killing blow's own tick: nothing yet.
        auto pass = shown.plan(true, t0, t0, true, 30);
        assert(pass.step == Step::None && pass.actions.empty());
        // A tick later, the death: 112 first, as guard 328, PvP 308/310 and
        // tank 2067/2071 all have it, then the flag, then the reset.
        pass = shown.plan(true, t0, t0 + 16ms, true, 30);
        assert(pass.step == Step::Die);
        assert((pass.actions == Actions{DeathAction::SendLocation, DeathAction::SendDead,
                                        DeathAction::ResetForDeath}));
        // No pawn to tell yet: nothing is sent and nothing is shown.
        pass = shown.plan(true, t0, t0 + 16ms, false, 30);
        assert(pass.step == Step::None && pass.actions.empty());
        shown.done(Step::Die);
        assert(shown.plan(true, t0, t0 + 1s, true, 30).actions.empty());
        // The timer: revive, and in the same pass the refill, the stats,
        // *then* the flag -- the flag last, so it never comes off a client
        // still holding Health 0.
        pass = shown.plan(true, t0, t0 + 30s, true, 30);
        assert(pass.step == Step::Revive);
        assert((pass.actions == Actions{DeathAction::Revive, DeathAction::ResetForRevive,
                                        DeathAction::ReplicateStats, DeathAction::SendAlive}));
        // Revived some other way (a request, `!revive`, the inbox): the same
        // order without the timer's own revive.
        pass = shown.plan(false, {}, t0 + 5s, true, 30);
        assert((pass.actions == Actions{DeathAction::ResetForRevive, DeathAction::ReplicateStats,
                                        DeathAction::SendAlive}));
    }
    // The map marker belongs to each death, before the dead flag; never to a revive.
    // This exercises the reconciler, not GameServer's coordinates or the client's map UI.
    {
        PlayerDeathReconciler shown;
        for (const auto died : {t0, t0 + 60s}) {
            const auto death = shown.plan(true, died, died + 20ms, true, 30);
            assert(death.step == Step::Die && death.actions.front() == DeathAction::SendLocation);
            assert(std::count(death.actions.begin(), death.actions.end(), DeathAction::SendLocation) == 1);
            // An uncommitted send is retried with the marker still preceding SendDead.
            assert(shown.plan(true, died, died + 40ms, true, 30).actions == death.actions);
            shown.done(death.step);
            assert(shown.plan(true, died, died + 1s, true, 30).actions.empty());
            const auto revive = shown.plan(false, {}, died + 2s, true, 30);
            assert(revive.step == Step::Revive);
            assert(std::count(revive.actions.begin(), revive.actions.end(), DeathAction::SendLocation) == 0);
            shown.done(revive.step);
        }
    }
    // A rider's death: the mount is put away before anything of the death
    // goes out, so the corpse is not left seated on a mount the controller
    // still drives, and the 112 names where the dismount put the rider down
    // (docs/open-defects.md, "Dying on a mount leaves the rider on it").
    {
        using Actions = std::vector<DeathAction>;
        const bool mounted = true;
        PlayerDeathReconciler shown;
        // Not in the killing blow's own tick, and not to a client with no
        // pawn to tell: the mount goes with the death, not before it.
        assert(shown.plan(true, t0, t0, true, 30, mounted).actions.empty());
        assert(shown.plan(true, t0, t0 + 16ms, false, 30, mounted).actions.empty());
        const auto pass = shown.plan(true, t0, t0 + 16ms, true, 30, mounted);
        assert(pass.step == Step::Die);
        assert((pass.actions == Actions{DeathAction::PutMountAway, DeathAction::SendLocation,
                                        DeathAction::SendDead, DeathAction::ResetForDeath}));
        // Only the death: once it is shown nothing more is owed, and the
        // revive puts nothing away.
        shown.done(Step::Die);
        assert(shown.plan(true, t0, t0 + 1s, true, 30, mounted).actions.empty());
        assert((shown.plan(true, t0, t0 + 30s, true, 30, mounted).actions ==
                Actions{DeathAction::Revive, DeathAction::ResetForRevive, DeathAction::ReplicateStats,
                        DeathAction::SendAlive}));
    }
    // And as the keepalive runs it, with the flag failing to go out once.
    // Carrying out the put-away ends the ride (`put_mount_away` clears
    // `ClientState::active_mount`), so the retry is planned on foot: the
    // mount goes once, and first.
    {
        aoc::world::Character rider({"bard", "world", "Legatum", "Bard", 17747, 1}, 90, 90, 100);
        PlayerDeathReconciler shown;
        bool mounted = true, flag_fails_once = true;
        std::vector<std::pair<std::chrono::milliseconds, DeathAction>> sent;
        rider.damage(1000);
        const auto died = rider.died_at();
        for (auto tick = 0ms; tick <= 1s; tick += 200ms) {
            const auto pass = shown.plan(rider.dead(), rider.died_at(), died + tick, true, 30, mounted);
            for (const auto action : pass.actions) {
                if (action == DeathAction::PutMountAway) mounted = false;
                if (action == DeathAction::SendDead && flag_fails_once) { flag_fails_once = false; break; }
                sent.push_back({tick, action});
                if (action == DeathAction::SendDead) shown.done(Step::Die);
            }
        }
        using Timed = std::vector<std::pair<std::chrono::milliseconds, DeathAction>>;
        assert((sent == Timed{{200ms, DeathAction::PutMountAway}, {200ms, DeathAction::SendLocation},
                              {400ms, DeathAction::SendLocation}, {400ms, DeathAction::SendDead},
                              {400ms, DeathAction::ResetForDeath}}));
    }
    // The timer stands a player up with no pawn to tell -- the one case
    // nothing else can reach -- and resets the resources with it, because
    // the reset is the character's; the revive is shown once there is a pawn.
    {
        using Actions = std::vector<DeathAction>;
        PlayerDeathReconciler shown;
        shown.done(Step::Die);
        auto pass = shown.plan(true, t0, t0 + 31s, false, 30);
        assert(pass.step == Step::None && (pass.actions == Actions{DeathAction::Revive, DeathAction::ResetForRevive}));
        pass = shown.plan(false, {}, t0 + 32s, true, 30);
        assert(pass.step == Step::Revive && pass.actions.back() == DeathAction::SendAlive);
        // And a pawn reopened in the meantime owes the client no revive at
        // all -- which is why the reset cannot wait for one.
        shown.reset();
        assert(shown.plan(false, {}, t0 + 32s, true, 30).actions.empty());
        // A pawn that is ready but was never shown the death -- it opened
        // again a moment before the timer ran out -- is owed no revive
        // either, and the reset goes with the revive all the same.
        pass = shown.plan(true, t0, t0 + 30s, true, 30);
        assert(pass.step == Step::None && (pass.actions == Actions{DeathAction::Revive, DeathAction::ResetForRevive}));
    }

    // The whole loop against a real character, as the keepalive runs it:
    // the plan carried out step by step, with no RPC anywhere, which is the
    // case the timer is for. A send can fail, and a failed one ends the pass.
    //
    // With the skill tree's passives aboard, reaped as the combat tick reaps
    // a corpse and synced as the heartbeat syncs them (`settle_passives`):
    // Momentum stands from before the death, and Courageous is bought five
    // seconds into it. Momentum used to come off with the first reap and
    // never go back on, and Courageous was recorded without being granted.
    {
        aoc::world::Character bard({"bard", "world", "Legatum", "Bard", 17747, 1}, 90, 90, 100);
        constexpr uint64_t kMomentum = 0x5429e4d12c9d0652ULL;     // Fighter_Passive_Momentum
        constexpr uint64_t kCourageous = 0x5429e464feb60000ULL;   // Tank_Passive_Courageous
        // What `EffectEngine::grant` does to a character, and what it
        // answers: whether the passive stands afterwards.
        const auto grant = [&](uint64_t record) {
            aoc::world::StatusEffect passive;
            passive.name = record == kMomentum ? "Fighter_Passive_Momentum" : "Tank_Passive_Courageous";
            passive.record = record;
            passive.instigator = "bard";
            passive.granted = true;
            bard.hold_status(passive);
            const auto& on = bard.status().effects;
            return std::any_of(on.begin(), on.end(), [&](const auto& held) { return held.record == record; });
        };
        const auto no_revoke = [](uint64_t) { assert(false); };
        auto standing = aoc::net::settle_passives(bard.dead(), {kMomentum}, {}, grant, no_revoke);
        assert((standing == std::set<uint64_t>{kMomentum}));
        PlayerDeathReconciler shown;
        std::vector<std::pair<std::chrono::milliseconds, DeathAction>> sent;
        bard.damage(1000);
        assert(bard.dead());
        const auto died = bard.died_at();
        // The stats fail to go out once, on the first revive pass: the flag
        // must wait for them.
        bool stats_fail_once = true;
        for (auto tick = 0ms; tick <= 40s; tick += 200ms) {
            const auto now = died + tick;
            for (const auto& gone : bard.reap_status(now)) assert(!gone.granted);
            const auto pass = shown.plan(bard.dead(), bard.died_at(), now, true, 30);
            for (const auto action : pass.actions) {
                if (action == DeathAction::Revive) { assert(bard.revive()); continue; }
                if (action == DeathAction::ReplicateStats) {
                    // What goes out is the refill.
                    const auto pools = bard.snapshot();
                    assert(pools.health.current == pools.health.maximum);
                    if (stats_fail_once) { stats_fail_once = false; break; }
                }
                sent.push_back({tick, action});
                if (action == DeathAction::SendDead) shown.done(Step::Die);
                if (action == DeathAction::SendAlive) shown.done(Step::Revive);
            }
            std::set<uint64_t> wanted{kMomentum};
            if (tick >= 5s) wanted.insert(kCourageous);
            standing = aoc::net::settle_passives(bard.dead(), wanted, standing, grant, no_revoke);
            // Nothing is granted to a corpse, and nothing is claimed for it.
            if (bard.dead()) assert((standing == std::set<uint64_t>{kMomentum}));
        }
        // The first keepalive after the blow is past the settle time: the
        // death goes out on it, 112 before the flag; the revive at thirty
        // seconds stops at the stats that did not go out, and the flag
        // follows them on the next pass -- never before, and never twice.
        using Timed = std::vector<std::pair<std::chrono::milliseconds, DeathAction>>;
        assert((sent == Timed{{200ms, DeathAction::SendLocation}, {200ms, DeathAction::SendDead},
                              {200ms, DeathAction::ResetForDeath},
                              {30s, DeathAction::ResetForRevive},
                              {30200ms, DeathAction::ResetForRevive}, {30200ms, DeathAction::ReplicateStats},
                              {30200ms, DeathAction::SendAlive}}));
        const auto up = bard.snapshot();
        assert(!up.dead && up.health.current == up.health.maximum && up.mana.current == up.mana.maximum);
        // Up with both: Momentum never came off, and Courageous went on in
        // the heartbeat that stood the bard up, once there was one to take it.
        assert((standing == std::set<uint64_t>{kMomentum, kCourageous}));
        assert(up.status_effects.size() == 2);
    }
    // The record is what went on, not what was asked for
    // (net/character/granted_passives.h): a grant that does not go through
    // is not claimed, and is asked for again on the next pass. A corpse is
    // asked for nothing either way, and the difference moves at the revive.
    {
        constexpr uint64_t kMomentum = 0x5429e4d12c9d0652ULL, kCourageous = 0x5429e464feb60000ULL;
        using Effects = std::set<uint64_t>;
        std::vector<uint64_t> asked, revoked;
        bool refused = true;
        const auto grant = [&](uint64_t effect) { asked.push_back(effect); return !refused; };
        const auto revoke = [&](uint64_t effect) { revoked.push_back(effect); };
        auto standing = aoc::net::settle_passives(false, {kMomentum}, {}, grant, revoke);
        assert(standing.empty() && asked.size() == 1);
        refused = false;
        standing = aoc::net::settle_passives(false, {kMomentum}, standing, grant, revoke);
        assert((standing == Effects{kMomentum}) && asked.size() == 2);
        standing = aoc::net::settle_passives(false, {kMomentum}, standing, grant, revoke);
        assert(asked.size() == 2 && revoked.empty());                      // nothing to move
        // Down: Momentum given up and Courageous bought, and neither moves.
        standing = aoc::net::settle_passives(true, {kCourageous}, standing, grant, revoke);
        assert((standing == Effects{kMomentum}) && asked.size() == 2 && revoked.empty());
        // Up again: both move on the first pass.
        standing = aoc::net::settle_passives(false, {kCourageous}, standing, grant, revoke);
        assert((standing == Effects{kCourageous}) && asked.back() == kCourageous);
        assert((revoked == std::vector<uint64_t>{kMomentum}));
    }
    // When the heartbeat may move them at all: a client once it has its
    // skills and its replication, a test bot (which never gets either)
    // always -- its picks stood nowhere before (Rapier A/B round 3 (bot)).
    {
        assert(!aoc::net::passives_can_move(false, false, false));
        assert(!aoc::net::passives_can_move(false, true, false));
        assert(!aoc::net::passives_can_move(false, false, true));
        assert(aoc::net::passives_can_move(false, true, true));
        assert(aoc::net::passives_can_move(true, false, false));
    }
    // The same loop with nothing ready to be told as the timer runs out: the
    // death is shown, then from 29 s to 31 s the reconciler is reset and not
    // ready. In the server that is a connection whose ClientRestart chain
    // failed after login, or a death that keeps failing to send -- not a
    // relog, which builds a fresh, living character. The revive's reset used
    // to go nowhere: the pass that revived had no wire step to take it. It
    // goes with the revive now, once.
    {
        aoc::world::Character bard({"bard", "world", "Legatum", "Bard", 17747, 1}, 90, 90, 100);
        PlayerDeathReconciler shown;
        std::vector<std::pair<std::chrono::milliseconds, DeathAction>> carried;
        bard.damage(1000);
        const auto died = bard.died_at();
        for (auto tick = 0ms; tick <= 40s; tick += 200ms) {
            if (tick == 29s || tick == 31s) shown.reset();          // the handshake, then the pawn
            const bool ready = tick < 29s || tick >= 31s;
            const auto pass = shown.plan(bard.dead(), bard.died_at(), died + tick, ready, 30);
            for (const auto action : pass.actions) {
                if (action == DeathAction::Revive) assert(bard.revive());
                carried.push_back({tick, action});
                if (action == DeathAction::SendDead) shown.done(Step::Die);
                if (action == DeathAction::SendAlive) shown.done(Step::Revive);
            }
        }
        using Timed = std::vector<std::pair<std::chrono::milliseconds, DeathAction>>;
        assert((carried == Timed{{200ms, DeathAction::SendLocation}, {200ms, DeathAction::SendDead},
                                 {200ms, DeathAction::ResetForDeath},
                                 {30s, DeathAction::Revive}, {30s, DeathAction::ResetForRevive}}));
        assert(!bard.dead() && !shown.shown_dead());
    }
    // A refusal is worth one info line per death, however often the client
    // offers the ability that is refused.
    {
        PlayerDeathReconciler shown;
        assert(shown.first_refusal(t0));
        for (int offer = 0; offer < 1000; ++offer) assert(!shown.first_refusal(t0));
        assert(shown.first_refusal(t0 + 40s));                             // the next death
        assert(!shown.first_refusal(t0 + 40s));
    }
    // A relog: a new connection with a fresh, living character is owed nothing.
    {
        aoc::world::Character fresh({"bard", "world", "Legatum", "Bard", 17747, 1}, 90, 90, 100);
        PlayerDeathReconciler shown;
        assert(shown.next(fresh.dead(), fresh.died_at(), t0 + 1h) == Step::None);
    }

    std::cout << "Player death reconciler, auto-revive timer and passives through a death passed\n";
}
