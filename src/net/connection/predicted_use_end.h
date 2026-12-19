#pragma once
// When the use the client predicted is owed its `ClientEndAbility`, and which
// id that call names (game_server.h `end_lapsed_hold`, `end_capped_hold` and
// the trigger handler; game_server_abilities.inl `expire_active_ability`).
//
// The client numbers its own uses, and the number is what `ClientEndAbility`
// has to name: `EndAbility_Client_Implementation` looks the use up by it and
// says "Failed to find ability instance" when nothing matches (AOC.log). The
// count starts at 0 for every character that enters the world, so the first
// use a character makes is instance 0 -- which is also the wire default and
// the value `ClientState::last_trigger_instance` is set back to once a use
// has been ended. Every end used to test the id itself (`&&
// last_trigger_instance`, `send_client_end_ability`'s "a no-op for 0"), so
// that first use could never be ended at all.
//
// Live, 2026-10-01 (aoc_server-20261001-173914, capture-20261001-173914):
// KEMWAYSE's first use after entering the world was `Fighter_Whirlwind`,
// instance 0. The client sent that one trigger and nothing else on its
// ability component for 11.75 s -- reliable ch19 sequence 269 to 270, no
// repeat, no `ServerNotifyHeldAbilityCancelled`, no `ServerEndAbility`, no
// branch report -- so the end could only come from the server. At 04.688 the
// capped hold ended, the server deleted its own item for the use ("Ability
// instance 1 ended", the item id, which is the server's count) and sent no
// `ClientEndAbility`, because the instance was 0. `ABLT_Whirlwind_Notify_
// Montage` links `Exit8` to itself (its CompositeSections, read from the
// client's containers), so the character spun in that section until the
// player dodged out of it. The same session's Whirlwind at instance 14 was
// ended (`ClientEndAbility(14)` at 50.627) -- but 3.33 s after its trigger
// while the use had started 473 ms late behind a sword swing, so the end
// came before the spin's own.
//
// So whether an end is owed is kept beside the id (`last_trigger_live`), and
// a capped hold's end is measured from where its use really began.
#include "net/connection/client_state.h"

#include <chrono>
#include <cstdint>
#include <optional>

namespace aoc::net {

/// A trigger admitted as a use: it takes the `last_trigger_*` slot, and the
/// use is owed its end whatever its id -- 0 included. Its cast starts with
/// nothing done to it (`ClientState::cast_disruptive_hits`): a disruption is
/// the use's own, and the next use's item carries none. The client has not
/// ended it yet (`ClientState::last_trigger_client_ended`).
inline void take_trigger(ClientState& cs, uint64_t ability_id, int32_t client_instance_id) {
    cs.last_trigger_ability = ability_id;
    cs.last_trigger_instance = client_instance_id;
    cs.last_trigger_live = true;
    cs.last_trigger_client_ended = false;
    cs.cast_disruptive_hits = 0;
    cs.cast_disruption_seconds = 0.0f;
}

/// Whether a trigger is a second copy of the use already on record: the same ability under the same
/// `ClientInstanceId`, the use still live and not ended by the client. The client numbers each press once,
/// so a copy is a resent bunch or a duplicated packet, never a second press. Admitting it would pay,
/// spend a charge and queue its landings a second time -- or, refused, `end_refused_trigger` would end the
/// instance of the cast that is running (#664, Smite). It is dropped without a word to the client.
/// Never for a held ability (its repeats are the hold, `renews_hold`) nor a press the server made.
inline bool resent_activation(const ClientState& cs, uint64_t ability_id, int32_t client_instance_id,
                              bool held, bool made_by_server) {
    if (held || made_by_server) return false;
    if (cs.last_trigger_live && !cs.last_trigger_client_ended
        && cs.last_trigger_ability == ability_id && cs.last_trigger_instance == client_instance_id)
        return true;
    return cs.emote_use && cs.emote_use->ability == ability_id
        && cs.emote_use->instance == client_instance_id;
}

/// ServerEndAbility names the server item, not the client's trigger id
/// (client type layout; live Mage_Meteor item 5,
/// aoc_server-20260927-220547, 22:09:39.888). An out-of-band use such as
/// Divine Infusion owns no active item and cannot end the cast it modifies.
/// A call with no encoded argument retains the existing last-use behavior.
std::optional<uint64_t> ability_named_by_end(const ClientState& cs, std::optional<int32_t> named);

/// Whether `ServerEndAbility` targeting `ending` should be ignored because `ending` is the
/// character's active Bard Melody (`cs.music_ability`) and its ability record marks
/// `may_esc_cancel = false`. CL439850's Esc/Cancel handler (`protocol-ref`) tests whether *any*
/// active ability has `bMayEscCancel` (`protocol-ref`) and then emits `ServerEndAbility` for every
/// active item in the list, including a running Melody (#2020). Legitimate Melody stops go through
/// `play_music` (`Bard_Music_Off`), Melody switching, death, or CC (`finish_music_use`).
bool ignores_end_for_music(const ClientState& cs, uint64_t ending, bool may_esc_cancel);

/// The client's own `ServerEndAbility` for `ending`, taken as the end of the use
/// on record: only when `ending` is `last_trigger_ability`. The named server
/// item can belong to an earlier use (`ability_named_by_end`), and its end says
/// nothing of the cast that is on record now. The key is the ability id:
/// `active_ability_items` holds one item per ability, so a recast of the same
/// ability replaces its item and an end naming the old one never resolves.
/// Marks `last_trigger_client_ended` and releases the swing parked behind the
/// cast; returns whether it did.
inline bool client_ended_use_on_record(ClientState& cs, uint64_t ending) {
    if (ending != cs.last_trigger_ability) return false;
    cs.last_trigger_client_ended = true;
    cs.parked_trigger.cast_ended();
    return true;
}

/// The end the use on record is owed, taken: its own `ClientInstanceId`
/// once, and nothing after that or when no use is on record. The slot keeps
/// `last_trigger_ability`; the instance goes back to 0, as before, for the
/// readers that take 0 as "the last use" (`hit_is_last_trigger_use`).
inline std::optional<int32_t> take_use_end(ClientState& cs) {
    if (!cs.last_trigger_live) return std::nullopt;
    const auto instance = cs.last_trigger_instance;
    cs.last_trigger_live = false;
    cs.last_trigger_instance = 0;
    return instance;
}

/// The end a hold's end is owed: the use's own id, but only while the
/// hold's own press is still the last trigger on record
/// (`abilities::held_by`) -- a swing made during a block is that swing's to
/// end, on its own clock.
inline std::optional<int32_t> take_hold_end(ClientState& cs) {
    if (!aoc::abilities::held_by(cs.holding, cs.last_trigger_ability)) return std::nullopt;
    return take_use_end(cs);
}

/// Whether the current hold is capped (`ClientState::hold_cap`): a held
/// ability whose montage the client never leaves by itself, so the server
/// says when it is over.
inline bool hold_is_capped(const ClientState& cs) {
    return cs.hold_cap.time_since_epoch().count() != 0 && cs.holding.ability_id != 0;
}

/// A capped hold's press, now that its use has begun (`begin_animation`):
/// the cap moves to that use's own animation end and the grace after it.
/// The press set it from the moment the trigger arrived, and a use queued
/// behind another one begins later than that -- 473 ms for the live
/// Whirlwind at instance 14, ended while the client was still spinning.
/// Only for the hold's own press: any other use leaves the cap alone.
inline void anchor_hold_cap(ClientState& cs, uint64_t ability_id) {
    if (!hold_is_capped(cs) || cs.holding.ability_id != ability_id) return;
    cs.hold_cap = cs.animation_free_at + aoc::abilities::kHoldGrace;
    cs.holding.until = cs.hold_cap;
}

/// A use the server moved onto another montage (`release_cast`'s branch,
/// abilities/anim_branch_catalog.h) is over when that montage's own
/// `AoCAnimEnd` is, not where the montage it left would have ended: the
/// trigger measured the spin's `Exit10` tail, 0.40 s of montage, and the
/// Climactic Whirlwind's final swing runs 1.0349 s from its own start.
/// `animation_ends` is that end on the wall clock. The character is busy
/// until then, and a capped hold's own press -- the Whirlwind's -- is
/// anchored there, so neither its `ClientEndAbility` nor the item's null
/// montage cuts the swing short. Only for the use on record.
inline void end_use_on_branch(ClientState& cs, uint64_t ability_id,
                              std::chrono::steady_clock::time_point animation_ends) {
    if (!ability_id || cs.last_trigger_ability != ability_id) return;
    cs.animation_free_at = animation_ends;
    cs.holding = aoc::abilities::busy_until(cs.holding, animation_ends + aoc::abilities::kHoldGrace);
    anchor_hold_cap(cs, ability_id);
}

/// When a held cast is let go early (`report_hold_release`) or a client
/// branches early (`ServerRequestBranchVerification`), the montage jumps to its
/// post-cast section and ends sooner than the full-hold `AoCAnimEnd` estimated
/// at trigger time. Pulling `animation_free_at` (and the active receipt's
/// `free_at`) forward to the server-computed post-branch tail prevents the next
/// ability -- notably branchless `Ranger_VineField`, whose `release_cast`
/// stands its zone on `ability_start + at_wall(cast_end)` -- from queueing
/// behind a stale animation gate (#1861).
inline void shrink_animation_free_at(ClientState& cs, uint64_t ability_id, int32_t instance,
                                     std::chrono::steady_clock::time_point now,
                                     std::chrono::steady_clock::time_point new_free) {
    if (!ability_id || cs.last_trigger_ability != ability_id) return;
    const auto bounded = std::max(now, new_free);
    if (cs.animation_free_at.time_since_epoch().count() && bounded < cs.animation_free_at)
        cs.animation_free_at = bounded;
    if (auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, ability_id, instance)) {
        if (receipt->free_at.time_since_epoch().count() && bounded < receipt->free_at)
            receipt->free_at = bounded;
    }
}

/// Whether a capped hold is over at `now` -- its animation done, the key
/// down or not. An uncapped hold is never over here: Sprint's lapses half a
/// second after its press while its drain keeps it running.
inline bool capped_hold_over(const ClientState& cs, std::chrono::steady_clock::time_point now) {
    return hold_is_capped(cs) && now >= cs.holding.until;
}

/// Whether `release_cast` may move a held use's montage on while the hold
/// still stands: only a capped hold whose cast fills (`cast_end`), which the
/// client never leaves by itself. Every other hold's cast runs for as long
/// as the key is down.
inline bool releases_while_held(const ClientState& cs, double cast_end) {
    return hold_is_capped(cs) && aoc::abilities::held_by(cs.holding, cs.last_trigger_ability) && cast_end > 0;
}

}  // namespace aoc::net
