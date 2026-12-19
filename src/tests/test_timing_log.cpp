// The text every `[Timing]` line is built from (abilities/timing_log.h).
#include "abilities/timing_log.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstring>
#include <set>

using namespace aoc::abilities;

int main() {
    // Every reason has its own, non-empty text, and none of them says
    // "cannot": that word is `[Combat]`'s.
    {
        const Refusal reasons[] = {
            Refusal::Dead, Refusal::NotInLoadout, Refusal::Locked,
            Refusal::Cooldown, Refusal::Requirement, Refusal::Weapon, Refusal::Queued,
            Refusal::Cost, Refusal::Unpriced, Refusal::DiedPaying, Refusal::NoAnimation,
        };
        std::set<std::string> seen;
        for (const auto reason : reasons) {
            const std::string text = reason_text(reason);
            assert(!text.empty());
            assert(text.find("cannot") == std::string::npos);
            assert(seen.insert(text).second);   // distinct from every other one
        }
    }

    // A refusal with no ability to name -- a corpse's trigger, or one whose
    // record the loadout does not know, which decodes to no trigger at all --
    // says "an ability" rather than reading an id that is not there.
    assert(refused_text("Muffz", std::nullopt, Refusal::NotInLoadout) == "Muffz refused an ability: not in loadout");
    assert(refused_text("Muffz", std::nullopt, Refusal::Dead) == "Muffz refused an ability: dead");
    assert(refused_text("Muffz", std::string("Frostbolt"), Refusal::Cooldown) == "Muffz refused Frostbolt: cooldown");

    // A cooldown with 3.2s left and no charge of two.
    {
        const auto text = cooldown_left_text(3.2, 0, 2);
        assert(text == "3.2s, 0 of 2 charges");
    }
    // A negative time left -- the refill moment already passed -- reads as
    // none left, not as a time before now.
    assert(cooldown_left_text(-1.0, 0, 2) == "0.0s, 0 of 2 charges");
    // A refusal for cost says what it needed and what was there: it used to
    // say "cost" and nothing else.
    assert(cost_short_text(114.0, "Mana", 40.4) == "cost 114 Mana, have 40");

    // When a charge comes back: a running window's own refill; mid-cast, with
    // the cooldown put off to the cast's end, one cooldown after that end --
    // Frostbolt pressed 0.5 s into a 1.3 s cast with a 12 s cooldown has
    // 12.8 s to go, not the 0.0 s `refill_at` (still 0) gave.
    assert(std::abs(charge_back_in(110.0, 0.0, 12.0, 100.0) - 10.0) < 1e-9);
    assert(std::abs(charge_back_in(0.0, 100.8, 12.0, 100.0) - 12.8) < 1e-9);
    assert(std::abs(charge_back_in(0.0, 0.0, 12.0, 100.0) - 12.0) < 1e-9);

    // A window fills again after one cooldown per charge spent in it: one
    // Firebolt of three spent is 8 s, not the pool's 24.
    assert(ready_text(8.0, 1, 8.0) == "ready after 8.0s measured (expected 8.0s)");
    assert(ready_text(16.1, 2, 8.0) == "ready after 16.1s measured (expected 16.0s)");

    // The first tick of a clock has nothing before it to measure against.
    {
        const auto text = tick_text(0, 5, std::nullopt, 0.2);
        assert(text.find("first") != std::string::npos);
        assert(text.find("tick 1 of 5") != std::string::npos);
    }
    // A later tick gives measured, expected and the difference between them.
    {
        const auto text = tick_text(1, 5, std::optional<double>(0.205), 0.2);
        assert(text.find("tick 2 of 5") != std::string::npos);
        assert(text.find("205 ms") != std::string::npos);
        assert(text.find("expected 200 ms") != std::string::npos);
        assert(text.find("+5 ms") != std::string::npos);
    }
    // No fixed count of ticks at all -- a status effect's own clock -- drops
    // the "of n".
    {
        const auto text = tick_text(0, 0, std::nullopt, 1.0);
        assert(text.find("tick 1") != std::string::npos);
        assert(text.find(" of ") == std::string::npos);
    }

    // A charge ratio, already clamped by its caller, as a percentage.
    assert(charge_text(0.0) == "0%");
    assert(charge_text(1.0) == "100%");
    assert(charge_text(0.5) == "50%");

    // `[Gain]` (issue #21, round 9): a heal on a full Bard says it was full,
    // rather than reading as a heal that never happened.
    assert(gain_text("Muffzz", 0, 50, "Health", "Bard_Misc_QuickWit through Bard_QuickWit_Apply") ==
           "Muffzz +0 Health from Bard_Misc_QuickWit through Bard_QuickWit_Apply "
           "(asked 50, the rest past the maximum)");
    assert(gain_text("Muffzz", 50, 50, "Health", "Bard_Glee_Tick") == "Muffzz +50 Health from Bard_Glee_Tick");
    assert(gain_text("actor 0x1af2e00", 30, 30.2, "Mana", "Bard_Song_Hymn_ProjHit") ==
           "actor 0x1af2e00 +30 Mana from Bard_Song_Hymn_ProjHit");

    // RefusalOnce says a reason once, again when it changes, and again after
    // `clear()` -- so a use offered every ~30 ms and refused the same way each
    // time is not a line per offer.
    {
        RefusalOnce once;
        assert(once.say(1, Refusal::Locked));
        assert(!once.say(1, Refusal::Locked));             // same ability, same reason
        assert(once.say(1, Refusal::Cooldown));            // same ability, a different reason
        assert(!once.say(1, Refusal::Cooldown));
        assert(once.say(2, Refusal::Cooldown));            // a different ability
        once.clear();
        assert(once.say(2, Refusal::Cooldown));            // said again after clear()
    }

    // SweepClock: each window of each ability on its own clock, and an
    // accepted use restarting only its own ability's. Prismatic Beam ticking
    // key 11 then key 1, with a Frostbolt accepted 1 s in: the beam's next
    // ticks still measure against its own last ones, not "first".
    {
        using namespace std::chrono_literals;
        const uint64_t beam = 0x5429e3d8ebe80001, frostbolt = 0x5429e3d8ebe80002;
        const auto t0 = SweepClock::Clock::time_point{} + 1h;
        SweepClock clock;
        assert(!clock.tick(beam, 11, t0));                    // first of key 11
        assert(!clock.tick(beam, 1, t0 + 10ms));              // key 1 is its own window
        const auto again = clock.tick(beam, 11, t0 + 300ms);
        assert(again && std::fabs(*again - 0.3) < 1e-9);
        assert(!clock.tick(frostbolt, 1, t0 + 1s));           // another ability's key 1 is not the beam's
        clock.restart(frostbolt);                             // the Frostbolt is accepted
        const auto beam_on = clock.tick(beam, 11, t0 + 1300ms);
        assert(beam_on && std::fabs(*beam_on - 1.0) < 1e-9);  // still measured, not "first"
        clock.restart(beam);                                  // the beam cast again
        assert(!clock.tick(beam, 11, t0 + 2s));
        assert(!clock.tick(beam, 1, t0 + 2s));
    }
    return 0;
}
