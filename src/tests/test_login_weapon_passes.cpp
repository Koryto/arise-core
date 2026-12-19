// When a login's ability refresh and weapon nudges run (net/character/login_weapon_passes.h; docs/held-items-wire.md,
// "The pass after the hold comes at once").
//
// Discord bug round 3, R3-2 (Eleonora, 2026-10-11): "if i log in the game, i cant use weapons before i use q/swap.
// its also not optical before i use q/swap. also the game say not weapon vorhanden" -- "No valid weapon available",
// `AbilityFailure_InvalidWeapon`. The client fills the hand and the bar's weapon slot only from a change that comes
// after it has built the character's mesh, and the nudge is that change. The run after the login hold used to keep
// the first run's three and seven seconds: a client that built its mesh after the first nudge stood in its world
// for ten seconds with an empty hand, and a Q swap filled it first (a hypothesis: her client log is not on record).
// Now the run after the hold has an early nudge a second after the hold and keeps its nudge ten seconds after it, the
// safety net for a client whose mesh comes later still. Driven here on a clock of its own, with the times of a relog
// from this PC's own logs (aoc_server-20261011-140849.out, kenwaysrogue at 14:10:28: first send 0.25 s after
// ClientRestart, the hold over at 16.4 s):
//
//   * the first run is unchanged: the refresh 3 s after the first send, the nudge 7 s after the refresh;
//   * the end of the hold owes the refresh at once, a nudge one second after it and a last one ten seconds after the
//     end of the hold -- two nudges after the hold, the last at least ten seconds after it;
//   * never a run after the hold before the hold is over, and one per connection;
//   * purely additive: for every moment the hold may end, every nudge the passes sent before R3-2 is still sent at
//     the same moment (a model of the old timers, driven beside it);
//   * a login's first swap request is measured against all of it and against the client's last ability use of this
//     login, once;
//   * reset forgets everything, for the next connection on the same record.
//
// What GameServer does with it -- the calls, the order refresh then nudge, the reset in ClientState -- is pinned by
// reading the source in test_login_refresh_pins.
//
// For whoever edits this: the suite builds with -DNDEBUG, so <cassert> compiles to nothing. CHECK aborts in every
// build.
#include "net/character/login_weapon_passes.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

using aoc::net::LoginWeaponPasses;
using Run = LoginWeaponPasses::Run;
using Nudge = LoginWeaponPasses::Nudge;
using std::chrono::milliseconds;
using std::chrono::seconds;

namespace {

const LoginWeaponPasses::TimePoint kRestart = LoginWeaponPasses::Clock::now();
LoginWeaponPasses::TimePoint at(milliseconds since_restart) { return kRestart + since_restart; }

// The tick: what of the passes runs at `now`, the way GameServer's steps run them (`refresh_abilities` and then
// `nudge_weapon_slot`, game_server.cpp's per-connection steps), the refresh owing its nudge as it goes out.
struct Ran {
    std::optional<Run> refresh;
    std::optional<Nudge> nudge;
};
Ran tick(LoginWeaponPasses& passes, LoginWeaponPasses::TimePoint now) {
    Ran ran;
    ran.refresh = passes.take_refresh(now);
    if (ran.refresh) passes.refreshed(*ran.refresh, now);
    ran.nudge = passes.take_nudge(now);
    return ran;
}

void the_delays() {
    CHECK(LoginWeaponPasses::kAfterFirstSend.refresh == seconds(3), "the first run's refresh is three seconds after the first send, as always");
    CHECK(LoginWeaponPasses::kAfterFirstSend.nudge == seconds(7), "and its nudge seven seconds after the refresh: ten seconds in");
    CHECK(LoginWeaponPasses::kAfterHoldOver.refresh == seconds(0), "the run after the hold refreshes at once");
    CHECK(LoginWeaponPasses::kAfterHoldOver.nudge == seconds(1), "and nudges one second after its refresh");
    CHECK(LoginWeaponPasses::kLastNudgeAfterHold == seconds(10),
          "and once more ten seconds after the end of the hold, the three and seven seconds that run had before R3-2");
    CHECK(LoginWeaponPasses::delays(Run::FirstSend).nudge == seconds(7) && LoginWeaponPasses::delays(Run::HoldOver).nudge == seconds(1),
          "each run is timed by its own delays");
    CHECK(std::string(LoginWeaponPasses::name(Nudge::TenSecondsIn)) == "ten seconds in", "the first run's nudge keeps the name its log line has");
    CHECK(std::string(LoginWeaponPasses::name(Nudge::AtHoldEnd)) == "at the end of its login hold", "the early nudge after the hold has its own");
    CHECK(std::string(LoginWeaponPasses::name(Nudge::TenSecondsAfterHold)) == "ten seconds after its login hold", "and so has the last");
    CHECK(LoginWeaponPasses::run_of(Nudge::TenSecondsIn) == Run::FirstSend && LoginWeaponPasses::run_of(Nudge::AtHoldEnd) == Run::HoldOver
              && LoginWeaponPasses::run_of(Nudge::TenSecondsAfterHold) == Run::HoldOver,
          "each nudge belongs to its run");
}

void a_relog() {
    LoginWeaponPasses passes;
    CHECK(!passes.refresh_at() && !passes.nudge_at(), "nothing is owed before the first send");
    CHECK(!tick(passes, at(milliseconds(100))).refresh, "and nothing runs");

    // The first send, 0.25 s after ClientRestart.
    passes.first_sent(at(milliseconds(250)));
    CHECK(passes.refresh_run() == Run::FirstSend && passes.refresh_at() == at(milliseconds(3250)),
          "the first send owes the first run's refresh three seconds later");
    CHECK(!tick(passes, at(milliseconds(3249))).refresh, "not a millisecond before");
    const auto refreshed = tick(passes, at(milliseconds(3250)));
    CHECK(refreshed.refresh == Run::FirstSend && !refreshed.nudge, "the refresh runs when due, the nudge not yet");
    CHECK(passes.owed_nudge() == Nudge::TenSecondsIn && passes.nudge_at() == at(milliseconds(10250)),
          "and owes the first run's nudge seven seconds after itself, ten seconds in");
    CHECK(!tick(passes, at(milliseconds(10249))).nudge, "the nudge not a millisecond early");
    CHECK(tick(passes, at(milliseconds(10250))).nudge == Nudge::TenSecondsIn, "the nudge ten seconds in");
    CHECK(!passes.refresh_at() && !passes.nudge_at(), "and the first run is done");
    CHECK(!passes.hold_was_over(), "the hold has not been over yet");
    for (int ms = 10300; ms < 16400; ms += 50) {
        const auto ran = tick(passes, at(milliseconds(ms)));
        CHECK(!ran.refresh && !ran.nudge, "nothing more runs before the hold is over");
    }

    // The hold is over at 16.4 s: the refresh at once, a nudge one second after it, and the last ten seconds after
    // the end of the hold.
    CHECK(passes.hold_over(at(milliseconds(16400))), "the end of the hold is taken");
    CHECK(passes.hold_was_over(), "and remembered");
    CHECK(passes.refresh_run() == Run::HoldOver && passes.refresh_at() == at(milliseconds(16400)),
          "it owes the refresh at once, from the run after the hold");
    const auto after_hold = tick(passes, at(milliseconds(16410)));
    CHECK(after_hold.refresh == Run::HoldOver && !after_hold.nudge, "the next tick refreshes");
    CHECK(passes.owed_nudge() == Nudge::AtHoldEnd && passes.nudge_at() == at(milliseconds(17410)),
          "and owes a nudge one second after the refresh");
    CHECK(!tick(passes, at(milliseconds(17409))).nudge, "the nudge not a millisecond early");
    CHECK(tick(passes, at(milliseconds(17410))).nudge == Nudge::AtHoldEnd, "the early nudge 1.0 s after the hold");
    CHECK(passes.owed_nudge() == Nudge::TenSecondsAfterHold && passes.nudge_at() == at(milliseconds(26400)),
          "which owes the last one ten seconds after the end of the hold, where the run's one nudge was before R3-2");
    std::vector<int> nudges_after_hold{17410};
    for (int ms = 17420; ms < 60000; ms += 10) {
        const auto ran = tick(passes, at(milliseconds(ms)));
        CHECK(!ran.refresh, "no refresh more");
        if (ran.nudge) {
            CHECK(*ran.nudge == Nudge::TenSecondsAfterHold && ms == 26400, "the last nudge ten seconds after the hold, and no other");
            nudges_after_hold.push_back(ms);
        }
    }
    CHECK(nudges_after_hold.size() == 2, "two nudges after the hold");
    CHECK(nudges_after_hold.back() - 16400 >= 10000, "the last one at least ten seconds after it: the safety net stays");

    // One run after the hold per connection.
    CHECK(!passes.hold_over(at(seconds(70))), "a second end of a hold arms nothing");
    CHECK(!passes.refresh_at() && !passes.nudge_at(), "nothing is owed after it");
    CHECK(!tick(passes, at(seconds(80))).refresh, "and nothing runs");
}

void a_first_load_with_no_hold() {
    // A character that opens at the configured spawn has no hold: the first run is all it gets, as before.
    LoginWeaponPasses passes;
    passes.first_sent(at(milliseconds(250)));
    int refreshes = 0, nudges = 0;
    for (int ms = 0; ms < 120000; ms += 10) {
        const auto ran = tick(passes, at(milliseconds(ms)));
        if (ran.refresh) {
            CHECK(*ran.refresh == Run::FirstSend && ms == 3250, "its refresh is the first run's, three seconds in");
            ++refreshes;
        }
        if (ran.nudge) {
            CHECK(*ran.nudge == Nudge::TenSecondsIn && ms == 10250, "its nudge the first run's, ten seconds in");
            ++nudges;
        }
    }
    CHECK(refreshes == 1 && nudges == 1, "one refresh, one nudge, and never a run after a hold that never was");
    CHECK(!passes.hold_was_over(), "no hold was over");
}

void the_hold_takes_no_nudge_away() {
    // The hold over between the first refresh and its nudge (8 s): the first run's nudge at 10.25 s still comes,
    // between the early nudge after the hold at 9 s and the last at 18 s.
    {
        LoginWeaponPasses passes;
        passes.first_sent(at(milliseconds(250)));
        CHECK(tick(passes, at(milliseconds(3250))).refresh == Run::FirstSend, "the first refresh");
        CHECK(passes.hold_over(at(seconds(8))), "the hold is over at 8 s");
        CHECK(passes.refresh_run() == Run::HoldOver && passes.owed_nudge() == Nudge::TenSecondsIn,
              "the refresh after the hold is owed and the first run's nudge still is");
        CHECK(tick(passes, at(seconds(8))).refresh == Run::HoldOver, "the refresh after the hold");
        CHECK(!tick(passes, at(milliseconds(8999))).nudge, "no nudge before its second");
        CHECK(tick(passes, at(seconds(9))).nudge == Nudge::AtHoldEnd, "the early nudge after the hold at 9 s");
        CHECK(tick(passes, at(milliseconds(10250))).nudge == Nudge::TenSecondsIn, "the first run's at 10.25 s, as before");
        CHECK(!tick(passes, at(milliseconds(17990))).nudge, "nothing in between");
        CHECK(tick(passes, at(seconds(18))).nudge == Nudge::TenSecondsAfterHold, "and the last at 18 s");
        CHECK(!passes.nudge_at(), "nothing more is owed");
    }
    // The hold over before the first refresh (2 s): the run after the hold takes the refresh's place, as it did, three
    // seconds earlier.
    {
        LoginWeaponPasses passes;
        passes.first_sent(at(milliseconds(250)));
        CHECK(passes.hold_over(at(seconds(2))), "the hold is over at 2 s");
        CHECK(passes.refresh_run() == Run::HoldOver && passes.refresh_at() == at(seconds(2)), "the refresh owed is the run after the hold's, at once");
        CHECK(tick(passes, at(seconds(2))).refresh == Run::HoldOver, "it runs");
        CHECK(tick(passes, at(seconds(3))).nudge == Nudge::AtHoldEnd, "its nudge a second later");
        CHECK(!tick(passes, at(milliseconds(3250))).refresh, "the first run's refresh does not come as well");
        CHECK(tick(passes, at(seconds(12))).nudge == Nudge::TenSecondsAfterHold, "and its last ten seconds after the hold");
    }
    // A first send after the end of the hold, while the refresh after it is owed, does not put it back to three seconds;
    // one after that refresh arms the first run as well, and takes nothing of the run after the hold away.
    {
        LoginWeaponPasses passes;
        CHECK(passes.hold_over(at(seconds(5))), "the hold is over before any send");
        passes.first_sent(at(milliseconds(5100)));
        CHECK(passes.refresh_run() == Run::HoldOver && passes.refresh_at() == at(seconds(5)),
              "the refresh after the hold stays owed at once");
        CHECK(tick(passes, at(milliseconds(5100))).refresh == Run::HoldOver, "and runs");
        passes.first_sent(at(milliseconds(5200)));
        CHECK(passes.owed_nudge() == Nudge::AtHoldEnd && passes.refresh_run() == Run::FirstSend,
              "the nudge after it stays owed, and a first run is owed beside it");
        CHECK(tick(passes, at(milliseconds(6100))).nudge == Nudge::AtHoldEnd, "the early nudge after the hold");
        CHECK(tick(passes, at(milliseconds(8200))).refresh == Run::FirstSend, "the first run's refresh");
        CHECK(tick(passes, at(seconds(15))).nudge == Nudge::TenSecondsAfterHold, "the last nudge after the hold");
        CHECK(tick(passes, at(milliseconds(15200))).nudge == Nudge::TenSecondsIn, "and the first run's");
    }
}

// The passes as they were before R3-2, for the comparison below: one timer for the refresh and one for the nudge
// (`abilities_refresh_due`, `weapon_nudge_due`). The first send armed the refresh three seconds on, the end of the hold
// armed it three seconds on again (over whatever was owed), and the refresh armed the nudge seven seconds after itself
// (over whatever was owed).
struct Before {
    std::optional<LoginWeaponPasses::TimePoint> refresh_due, nudge_due;
    void first_sent(LoginWeaponPasses::TimePoint now) { refresh_due = now + seconds(3); }
    void hold_over(LoginWeaponPasses::TimePoint now) { refresh_due = now + seconds(3); }
    bool tick(LoginWeaponPasses::TimePoint now) {
        if (refresh_due && now >= *refresh_due) {
            refresh_due.reset();
            nudge_due = now + seconds(7);
        }
        if (nudge_due && now >= *nudge_due) {
            nudge_due.reset();
            return true;
        }
        return false;
    }
};

void every_nudge_sent_before_is_still_sent() {
    // For every moment the hold may end, from before the first refresh to long after the first nudge: each nudge the
    // old timers sent is sent at the same tick -- the change only adds nudges.
    for (int hold_ms = 500; hold_ms <= 40000; hold_ms += 250) {
        LoginWeaponPasses passes;
        Before before;
        std::vector<int> now_sent, sent_before;
        for (int ms = 0; ms <= 70000; ms += 10) {
            const auto now = at(milliseconds(ms));
            if (ms == 250) {
                passes.first_sent(now);
                before.first_sent(now);
            }
            if (ms == hold_ms) {
                passes.hold_over(now);
                before.hold_over(now);
            }
            if (tick(passes, now).nudge) now_sent.push_back(ms);
            if (before.tick(now)) sent_before.push_back(ms);
        }
        for (const int ms : sent_before)
            CHECK(std::find(now_sent.begin(), now_sent.end(), ms) != now_sent.end(),
                  "hold over at " + std::to_string(hold_ms) + " ms: the nudge the passes sent at " + std::to_string(ms) +
                      " ms before R3-2 is still sent then");
        CHECK(now_sent.size() >= sent_before.size(), "and none fewer");
        const auto last_after_hold = std::count_if(now_sent.begin(), now_sent.end(), [&](int ms) { return ms >= hold_ms + 10000; });
        CHECK(last_after_hold >= 1, "hold over at " + std::to_string(hold_ms) + " ms: a nudge at least ten seconds after it");
        const auto early = std::count_if(now_sent.begin(), now_sent.end(), [&](int ms) { return ms > hold_ms && ms <= hold_ms + 1010; });
        CHECK(early >= 1, "hold over at " + std::to_string(hold_ms) + " ms: and one within a second of it");
    }
}

void the_first_swap() {
    LoginWeaponPasses passes;
    passes.first_sent(at(milliseconds(250)));
    tick(passes, at(milliseconds(3250)));
    tick(passes, at(milliseconds(10250)));
    passes.hold_over(at(milliseconds(16400)));
    tick(passes, at(milliseconds(16400)));
    tick(passes, at(milliseconds(17400)));
    const auto first = passes.take_first_swap(at(milliseconds(18520)));
    CHECK(first.has_value(), "a login's first swap request is measured");
    CHECK(first->since_first_send == milliseconds(18270), "from the first send");
    CHECK(first->since_hold_over == milliseconds(2120), "from the end of the hold");
    CHECK(first->since_nudge == milliseconds(1120) && first->nudge == Nudge::AtHoldEnd, "and from the last nudge, the early one after the hold");
    CHECK(!first->since_ability_use, "with no ability used");
    CHECK(LoginWeaponPasses::describe(*first)
              == "18.3 s after its abilities were first sent, 2.1 s after its login hold was over, 1.1 s after the nudge at the "
                 "end of its login hold, with no ability used this login",
          "and said in the log: " + LoginWeaponPasses::describe(*first));
    CHECK(!passes.take_first_swap(at(seconds(30))), "once: a later swap is not the login's first");

    // A Bard's client asks for its ranged set on its own right after a Story (docs/open-defects.md): the last ability
    // use of this login is said with the request, so it is not read as a Q.
    LoginWeaponPasses bard;
    bard.first_sent(at(milliseconds(250)));
    tick(bard, at(milliseconds(3250)));
    tick(bard, at(milliseconds(10250)));
    const auto own = bard.take_first_swap(at(milliseconds(40011)), at(seconds(40)));
    CHECK(own && own->since_ability_use == milliseconds(11) && own->nudge == Nudge::TenSecondsIn, "11 ms after its last ability use");
    CHECK(LoginWeaponPasses::describe(*own, "Bard_Story_Conflict")
              == "39.8 s after its abilities were first sent, with no login hold over yet, 29.8 s after the nudge ten seconds "
                 "in, 0.0 s after its last ability use (Bard_Story_Conflict)",
          "and names it: " + LoginWeaponPasses::describe(*own, "Bard_Story_Conflict"));
    // A use from before this login's first send is the last connection's (the trigger's slot outlives a new handshake).
    LoginWeaponPasses stale;
    stale.first_sent(at(seconds(5)));
    const auto old_use = stale.take_first_swap(at(seconds(20)), at(seconds(1)));
    CHECK(old_use && !old_use->since_ability_use, "a use before the first send is not this login's");

    // A Q before anything: what has not happened is said so.
    LoginWeaponPasses early;
    early.first_sent(at(milliseconds(300)));
    const auto before = early.take_first_swap(at(seconds(2)));
    CHECK(before && before->since_first_send == milliseconds(1700) && !before->since_hold_over && !before->since_nudge,
          "a swap two seconds in has only the first send behind it");
    CHECK(LoginWeaponPasses::describe(*before)
              == "1.7 s after its abilities were first sent, with no login hold over yet, before any weapon nudge, with no "
                 "ability used this login",
          "and says so: " + LoginWeaponPasses::describe(*before));
    LoginWeaponPasses none;
    CHECK(LoginWeaponPasses::describe(*none.take_first_swap(at(seconds(1)), at(milliseconds(500))))
              == "before its abilities were sent, with no login hold over yet, before any weapon nudge, with no ability used "
                 "this login",
          "nothing at all behind it");
}

void reset_forgets() {
    LoginWeaponPasses passes;
    passes.first_sent(at(milliseconds(250)));
    passes.hold_over(at(seconds(16)));
    tick(passes, at(seconds(16)));
    passes.take_first_swap(at(seconds(17)));
    passes.reset();
    CHECK(!passes.refresh_at() && !passes.nudge_at() && !passes.hold_was_over(), "a reset owes nothing and has seen no hold");
    CHECK(passes.hold_over(at(seconds(100))), "so the next connection's hold runs its pass after it");
    const auto first = passes.take_first_swap(at(seconds(101)));
    CHECK(first && !first->since_first_send && first->since_hold_over == seconds(1), "and its first swap is measured again");
}

}  // namespace

int main() {
    the_delays();
    a_relog();
    a_first_load_with_no_hold();
    the_hold_takes_no_nudge_away();
    every_nudge_sent_before_is_still_sent();
    the_first_swap();
    reset_forgets();
    std::puts("test_login_weapon_passes: all checks passed");
    return 0;
}
