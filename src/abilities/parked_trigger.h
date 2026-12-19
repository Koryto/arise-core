#pragma once
// The one ability trigger a connection is still owed an answer for, because
// the press that offered it landed on top of a use already queued -- the
// animation gate's own "one is already queued" (`abilities/animation_gate.h`,
// `admit`), retail's `CastInProgress`.
//
// A press `admit` turns away used to be dropped outright: never recorded, so
// nothing ever confirmed it or ended it, and the client's own prediction for
// it hung forever with no `ClientEndAbility` to cancel it. Retail does not
// drop it. `UAoCAbilityComponent::HandleServerQueuedAbility` (protocol-ref)
// answers `CastInProgress` -- and a bare `None`, success -- by returning
// "with the trigger still queued"; any other `EAbilityFailureType` gets
// `ClientEndAbility(ClientInstanceId)` instead, and the queue is cleared
// (protocol notes, header). Its owning component's tick
// (protocol-ref) re-runs `HandleServerQueuedAbility` while the
// owning character holds (protocol notes) -- the retry this
// class exists for. `ServerTriggerAbility_Implementation` (protocol-ref),
// the RPC every trigger arrives through, ends a trigger still queued from
// before the moment a new one arrives, at protocol-ref-protocol-ref
// (protocol notes), whatever that new one's own fate turns
// out to be -- so a second press does not leave the first one's queued slot
// stuck forever either.
//
// One slot per connection, matching retail's own single queued-trigger
// field. `GameServer` holds one `ParkedTrigger` per `ClientState` and is
// the glue: it decides when a press is parked (the `admit` refusal in
// `run_admitted_trigger`), when a newer trigger displaces whatever was
// parked (`use_ability`, before anything else runs), when the combat
// tick's retry is due (`retry_parked_trigger`), and what running a taken
// trigger through the rest of the gates means (`run_admitted_trigger`,
// game_server.h) -- none of which this class knows anything about, except
// the two refusals that meet every use before its own ability is asked
// anything, which `retry` asks of the caster (below).
#include "abilities/animation_gate.h"
#include "protocol/emit/ability_trigger_codec.h"

#include <cstdint>
#include <optional>

namespace aoc::world {
struct CharacterSnapshot;
struct StatusEffect;
}  // namespace aoc::world

namespace aoc::abilities {

// Whether a new trigger is turned away rather than displace the one parked: a basic attack never takes the place of a
// parked ability that is not one. With auto-attack on, the client offers a swing every swing; a skill pressed during one
// parks behind it, and the next swing ended it, so the press was lost and the player pressed again and again (Tank
// Intimidating Aura, Absorption Field, Reflect, Vengeance and Taunt, live 2026-11-10). The skill keeps its place and runs
// once the swing in front of it is over; the swing that arrived is ended instead. This is ours, not retail's
// (retail ends a queued trigger for any new one, protocol-ref); the client's own auto-attack is not known to offer a
// swing over a queued skill there.
inline bool yields_to_parked(bool incoming_basic_attack, bool parked_basic_attack) {
    return incoming_basic_attack && !parked_basic_attack;
}

// Whether a trigger is the key repeat of the held press that is parked: the same ability under the same instance. A held
// ability's client resends its trigger every ~17 ms while the key is down (animation_gate.h), so a parked held press was
// ended by its own next repeat -- ClientEndAbility for the instance the client was about to play -- and parked again,
// its animation cut halfway and the press lost (Tank Intimidating Aura and Charge under auto-attack, #1819). The repeat
// is dropped and the press keeps its place. Ours, like `yields_to_parked`: retail ends any queued trigger for a new one
// (protocol-ref).
inline bool repeats_parked(std::optional<uint64_t> parked_ability, std::optional<int32_t> parked_instance, bool held,
                           uint64_t ability, int32_t instance) {
    return held && parked_ability == ability && parked_instance == instance;
}

class ParkedTrigger {
public:
    // Parks `trigger`, taking the place of whatever was parked before. The
    // caller has ended that one already: retail ends a trigger still queued
    // from before the instant a new one arrives
    // (`ServerTriggerAbility_Implementation`, protocol-ref), and
    // `use_ability` reads `instance()` and `clear()`s the slot at
    // its very top, before anything can park -- so there is nothing to hand
    // back.
    void park(const aoc::protocol::emit::AbilityTrigger& trigger);

    // Parks `trigger` until the running cast has actually ended
    // (`animation.free_at <= now`), not merely until `admit` would start it.
    // A basic attack does not cut a cast (abilities/basic_attack_wait.h): the
    // gate's three-second shortcut would start the swing at once and the
    // cast would be ended on the wire. The swing is taken, and then carries
    // on, once the cast's animation is over.
    void park_until_cast_ends(const aoc::protocol::emit::AbilityTrigger& trigger);

    // The cast a swing waits for has been ended by the client itself (its
    // `ServerEndAbility`, not a cancel): the swing stays parked, but no
    // longer waits for the cast's free moment, and `take_if_admitted` asks
    // `admit` alone, three-second shortcut included, as it does for any other
    // parked press. Nothing parked, or a press that never waited for a cast,
    // is left as it is.
    void cast_ended();

    // The parked trigger, taken and un-parked once `admit` says the use it
    // was refused for may now start; left in place, and nothing returned,
    // while `admit` would still refuse it. Retail's own component tick
    // re-runs `HandleServerQueuedAbility` on exactly this question
    // (protocol notes).
    std::optional<aoc::protocol::emit::AbilityTrigger> take_if_admitted(const AnimationState& state,
                                                                        AnimationClock::time_point now);

    // What a retry finds. `Waiting` leaves the trigger parked; every other
    // verdict has taken it out of the slot and carries it.
    enum class Verdict {
        Waiting,   // nothing is parked, or `admit` still refuses it
        Run,       // it may start: the caller runs it through the rest of the gates
        Dead,      // refused: its caster died while it waited
        Locked,    // refused: a stun or a knockdown landed on its caster while it waited
    };
    struct Retry {
        Verdict verdict = Verdict::Waiting;
        std::optional<aoc::protocol::emit::AbilityTrigger> trigger;
        // For `Locked`: the effect that stands on the caster, one of the
        // entries of the snapshot `retry` was given -- valid while it is.
        const aoc::world::StatusEffect* lock = nullptr;
    };

    // The combat tick's retry: `take_if_admitted`, and then what
    // `use_ability` asks of every fresh trigger before it asks
    // anything of the ability, of the caster as they are now -- so a press that
    // waited out somebody else's animation is refused exactly as a new one
    // would be. A caster who died is refused (a corpse casts nothing), and one
    // a lock stands on is refused (`world::lock_refusing_use`; a parked press
    // is a use, never the repeat of a held ability already running, so a lock
    // refuses it as it refuses any use). It used to go on to the cooldown, the
    // requirements and the payment without either, so a Tank stunned while its
    // third press waited had that press confirmed, paid for and applied
    // through the stun, where a fresh press in that window is refused (review
    // of the merge request that carried the parked press). The dead are asked
    // first, as the handler asks.
    Retry retry(const AnimationState& animation, AnimationClock::time_point now,
                const aoc::world::CharacterSnapshot& caster);

    // Dropped with the connection: a same-port reconnect
    // (`ClientState::init_sequences`) must not inherit the last session's
    // still-parked press, and once the connection itself is gone there is
    // nobody left to send its `ClientEndAbility` to.
    void clear() { trigger_.reset(); waits_for_cast_ = false; }

    bool parked() const { return trigger_.has_value(); }

    // The parked trigger's own `ClientInstanceId`, for a caller that only
    // needs to end it -- a newer trigger arriving displaces whatever was
    // parked before that new one is itself evaluated at all.
    std::optional<int32_t> instance() const {
        return trigger_ ? std::optional<int32_t>(trigger_->client_instance_id) : std::nullopt;
    }
    // The parked trigger's ability record.
    std::optional<uint64_t> ability() const {
        return trigger_ ? std::optional<uint64_t>(trigger_->ability_id) : std::nullopt;
    }

private:
    std::optional<aoc::protocol::emit::AbilityTrigger> trigger_;
    // Set by `park_until_cast_ends`, cleared by `cast_ended`. `take_if_admitted`
    // leaves it parked while the running cast's free moment is still ahead,
    // even when `admit` would start it now.
    bool waits_for_cast_ = false;
};

}  // namespace aoc::abilities
