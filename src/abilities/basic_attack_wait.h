#pragma once
// A basic attack does not cut a cast.
//
// What the rule is based on: the card for this fix (t_833fc0b9) carries a
// patch-note line that an auto-attack waits for the cast. That line is a
// checklist for what to build, not a capture and not a protocol analysis: nothing
// in docs/ shows what the client does with a swing offered during a cast.
// The client does have an auto-attack flag (`bAutoAttacking_Client`,
// client type layout), and that is
// all the SDK says about it. What retail does show is how a refused trigger
// is kept: `CastInProgress` leaves the trigger queued
// (protocol notes, header), and a newer trigger ends one
// still queued (protocol notes; abilities/parked_trigger.h).
// The swing waits in that slot, so the next swing the client offers takes
// its place.
//
// On this server the swing arrives as a WeaponCombo_* trigger. Admitting it
// while a cast is still running supersedes that cast: the cast is ended on
// the wire (`run_admitted_trigger`, ahead of `take_trigger`: `end_ability` and
// `ClientEndAbility`), and the animation gate's three-second shortcut
// (`kMaxAnimationWait`) starts the swing at once when the cast has longer
// than that left. Instead the swing is parked, unacknowledged, until the
// cast's animation is actually over.
//
// What it waits for, and what it does not:
//   * A swing offered against another basic attack is a combo step, which
//     uses the ordinary gate.
//   * A held ability (`AbilityDefinition::held`, `bHoldAnimation`:
//     General_Guard, General_Sprint, General_Rest, Fighter_Whirlwind ...) is
//     not waited for. The client repeats a held ability's trigger for as long
//     as the key is down (abilities/animation_gate.h: every 17 ms, every
//     31 ms for a block), and each repeat would end the parked swing before
//     it ran. An attack asked for during a block goes through and the block
//     gives way (`use_ability`), and so it does here.
//   * A meal eaten sitting down (an item cast that cancels on a move,
//     `ItemCast::cancel_on_move`) is not waited for either: the character is
//     stood up by any other ability (`interrupt_item_casts`), as it is from
//     a rest, and a swing is one.
//   * A use that has ended, or has let the character go, is not waited for:
//     a dodge, Esc or a stun that cancels it frees the character at once
//     (`cancel_running_uses`: `take_use_end`, `animation_free_at = now`).
//   * A use whose AnimCancel window is open (`aoc::net::open_to_anim_cancel`:
//     a Bard's dance, 0.5 s to the end of its montage) is not waited for: the
//     client has already left it for this swing.
//   * A cast the client has itself ended (its `ServerEndAbility`, which is
//     not a cancel) is not waited for either, whatever `animation_free_at`
//     still says: `ClientState::last_trigger_client_ended`. A swing offered
//     afterwards uses the ordinary gate, and one already parked behind that
//     cast is released to it (`ParkedTrigger::cast_ended`). The server's own
//     `ClientEndAbility` for the use is not touched by this.
//
// A WeaponCombo record never cancels the running use by itself
// (design/ability-cancels.json lists two of them, WeaponCombo_Ranged_Longbow
// and _Shortbow, both with force_anim_cancel false; a record not listed
// cancels nothing), so this wait is not about cancellation. It also keeps a
// ranged swing from superseding a clicked ground-target ability once that
// ability's use is running (the circle itself is drawn before the trigger,
// which this server does not see).
#include "abilities/animation_gate.h"

#include <string_view>

namespace aoc::abilities {

struct AbilityDefinition;

/// Whether `name` is a weapon's basic attack: a WeaponCombo_* record.
bool is_basic_attack(std::string_view name);

/// Whether a basic attack offered at `now` must wait rather than start: the
/// use on record is a cast that is still running -- not a combo step, not a
/// held ability, not a meal sat down to, not ended, not out of time.
///   * `record`: the catalog's record for the last trigger (null where it has
///     none: the mount's and a boat's casts). A basic attack of its own is a
///     combo step, and its `held` flag (`bHoldAnimation`) is a held ability.
///   * `sitting`: a meal eaten sitting down (`ItemCast::cancel_on_move`): any
///     other ability stands the character up.
///   * `live`: the use is still running, owed its end
///     (`ClientState::last_trigger_live`) and not ended by the client itself
///     (`last_trigger_client_ended`).
///   * `free_at`: when its animation lets the character go
///     (`ClientState::animation_free_at`).
bool basic_attack_waits(AnimationClock::time_point now, const AbilityDefinition* record, bool sitting, bool live,
                        AnimationClock::time_point free_at);

}  // namespace aoc::abilities
