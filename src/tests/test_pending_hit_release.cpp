// Which pending hit a branch or a held-release report may resolve, with no
// server and no socket (net/connection/pending_hit_release.h).
//
// Pinned here: a hit still `awaits_branch` when a new trigger takes the
// `last_trigger_*` slot is freed from that wait -- it is stranded, because
// nothing arriving over the wire will ever again name the instance whose
// branch or release would have resolved it (docs/open-defects.md, "A hit
// waiting on its own branch was freed by the next use of the same ability
// instead"). A hit that already belongs to the trigger taking the slot, or
// one that is not waiting on a branch at all, is left alone.
//
// Also pinned: `hit_is_last_trigger_use`, the instance test
// `rebase_hits_on_branch` and `release_held_hits` both ask, reads a
// `last_trigger_instance` of 0 as the last use rather than as nobody's --
// `expire_active_ability` clears it well before either can run, for a cast
// whose montage ends quickly after its bar fills (three-way review,
// 2026-09-25).
//
// And `PendingHit::inherit_source`: a recursion names its parent's
// projectile as its source without being carried by it (bug #14).
#undef NDEBUG
#include "net/connection/pending_hit_release.h"
#include "features/combat/data/projectile_force_snapshot.h"

#include <cassert>
#include <chrono>
#include <iostream>
#include <memory>

using aoc::net::hit_is_last_trigger_use;
using aoc::net::release_stranded_awaiting_hits;

namespace {
ClientState::PendingHit hit(int32_t instance, bool awaits) {
    ClientState::PendingHit h;
    h.instance = instance;
    h.awaits_branch = awaits;
    return h;
}
}  // namespace

int main() {
    // An admitted self notify can run after another use takes last_trigger_*.
    // A launched wave keeps its parent use, and caches the force flag when
    // it launches, rather than copying the direct hit's uncached flag.
    {
        const auto now = std::chrono::steady_clock::now();
        ClientState::PendingHit first = hit(17, false);
        first.ability_id = 99;
        first.animation = 3;
        first.charge = 0.4f;
        first.montage = 0.8235f;
        first.planned = 0.9f;
        ClientState::PendingHit second = first;
        second.instance = 18;
        second.animation = 5;
        second.charge = 0.8f;
        second.planned = 1.4f;
        const auto flight = [&](const ClientState::PendingHit& parent, bool forced) {
            ClientState::PendingHit wave{};
            wave.ability_id = parent.ability_id;
            wave.projectile = 1;
            wave.planned = 0.25f;
            wave.due = now + std::chrono::milliseconds(250);
            wave.inherit_hit_launch(parent, forced);
            return wave;
        };
        const auto client = std::make_unique<ClientState>();
        auto& cs = *client;
        cs.last_trigger_instance = 900;
        cs.last_trigger_animation = 9;
        cs.pvp_force_flag = true;
        cs.pending_hits.push_back(flight(first, cs.pvp_force_flag));
        cs.pvp_force_flag = false;
        cs.pending_hits.push_back(flight(second, cs.pvp_force_flag));
        const auto& a = cs.pending_hits[0];
        const auto& b = cs.pending_hits[1];
        assert(a.instance == 17 && a.animation == 3 && a.charge == first.charge);
        assert(b.instance == 18 && b.animation == 5 && b.charge == second.charge);
        assert(a.montage == first.montage && b.montage == second.montage);
        assert(a.planned == first.planned + 0.25f && b.planned == second.planned + 0.25f);
        assert(a.projectile_flight_seconds == 0.25 && b.projectile_flight_seconds == 0.25);
        assert(a.pvp_force == true && b.pvp_force == false);
        assert(!first.pvp_force && !second.pvp_force);
        aoc::combat::capture_projectile_force(cs.pending_hits[0].pvp_force,
            a.projectile_flight_seconds, a.due, now + std::chrono::milliseconds(1), false);
        aoc::combat::capture_projectile_force(cs.pending_hits[1].pvp_force,
            b.projectile_flight_seconds, b.due, now + std::chrono::milliseconds(1), true);
        assert(a.pvp_force == true && b.pvp_force == false);
        // A subsequent branch from another use takes neither wave back.
        assert(aoc::net::drop_hits_past_branch(cs, first.ability_id, 0) == 0);
        // Already launched projectiles survive a later movement cancellation.
        assert(aoc::net::take_moved_out_casts(cs.pending_hits, now + std::chrono::milliseconds(1),
            [](uint64_t) { return true; }).empty());
        assert(cs.pending_hits.size() == 2);
    }

    // `PendingHit::inherit_source`, as `GameServer::walk_recursion` queues a
    // recursion: the Book's third bolt (projectile key 3) lands
    // `Weapon_Book_Hit_3`, which recurses into `Book_Projectile_Split_Hit_3`.
    // Retail confirms the split under `Weapon_Book_Projectile_3` (Ward.pcap,
    // bug #14), so `landing_source` must be asked key 3 for it, at any depth,
    // while nothing carries the split itself. A recursion off a landing no
    // projectile carries names none, and so its ability.
    {
        ClientState::PendingHit bolt = hit(7, false);
        bolt.projectile = 3;
        ClientState::PendingHit split = hit(7, false);
        split.inherit_source(bolt);
        assert(split.projectile == 0 && split.source_projectile_key() == 3);
        ClientState::PendingHit deeper = hit(7, false);
        deeper.inherit_source(split);
        assert(deeper.projectile == 0 && deeper.source_projectile_key() == 3);
        const ClientState::PendingHit swing = hit(7, false);
        ClientState::PendingHit off_swing = hit(7, false);
        off_swing.source_projectile = 5;   // whatever it held is replaced
        off_swing.inherit_source(swing);
        assert(off_swing.source_projectile_key() == 0);
    }

    // A Mage's Lightning Strike (instance 9) is queued past its resume
    // point and waits on its own branch. Before that branch arrives, a
    // Frostbolt (instance 10) is triggered and takes `last_trigger_*`. The
    // strike's hit is now stranded: its own branch would still find it (it
    // matches on instance too, `rebase_hits_on_branch`), but nothing will
    // ever send that branch again if the client never reports one for an
    // interrupted cast. Clearing `awaits_branch` here is what lets it stand
    // on its nominal timing instead of waiting forever.
    {
        std::vector<ClientState::PendingHit> pending{hit(9, true)};
        release_stranded_awaiting_hits(pending, 10);
        assert(!pending[0].awaits_branch);
        assert(pending[0].instance == 9);   // the instance itself is untouched
    }

    // A hit that already belongs to the trigger taking the slot -- the
    // ordinary case, the same use re-queuing more of its own landings --
    // is left waiting.
    {
        std::vector<ClientState::PendingHit> pending{hit(9, true)};
        release_stranded_awaiting_hits(pending, 9);
        assert(pending[0].awaits_branch);
    }

    // A hit that never awaited a branch is not touched either way.
    {
        std::vector<ClientState::PendingHit> pending{hit(9, false)};
        release_stranded_awaiting_hits(pending, 10);
        assert(!pending[0].awaits_branch);
    }

    // A mixed queue: only the stranded entries move.
    {
        std::vector<ClientState::PendingHit> pending{hit(9, true), hit(10, true), hit(9, false)};
        release_stranded_awaiting_hits(pending, 10);
        assert(!pending[0].awaits_branch);   // instance 9, stranded
        assert(pending[1].awaits_branch);    // instance 10, the new trigger's own
        assert(!pending[2].awaits_branch);   // never awaited a branch
    }

    // `hit_is_last_trigger_use`: the ordinary case, matching instances.
    assert(hit_is_last_trigger_use(9, 9));
    assert(!hit_is_last_trigger_use(9, 10));
    // A `last_trigger_instance` of 0 -- `expire_active_ability` zeroed it
    // after the montage ended, before this use's own branch or release
    // arrived -- reads as the last use for any hit's instance, not as no
    // match: `release_stranded_awaiting_hits` already guarantees a hit still
    // `awaits_branch` for this ability at this point is this use's own.
    assert(hit_is_last_trigger_use(9, 0));
    assert(hit_is_last_trigger_use(0, 0));

    // `take_moved_out_casts`: a Summon (CancelOnMove) walked out of 2.5 s
    // into its 6.91 s cast lands nothing (Keith, Summoner pass round 50).
    {
        using namespace std::chrono;
        const auto trigger = steady_clock::now();
        const auto summon = [&](uint64_t ability) {
            ClientState::PendingHit h;
            h.ability_id = ability;
            h.planned = 6.91;
            h.due = trigger + duration_cast<steady_clock::duration>(duration<double>(6.91));
            h.on_self = true;
            return h;
        };
        const auto cancels = [](uint64_t ability) { return ability == 1; };
        const auto at = [&](double seconds) {
            return trigger + duration_cast<steady_clock::duration>(duration<double>(seconds));
        };
        // Moved 2.5 s in: the summon goes, another ability's landing stays.
        {
            std::vector<ClientState::PendingHit> pending{summon(1), summon(2)};
            const auto taken = aoc::net::take_moved_out_casts(pending, at(2.5), cancels);
            assert(taken.size() == 1 && taken[0].ability_id == 1);
            assert(pending.size() == 1 && pending[0].ability_id == 2);
        }
        // The last step of the walk before the press (inside the 300 ms), no
        // move at all, or a move after the cast's own moment: it lands.
        for (const auto moved : {at(0.2), steady_clock::time_point{}, at(7.0)}) {
            std::vector<ClientState::PendingHit> pending{summon(1)};
            assert(aoc::net::take_moved_out_casts(pending, moved, cancels).empty() && pending.size() == 1);
        }
        // A projectile already loosed, a hit a branch placed again, a
        // recursion's: none of them is the cast's to take back.
        {
            auto shot = summon(1);
            shot.projectile = 1;
            auto branched = summon(1);
            branched.branched = true;
            auto deeper = summon(1);
            deeper.depth = 1;
            std::vector<ClientState::PendingHit> pending{shot, branched, deeper};
            assert(aoc::net::take_moved_out_casts(pending, at(2.5), cancels).empty() && pending.size() == 3);
        }
        // A projectile still waiting on its cast's branch has not left.
        {
            auto waiting = summon(1);
            waiting.projectile = 1;
            waiting.awaits_branch = true;
            std::vector<ClientState::PendingHit> pending{waiting};
            assert(aoc::net::take_moved_out_casts(pending, at(2.5), cancels).size() == 1 && pending.empty());
        }
    }

    // `shift_cast_hits`: a cast completed early on a montage with no branch
    // (Divine Infusion over `Cleric_Resurrect`, 7.99 s of cast and no
    // CastLoopComplete). What lands after the cast comes as much sooner as
    // the cast did; what lands inside it, another use's and another
    // ability's stay where they are.
    {
        using namespace std::chrono_literals;
        const auto now = std::chrono::steady_clock::time_point{} + 1h;
        const uint64_t resurrect = 0x5429e5d1a0000001ULL, other = 0x5429e5d1a0000002ULL;
        const auto at = [&](int32_t instance, uint64_t ability, float montage, std::chrono::milliseconds due) {
            auto h = hit(instance, false);
            h.ability_id = ability;
            h.montage = montage;
            h.due = now + due;
            return h;
        };
        std::vector<ClientState::PendingHit> pending{
            at(4, resurrect, 8.1f, 2500ms),    // after the cast: moves
            at(4, resurrect, 3.0f, 400ms),     // inside the cast: stays
            at(3, resurrect, 8.1f, 2500ms),    // an earlier use's: stays
            at(4, other, 8.1f, 2500ms),        // another ability's: stays
            at(4, resurrect, 8.5f, 1000ms),    // moved further than it is away: lands now
        };
        assert(aoc::net::shift_cast_hits(pending, resurrect, 4, 7.99f, -2000ms, now, false) == 2);
        assert(pending[0].due == now + 500ms);
        assert(pending[1].due == now + 400ms);
        assert(pending[2].due == now + 2500ms);
        assert(pending[3].due == now + 2500ms);
        assert(pending[4].due == now);
    }

    std::cout << "test_pending_hit_release: ok\n";
    return 0;
}
