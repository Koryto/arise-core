// A press the animation gate refused because another use was still queued
// (`admit`'s own "one is already queued", retail's CastInProgress) is parked
// rather than dropped (`abilities/parked_trigger.h`).
#include "abilities/parked_trigger.h"
#include "world/character.h"
#include "world/status_effects.h"
#undef NDEBUG
#include <cassert>
#include <iostream>

using namespace aoc::abilities;
using namespace aoc::protocol::emit;
using namespace std::chrono_literals;

namespace {
AbilityTrigger trigger_named(uint64_t ability_id, int32_t client_instance_id) {
    AbilityTrigger out;
    out.ability_id = ability_id;
    out.client_instance_id = client_instance_id;
    return out;
}
}  // namespace

int main() {
    const auto t0 = AnimationClock::time_point{} + 1h;   // any absolute moment
    const uint64_t mace = 0x5429e5844709abcdULL;         // WeaponCombo_Melee_1H_Mace

    // A fresh park has nothing to displace.
    {
        ParkedTrigger parked;
        assert(!parked.parked());
        assert(!parked.instance());
        parked.park(trigger_named(mace, 179));
        assert(parked.parked());
        assert(parked.instance() == 179);
    }

    // Replace: a second press parked while the first is still waiting takes
    // its place, so one slot holds one trigger -- retail's own single queued
    // field. Ending the first is the caller's, before it parks: retail ends a
    // trigger still queued from before the moment a new one arrives
    // (ServerTriggerAbility_Implementation, protocol-ref), which
    // `handle_ability_trigger` does by reading `instance()` and `clear()`ing
    // the slot at its very top -- rather than leaving the first to fire later
    // against whatever the new press changed.
    {
        ParkedTrigger parked;
        parked.park(trigger_named(mace, 179));
        assert(parked.instance() == 179);
        const auto stale = parked.instance();   // what the handler ends
        parked.clear();
        assert(stale == 179 && !parked.parked() && !parked.instance());
        parked.park(trigger_named(mace, 180));
        assert(parked.instance() == 180);
        // And parked over without the clear, the newer one is what waits.
        parked.park(trigger_named(mace, 181));
        assert(parked.instance() == 181);
        const AnimationState free{};
        const auto taken = parked.take_if_admitted(free, t0);
        assert(taken && taken->client_instance_id == 181 && !parked.parked());
    }

    // Nothing taken while `admit` still refuses it: the running use has not
    // reached its own queued start yet.
    {
        ParkedTrigger parked;
        parked.park(trigger_named(mace, 179));
        const AnimationState still_queued{t0 + 400ms, t0 + 800ms};   // started in the future
        assert(!parked.take_if_admitted(still_queued, t0 + 100ms));
        assert(parked.parked());   // left exactly where it was
        assert(parked.instance() == 179);
    }

    // Taken once `admit` would accept it -- the same clock
    // `handle_ability_trigger`'s own admit gate is asked against -- and
    // un-parked once taken, the way retail's tick re-runs
    // HandleServerQueuedAbility on the still-queued trigger
    // (protocol notes).
    {
        ParkedTrigger parked;
        parked.park(trigger_named(mace, 179));
        const AnimationState free{};   // nothing running: admit accepts at once
        const auto taken = parked.take_if_admitted(free, t0);
        assert(taken);
        assert(taken->ability_id == mace);
        assert(taken->client_instance_id == 179);
        assert(!parked.parked());
        // Taking an empty slot again is a no-op, not a crash.
        assert(!parked.take_if_admitted(free, t0));
    }

    // Nothing parked: never taken, however admit would answer.
    {
        ParkedTrigger parked;
        const AnimationState free{};
        assert(!parked.take_if_admitted(free, t0));
    }

    // Dropped with the connection: a same-port reconnect
    // (`ClientState::init_sequences`) must not inherit the last session's
    // still-parked press, and there is nobody left to send its
    // ClientEndAbility to once the connection itself is gone.
    {
        ParkedTrigger parked;
        parked.park(trigger_named(mace, 179));
        parked.clear();
        assert(!parked.parked());
        assert(!parked.instance());
        const AnimationState free{};
        assert(!parked.take_if_admitted(free, t0));
    }

    // The retry asks of the caster what a fresh press is asked before anything
    // of the ability (`handle_ability_trigger`): a press that waited out
    // somebody else's animation is not confirmed, paid for and applied through
    // a stun that landed meanwhile, or by a corpse. A Tank presses A, B and C
    // in quick succession; C is refused for the queue and parked, and a goblin
    // stuns the Tank before B's start time passes.
    {
        using aoc::abilities::ParkedTrigger;
        const AnimationState free{};   // nothing running: admit accepts at once
        const auto stun = [&](std::chrono::steady_clock::time_point expires) {
            aoc::world::StatusEffect on{"Status_Stunned", 0x1, "goblin-1", {}, expires};
            on.tags = {"Debuff.Stunned", "CrowdControlConstraint.Hard"};
            return on;
        };
        const auto now = std::chrono::steady_clock::now();
        const auto parked_press = [&](int32_t instance) {
            ParkedTrigger parked;
            parked.park(trigger_named(mace, instance));
            return parked;
        };

        // A free, living caster: it runs, and the slot is empty.
        {
            auto parked = parked_press(179);
            const auto retry = parked.retry(free, now, aoc::world::CharacterSnapshot{});
            assert(retry.verdict == ParkedTrigger::Verdict::Run && retry.trigger && !retry.lock);
            assert(retry.trigger->client_instance_id == 179 && !parked.parked());
        }
        // Stunned since it was parked: refused, the slot emptied, the lock named.
        {
            auto parked = parked_press(179);
            aoc::world::CharacterSnapshot stunned;
            stunned.status_effects.push_back(stun(now + std::chrono::seconds(2)));
            const auto retry = parked.retry(free, now, stunned);
            assert(retry.verdict == ParkedTrigger::Verdict::Locked && retry.trigger);
            assert(retry.lock && retry.lock->name == "Status_Stunned");
            assert(retry.trigger->client_instance_id == 179 && !parked.parked());
            // The stun that has run out by the retry refuses nothing.
            auto later = parked_press(180);
            assert(later.retry(free, now + std::chrono::seconds(2), stunned).verdict == ParkedTrigger::Verdict::Run);
            // A snare beside it is no lock.
            auto snared_press = parked_press(181);
            aoc::world::CharacterSnapshot snared;
            aoc::world::StatusEffect on{"Status_Snared", 0x2, "goblin-1", {}, now + std::chrono::seconds(2)};
            on.tags = {"Debuff.Snared", "CrowdControlConstraint.Movement"};
            snared.status_effects.push_back(on);
            assert(snared_press.retry(free, now, snared).verdict == ParkedTrigger::Verdict::Run);
        }
        // Dead since it was parked: refused, whatever else stands on them --
        // the corpse is asked first, as the handler asks it.
        {
            auto parked = parked_press(179);
            aoc::world::CharacterSnapshot dead;
            dead.dead = true;
            dead.status_effects.push_back(stun(now + std::chrono::seconds(2)));
            const auto retry = parked.retry(free, now, dead);
            assert(retry.verdict == ParkedTrigger::Verdict::Dead && retry.trigger && !retry.lock);
            assert(retry.trigger->client_instance_id == 179 && !parked.parked());
        }
        // Still queued behind the running use: it waits, parked, whoever the
        // caster has become -- it is asked when its turn comes, not before.
        {
            auto parked = parked_press(179);
            const AnimationState still_queued{t0 + 400ms, t0 + 800ms};   // started in the future
            aoc::world::CharacterSnapshot dead;
            dead.dead = true;
            const auto retry = parked.retry(still_queued, t0 + 100ms, dead);
            assert(retry.verdict == ParkedTrigger::Verdict::Waiting && !retry.trigger && parked.parked());
        }
        // Nothing parked: nothing found.
        {
            ParkedTrigger parked;
            const auto retry = parked.retry(free, now, aoc::world::CharacterSnapshot{});
            assert(retry.verdict == ParkedTrigger::Verdict::Waiting && !retry.trigger);
        }
    }

    // Auto-attack: a swing never takes a parked skill's place (Tank Intimidating Aura, Absorption Field, Reflect, Vengeance
    // and Taunt were lost to the next swing, 2026-11-10). A skill still takes any parked press's place, and a swing a swing's.
    {
        assert(yields_to_parked(true, false));    // swing over a parked skill: the swing gives way
        assert(!yields_to_parked(false, false));  // skill over a parked skill: the newer one, as retail
        assert(!yields_to_parked(false, true));   // skill over a parked swing: the skill
        assert(!yields_to_parked(true, true));    // swing over a parked swing: the newer swing
        ParkedTrigger parked;
        const uint64_t aura = 0x5429e5844709aaaaULL;   // any skill's record
        parked.park(trigger_named(aura, 300));
        assert(parked.ability() == aura && parked.instance() == 300);
        // The swing is turned away: the slot still holds the skill, which runs once admitted.
        if (!yields_to_parked(true, false)) parked.park(trigger_named(mace, 301));
        assert(parked.ability() == aura);
        const auto taken = parked.take_if_admitted(AnimationState{}, t0);
        assert(taken && taken->ability_id == aura && !parked.parked());
    }

    // ---- A held press's own key repeat does not end it (#1819). Intimidating Aura parked behind a swing: its next
    // ~17 ms repeat, same ability and instance, is dropped and the press keeps its place. A new press of it, another
    // ability, or a press that is not held still takes the slot as before.
    {
        ParkedTrigger parked;
        const uint64_t aura = 0x5429e46218c40812ULL;   // Tank_IntimidatingAura
        parked.park(trigger_named(aura, 400));
        assert(repeats_parked(parked.ability(), parked.instance(), true, aura, 400));
        assert(!repeats_parked(parked.ability(), parked.instance(), true, aura, 401));
        assert(!repeats_parked(parked.ability(), parked.instance(), true, mace, 400));
        assert(!repeats_parked(parked.ability(), parked.instance(), false, aura, 400));
        parked.clear();
        assert(!repeats_parked(parked.ability(), parked.instance(), true, aura, 400));
    }

    std::cout << "parked trigger: park, replace, take-if-admitted, clear and the retry's dead and stun "
                 "refusals all hold, and a swing gives way to a parked skill\n";
    return 0;
}
