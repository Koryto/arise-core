#pragma once
// Which pending hit a branch report or a held-release report may resolve
// (net/game_server/game_server.h `rebase_hits_on_branch`, `release_held_hits`;
// game_server_combat.inl).
//
// A `ClientState::PendingHit` queued past its cast's resume point waits with
// `awaits_branch` set for the client's own report of that same use -- its
// `ServerRequestBranchVerification`, or the hold letting go -- because the
// montage skips from its loop straight to the section the marker is in, and
// only the client says when that happened. Both reports used to look the
// hit up by `ability_id` alone, against `ClientState::last_trigger_ability`:
// a single slot the next accepted trigger overwrites regardless of whether
// the use it named ever reported back.
//
// A press of another ability while the first is still waiting on its own
// report -- accepted by design, `abilities::admit` queues rather than
// refuses -- takes that slot. The first use's hit is then never resolved by
// either report: its own branch or release now names an instance nothing in
// `last_trigger_*` still points at. Left `awaits_branch`, it waits instead
// for whatever *later* use of the very same ability comes along, which frees
// it too -- still matching only on `ability_id` -- and lands that stale
// cast's damage at that later use's own charge and timing, on whatever it
// now aims at (docs/open-defects.md, "A hit waiting on its own branch was
// freed by the next use of the same ability instead").
#include "net/connection/client_state.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace aoc::net {

/// A step this soon after a cast began still belongs to the walk that ended
/// before it: a move packet sent just before the trigger can arrive just
/// after it. The same 300 ms a meal and a harvest allow
/// (world/gathering/harvest_interrupt.h, `kHarvestMoveGrace`).
inline constexpr std::chrono::milliseconds kCastMoveGrace{300};

/// The landings a step took back: a cast whose montage branches out on a
/// move (`cancels(ability_id)`, its `CancelOnMove` conditional branch) ends
/// on the client the moment the caster moves, and the client sends nothing
/// for it -- no branch report, no release. Left queued, the cast's landing
/// came anyway: a Summon walked out of still summoned its pet seven seconds
/// in (Keith, Summoner pass round 50; 19:01:02 Summon Spirit Guardian, the
/// client's `LocalHandleBranch` 2.5 s in, the pet swapped at 19:01:09).
///
/// A landing goes when the caster moved (`last_moved_at`) after the grace
/// above and before its own nominal moment (`planned` seconds after the
/// trigger) -- before the montage reached it. One a projectile carries and
/// not waiting on a branch is left: its `planned` counts the flight, so it
/// may already be in the air. Returns what was taken out, for the log.
template <typename Cancels>
std::vector<ClientState::PendingHit> take_moved_out_casts(std::vector<ClientState::PendingHit>& pending,
                                                          std::chrono::steady_clock::time_point last_moved_at,
                                                          Cancels&& cancels) {
    std::vector<ClientState::PendingHit> taken;
    if (last_moved_at.time_since_epoch().count() == 0) return taken;
    const auto cut = [&](const ClientState::PendingHit& hit) {
        // Placed again by a branch or a release, or a recursion's: `due` is
        // not `planned` after the trigger any more.
        if (hit.branched || hit.from_release || hit.looped || hit.depth > 0) return false;
        if (hit.projectile && !hit.awaits_branch) return false;
        if (!cancels(hit.ability_id)) return false;
        const auto planned = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(hit.planned));
        const auto began = hit.due - planned;
        return last_moved_at > began + kCastMoveGrace && last_moved_at < began + planned;
    };
    for (const auto& hit : pending)
        if (cut(hit)) taken.push_back(hit);
    pending.erase(std::remove_if(pending.begin(), pending.end(), cut), pending.end());
    return taken;
}

/// A hit still `awaits_branch` when a new trigger is about to take the
/// `last_trigger_*` slot is stranded by the use this trigger replaces:
/// nothing arriving over the wire will ever again name its instance, so no
/// branch report or held-release report would free it. Clearing
/// `awaits_branch` here lets it stand instead on the nominal timing
/// `queue_hit` already gave it when it was first queued.
///
/// Called just before `GameServer::handle_ability_trigger` writes the new
/// trigger into `last_trigger_*`.
inline void release_stranded_awaiting_hits(std::vector<ClientState::PendingHit>& pending,
                                           int32_t new_trigger_instance) {
    for (auto& hit : pending)
        if (hit.awaits_branch && hit.instance != new_trigger_instance) hit.awaits_branch = false;
}

/// Whether a still-`awaits_branch` hit's own instance is the last-triggered
/// use's: what `rebase_hits_on_branch` and `release_held_hits` ask, on top of
/// matching `ability_id`, before they take a hit as theirs to move or charge.
///
/// `cs.last_trigger_instance` goes to 0 when `expire_active_ability` ends a
/// non-held cast's replicated entry before that use's own branch or release
/// ever arrives -- a cast whose `anim_end` lands under `kBranchGrace` (500ms)
/// after its cast bar fills, `game_server_abilities.inl`'s `expire_active_ability`
/// and `release_cast`. That function clears the instance but deliberately
/// leaves `last_trigger_ability` alone, and nothing ever again reports that
/// use's own instance. Matching on the instance alone from that point on
/// would then reject every one of that same use's still-`awaits_branch`
/// hits, exactly the ones this filter exists to protect -- Cleric_Judgment
/// and Cleric_Condemn strand every enemy hit this way at any montage rate at
/// or above 0.67 (three-way review, 2026-09-25). `release_stranded_awaiting_hits`
/// above already guarantees that a hit still `awaits_branch` for this
/// ability at this point belongs to the last-triggered use -- any other
/// use's hit was cleared of `awaits_branch` when a later trigger took the
/// slot -- so an instance of 0 here is read as "the last use", not as no
/// match at all.
inline bool hit_is_last_trigger_use(int32_t hit_instance, int32_t last_trigger_instance) {
    return last_trigger_instance == 0 || hit_instance == last_trigger_instance;
}

/// A cast a progress modifier completed or moved (Divine Infusion,
/// `GameServer::modify_running_cast`; abilities/cast_progress.h) on a montage
/// whose hits are not rebased by its branch: every landing of that use still to come at or after
/// the cast's end -- `cast_end`, montage seconds -- moves `by` on the wall
/// clock, none of them into the past of `now`. A non-projectile montage that
/// branches is moved by its jump instead (`rebase_hits_on_branch`), so moves
/// nothing here (`branch_rebases_hits`). That rebase skips montages with
/// projectile fires: those landings must move with the cast even when its
/// montage branches. What lands inside the cast stays where it was.
inline int shift_cast_hits(std::vector<ClientState::PendingHit>& pending, uint64_t ability,
                           int32_t last_trigger_instance, float cast_end,
                           std::chrono::steady_clock::duration by, std::chrono::steady_clock::time_point now,
                           bool branch_rebases_hits) {
    if (branch_rebases_hits) return 0;
    int moved = 0;
    for (auto& hit : pending) {
        if (hit.ability_id != ability || !hit_is_last_trigger_use(hit.instance, last_trigger_instance)
            || hit.montage < cast_end || hit.due <= now)
            continue;
        hit.due = std::max(hit.due + by, now);
        ++moved;
    }
    return moved;
}

/// What the montage a use left would still have landed past `left_at` (its own montage seconds), taken back: the
/// server sent the client to another montage from there (`GameServer::take_branch`, abilities/anim_branch_catalog.h),
/// so none of it plays. The Whirlwind's spin leaves at its cast end, 2.3305, and its hit at 2.5423 is one. Only this
/// use's own -- the instance as well as the ability, as `rebase_hits_on_branch` asks -- and the sweeps queued for it.
/// Returns how many were taken back.
inline size_t drop_hits_past_branch(ClientState& cs, uint64_t ability_id, float left_at) {
    const auto before = cs.pending_hits.size() + cs.pending_sweeps.size();
    std::erase_if(cs.pending_hits, [&](const ClientState::PendingHit& hit) {
        return hit.ability_id == ability_id && hit_is_last_trigger_use(hit.instance, cs.last_trigger_instance) &&
               hit.montage > left_at + 1e-4f;
    });
    std::erase_if(cs.pending_sweeps, [&](const ClientState::PendingSweep& tick) {
        return tick.ability_id == ability_id && tick.montage > left_at + 1e-4f;
    });
    return before - (cs.pending_hits.size() + cs.pending_sweeps.size());
}

}  // namespace aoc::net
