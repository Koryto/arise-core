// Holds the bodies moved out of parked_trigger.h.
// The header's own file comment explains the thing.
#include "abilities/parked_trigger.h"

#include "world/crowd_control.h"

namespace aoc::abilities {

void ParkedTrigger::park(const aoc::protocol::emit::AbilityTrigger& trigger) {
    trigger_ = trigger;
    waits_for_cast_ = false;
}

void ParkedTrigger::park_until_cast_ends(const aoc::protocol::emit::AbilityTrigger& trigger) {
    park(trigger);
    waits_for_cast_ = true;
}

void ParkedTrigger::cast_ended() {
    waits_for_cast_ = false;
}

std::optional<aoc::protocol::emit::AbilityTrigger> ParkedTrigger::take_if_admitted(
        const AnimationState& state, AnimationClock::time_point now) {
    if (!trigger_) return std::nullopt;
    // A basic attack waiting out a cast is not started by the gate's
    // three-second shortcut. It carries on once the cast has actually ended.
    if (waits_for_cast_ && state.free_at > now) return std::nullopt;
    if (!admit(state, now).accepted) return std::nullopt;
    auto out = *trigger_;
    trigger_.reset();
    waits_for_cast_ = false;
    return out;
}

ParkedTrigger::Retry ParkedTrigger::retry(const AnimationState& animation, AnimationClock::time_point now,
                                          const aoc::world::CharacterSnapshot& caster) {
    Retry out;
    out.trigger = take_if_admitted(animation, now);
    if (!out.trigger) return out;
    if (caster.dead) {
        out.verdict = Verdict::Dead;
        return out;
    }
    // `continuing` is false: a parked press is a use, not the repeat of a held
    // ability already running.
    if (const auto* lock = aoc::world::lock_refusing_use(caster, false, now)) {
        out.verdict = Verdict::Locked;
        out.lock = lock;
        return out;
    }
    out.verdict = Verdict::Run;
    return out;
}

}  // namespace aoc::abilities
