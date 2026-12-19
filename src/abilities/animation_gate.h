#pragma once
// Whether a character may start the ability it just asked for.
//
// Holding the attack key does not send one trigger. The client sends one
// every frame -- measured at 17 ms apart, alternating with `General_Guard`
// when the block key is down too -- and every one of them is a real request
// that the server has to answer for itself. Timing the animation is not that
// answer: it says when the swing ends, not whether this swing may happen.
//
// The server used to accept all of them and merely move each one's clock,
// so a held key applied damage thirty-five times a second while the log
// dutifully reported each use starting "1569 ms late". The lateness was the
// symptom; the acceptance was the bug.
//
// The rule here is the smallest one that matches what a client can actually
// do. A use that is running may have exactly one queued behind it -- that is
// the buffered next swing every action game has, and it is why a combo does
// not drop a step when the player presses slightly early. A second queued
// use is refused, because there is no input that produces one: the player
// has one attack key and it is already spoken for.
#include <chrono>

namespace aoc::abilities {

using AnimationClock = std::chrono::steady_clock;

// Where a character is in its current animation. Both are absolute times:
// `started` is when the use that owns the character began, or will begin if
// it is queued, and `free_at` is when the character is released.
struct AnimationState {
    AnimationClock::time_point started{};
    AnimationClock::time_point free_at{};
};

struct AnimationAdmission {
    bool accepted = false;
    AnimationClock::time_point start{};   // when this use's clock begins
    bool queued = false;                  // it waits for the running one to end
};

// How long a queued use may wait before the wait is treated as stale. A
// value further out than this is not a queue, it is a clock that drifted,
// and honouring it would stall a fight.
inline constexpr auto kMaxAnimationWait = std::chrono::milliseconds(3000);

// An ability the character is *holding*. The design record says which ones
// those are -- `bHoldAnimation` in `FAoCAbilityRecordBase`, true for 126 of
// the 2130 records, `General_Guard` and `General_Sprint` among them and no
// weapon combo. A held ability is not a use that ends: it runs while the key
// is down, and the client says the key is still down by repeating
// `ServerTriggerAbility` roughly every 17 ms.
//
// That repeat is the only signal there is. The client sends no end-of-use
// for it -- measured live, 50 confirmations and not one end -- so the hold
// is treated as lapsed once the repeats stop, and the grace below is what
// "stopped" means. It is generously longer than the gap between repeats, so
// a dropped packet does not drop the block.
//
// Knowing what is held is used for one thing only: telling a repeat from a
// fresh use. It deliberately does not refuse anything. Refusing an attack
// during a block was tried against the live client and lost -- the refusal
// arrived clean and the client kept offering the attack every 34 ms -- so
// the attack goes through and the block gives way.
struct HeldAbility {
    uint64_t ability_id = 0;
    AnimationClock::time_point until{};
};

inline constexpr auto kHoldGrace = std::chrono::milliseconds(250);

/// Whether this trigger is the client saying the key is still down.
///
/// A held ability is started once and then repeated for as long as the key
/// is held, so every repeat after the first is not a second use of it. Passing
/// those to the animation gate is what made a held block flicker: the gate
/// called each repeat a use asked for with one already queued, refused it,
/// and the refusal ended the very block the player was holding -- thirty
/// times a second.
inline bool renews_hold(const HeldAbility& held, uint64_t ability_id,
                        AnimationClock::time_point now) {
    return ability_id != 0 && held.ability_id == ability_id && now < held.until;
}

/// What was left of a hold when a repeat arrived, for the `[Timing]` line
/// "pressed while its hold still stands (N ms left)". Read before `renew`:
/// after it, the end is at least `now + kHoldGrace`, and any press with less
/// left read 250 (second review of MR !39).
inline std::chrono::milliseconds hold_left(const HeldAbility& held, AnimationClock::time_point now) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(held.until - now);
}

/// The hold after this trigger, which is never shorter than it already was.
///
/// The first hold has to outlast the ability's own animation, because the
/// client goes quiet while it plays: a block starts, and 620 ms pass with no
/// repeat at all before they resume. A plain grace would lapse in that gap
/// and let an attack through. Later repeats must not pull the end back in
/// either, which is what assigning `now + grace` unconditionally would do.
inline HeldAbility renew(const HeldAbility& held, uint64_t ability_id,
                         AnimationClock::time_point now,
                         AnimationClock::duration least = kHoldGrace) {
    auto until = now + (least > kHoldGrace ? least : kHoldGrace);
    if (held.ability_id == ability_id && held.until > until) until = held.until;
    return {ability_id, until};
}

/// Push a live hold out past something else the character is busy with.
///
/// The client goes quiet on a held ability while another animation plays --
/// measured, a block repeats every 31 ms and then skips 187, 246, 264 and
/// 670 ms at a time, each gap a swing -- and that silence is not the key
/// coming up. Counting it as one tore the block out of the client's active
/// array and built it again a moment later, twice in five seconds.
inline HeldAbility busy_until(const HeldAbility& held, AnimationClock::time_point when) {
    if (!held.ability_id || when <= held.until) return held;
    return {held.ability_id, when};
}

/// The hold once the key has come up on it: lapsed as of `now`, so that the
/// next trigger of the same ability is a press and not a repeat. Any other
/// ability's hold, or one already over, is left as it was.
///
/// The end-of-use the comment on `HeldAbility` says never comes does come
/// for some held abilities -- `ServerNotifyHeldAbilityCancelled`, naming the
/// use by its instance -- and when it ends a drain (abilities/held_drain.h)
/// the hold has to go with it. `renews_hold` looks at the ability and the
/// clock and never at the instance, and a hold outlasts its press by the
/// later of the ability's animation and `animation_free_at` plus the grace:
/// about 0.5 s for `General_Sprint` (AoCAnimEnd 0.2542) and about 1.45 s
/// for `General_Guard` (1.2023; montage 1.3333). Left standing, a second
/// press inside that span is swallowed as a repeat and never reaches the
/// drain. The live log of 2026-09-22 shows the swallowing: `General_Guard`
/// triggered at 10:17:24.599 carrying instance 2, released as instance 2 at
/// 24.753, triggered again at 25.363 carrying instance 3 -- a new use -- and
/// that trigger was answered with nothing at all. (That first press had
/// been refused, so there was no drain for its release to end and this
/// would not have let that hold go; see `release_held`.)
///
/// Lapsed rather than cleared: the entry comes out of the active array where
/// every lapsed hold's does, at the next trigger, so letting go changes which
/// trigger is a press and nothing about when the client is told the ability
/// ended.
inline HeldAbility let_go(const HeldAbility& held, uint64_t ability_id,
                          AnimationClock::time_point now) {
    if (!held.ability_id || held.ability_id != ability_id || now >= held.until) return held;
    return {held.ability_id, now};
}

/// Whether an entry should be left alone because the *hold itself* names
/// it -- not merely because some hold is recorded.
///
/// `ability_id` is never cleared when a hold lapses or is let go (`let_go`
/// above only moves `until`); it stays set until the *next* trigger
/// notices the lapse. A check against the field alone, with no comparison
/// to what was actually used, left a swing made during a Guard block, or a
/// cast released during a Sprint, waiting in `ReplicatedActiveAbilities`
/// with no `ClientEndAbility` ever sent for it, until that Guard or Sprint
/// was pressed again. `expire_active_ability` (game_server_abilities.inl)
/// and `release_cast` both use this, and so does the trigger handler when
/// a hold is found lapsed (`game_server.h`).
inline bool held_by(const HeldAbility& held, uint64_t last_trigger_ability) {
    return last_trigger_ability != 0 && held.ability_id == last_trigger_ability;
}

/// Whether a use asked for at `now` may start, and when.
///
/// Refused only when a use is already waiting its turn -- `started` in the
/// future means the last accepted use has not begun yet. Running is not a
/// refusal: that one queues.
inline AnimationAdmission admit(const AnimationState& state, AnimationClock::time_point now,
                                AnimationClock::duration max_wait = kMaxAnimationWait) {
    if (state.started > now) return {};          // one is already queued
    if (state.free_at > now && state.free_at - now <= max_wait)
        return {true, state.free_at, true};      // queue behind the running use
    return {true, now, false};
}
}
