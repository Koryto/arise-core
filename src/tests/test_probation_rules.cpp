// The probation rule (features/accounts/data/probation_rules.h, docs/accounts.md "Probation"): free after the played AND the age hours, linked and untrusted
// accounts until a moderator clears them, staff and GMs exempt, a moderator's override, probation off at 0 hours, and fail closed while the facts are pending.
// Pure; no database. Each case states the owner's decision of 2026-10-28 it pins.
#include "features/accounts/data/probation_rules.h"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace aoc::accounts;
using std::chrono::seconds;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

constexpr int64_t kHour = 3600;
const std::string kAccount = "0123456789abcdef0123456789abcdef";

ProbationFacts facts(int64_t played_hours, int64_t age_hours) {
    ProbationFacts f;
    f.played_seconds = played_hours * kHour;
    f.age_seconds = age_hours * kHour;
    return f;   // settings: 10 h played, 24 h of age, device_hours 0
}

ProbationState state(const ProbationFacts& f, seconds elapsed = seconds(0)) { return probation_state(kAccount, f, elapsed); }

void test_the_trial() {
    check(state(facts(0, 0)) == ProbationState::Trial, "a new account is on trial");
    check(state(facts(9, 100)) == ProbationState::Trial, "old enough but 9 hours played: still on trial");
    check(state(facts(50, 23)) == ProbationState::Trial, "50 hours played but 23 hours old: still on trial (both are needed)");
    check(state(facts(10, 24)) == ProbationState::Free, "10 hours played and 24 hours old: free (the edge counts)");
    ProbationFacts almost = facts(10, 24);
    almost.played_seconds -= 1;
    check(state(almost) == ProbationState::Trial, "one second short of the played hours: on trial");
    almost = facts(10, 24);
    almost.age_seconds -= 1;
    check(state(almost) == ProbationState::Trial, "one second short of the age: on trial");
    check(state(facts(500, 5000)) == ProbationState::Free, "an old, long-playing account is free");
    std::cout << "  [ok] free after 10 h played AND 24 h of age, on the second\n";
}

void test_the_settings() {
    ProbationFacts f = facts(2, 5);
    f.settings = {2, 5, 0};
    check(state(f) == ProbationState::Free, "the settings in the facts decide, not the defaults");
    f = facts(0, 0);
    f.settings.hours = 0;
    check(state(f) == ProbationState::Free, "hours 0: probation is off");
    f.linked = true;
    check(state(f) == ProbationState::Free, "hours 0 turns the linked review off too");
    f = facts(0, 0);
    f.settings.age_hours = 0;
    f.settings.hours = 1;
    check(state(f) == ProbationState::Trial, "age 0 still needs the played hours");
    f.played_seconds = kHour;
    check(state(f) == ProbationState::Free, "age 0: the played hours alone end it");
    std::cout << "  [ok] the settings of the facts decide; 0 hours is off\n";
}

void test_the_elapsed_time() {
    const ProbationFacts f = facts(9, 23);
    check(state(f, seconds(0)) == ProbationState::Trial, "9 h and 23 h read now: on trial");
    check(state(f, seconds(kHour - 1)) == ProbationState::Trial, "an hour minus a second later: still");
    check(state(f, seconds(kHour)) == ProbationState::Free, "an hour later both thresholds are met");
    check(state(f, seconds(-5)) == ProbationState::Trial, "a negative elapsed time counts as none");
    std::cout << "  [ok] played time and age advance with the time since the facts were read\n";
}

void test_linked_and_untrusted() {
    ProbationFacts f = facts(500, 5000);
    f.linked = true;
    check(state(f) == ProbationState::Review, "a linked account stays on probation however long it has played");
    f = facts(500, 5000);
    f.untrusted = true;
    check(state(f) == ProbationState::Review, "an untrusted account too");
    f = facts(500, 5000);
    f.linked = true;
    f.override_ = ProbationOverride::Cleared;
    check(state(f) == ProbationState::Free, "a moderator clears a linked account");
    f.override_ = ProbationOverride::None;
    f.linked = false;
    check(state(f) == ProbationState::Free, "and when it is no longer linked it is free by the clock");
    // device_hours above 0: that many hours played (and the age) end the review.
    f = facts(5, 100);
    f.linked = true;
    f.settings.device_hours = 20;
    check(state(f) == ProbationState::Review, "device_hours 20: 5 hours played is not enough");
    f.played_seconds = 20 * kHour;
    check(state(f) == ProbationState::Free, "20 hours played ends it");
    f.age_seconds = 23 * kHour;
    check(state(f) == ProbationState::Review, "unless the account is too young");
    std::cout << "  [ok] linked and untrusted: until a moderator clears it, or device_hours when set\n";
}

// A clear given before a device was banned does not cover the later link: the link wins when it is newer than the clear (the ages are as the SQL reports them).
void test_a_clear_does_not_cover_a_later_link() {
    ProbationFacts f = facts(500, 5000);
    f.linked = true;
    f.override_ = ProbationOverride::Cleared;
    f.clear_age_seconds = 2 * kHour;
    f.link_age_seconds = 3600;   // the link is newer than the clear
    check(state(f) == ProbationState::Review, "cleared 2 h ago, linked 1 h ago: under review again");
    f.link_age_seconds = 3 * kHour;   // the clear is newer
    check(state(f) == ProbationState::Free, "linked 3 h ago, cleared 2 h ago: the clear covers it");
    f.link_age_seconds = 2 * kHour;   // the same moment: the clear covers it
    check(state(f) == ProbationState::Free, "linked and cleared together: the clear covers it");
    f.link_age_seconds = -1;
    check(state(f) == ProbationState::Free, "a link with no age (not linked): nothing to cover");
    f.link_age_seconds = 60;
    f.clear_age_seconds = -1;
    check(state(f) == ProbationState::Review, "a clear whose age is unknown is the oldest: the link wins");
    // The relinked account follows the rules of a linked one: device_hours ends it.
    f.clear_age_seconds = 2 * kHour;
    f.settings.device_hours = 20;
    check(state(f) == ProbationState::Free, "device_hours 20, 500 hours played: free");
    f.played_seconds = 5 * kHour;
    check(state(f) == ProbationState::Review, "device_hours 20, 5 hours played: under review");
    // Not linked, only cleared: age of the clear is irrelevant.
    f = facts(0, 0);
    f.override_ = ProbationOverride::Cleared;
    f.clear_age_seconds = 5;
    check(state(f) == ProbationState::Free, "cleared and never linked: free");
    std::cout << "  [ok] a clear does not cover a link made after it\n";
}

void test_exempt_and_overrides() {
    ProbationFacts f = facts(0, 0);
    f.exempt = true;
    check(state(f) == ProbationState::Free, "staff and GMs are exempt");
    f.linked = true;
    check(state(f) == ProbationState::Free, "also when linked");
    f.override_ = ProbationOverride::Held;
    check(state(f) == ProbationState::Free, "also when held: exempt comes first");
    f = facts(0, 0);
    f.override_ = ProbationOverride::Cleared;
    check(state(f) == ProbationState::Free, "a cleared account is free from the first minute");
    f = facts(500, 5000);
    f.override_ = ProbationOverride::Held;
    check(state(f) == ProbationState::Review, "a held account stays on probation however old");
    std::cout << "  [ok] exempt first, then cleared, then held\n";
}

void test_fail_closed_and_the_unbound() {
    check(probation_state(kAccount, std::nullopt, seconds(0)) == ProbationState::Pending, "no facts yet: pending");
    check(probation_state("", std::nullopt, seconds(0)) == ProbationState::Free, "no account (a bot, a replay stream): never restricted");
    check(probation_state(kDevAccountId, std::nullopt, seconds(0)) == ProbationState::Free, "the development account: never restricted");
    check(probation_state(kDevAccountId, facts(0, 0), seconds(0)) == ProbationState::Free, "also with facts");
    std::cout << "  [ok] a pending lookup fails closed; empty and development accounts are never restricted\n";
}

void test_the_texts() {
    const ProbationSettings settings{10, 72, 0};
    check(probation_text(ProbationState::Free, settings, "trade").empty(), "nothing is said to a free account");
    const auto trial = probation_text(ProbationState::Trial, settings, "trade");
    check(trial == "Your account is new and cannot trade yet. It unlocks after 10 hours played and 72 hours since you registered.", trial);
    const auto no_age = probation_text(ProbationState::Trial, ProbationSettings{5, 0, 0}, "trade");
    check(no_age == "Your account is new and cannot trade yet. It unlocks after 5 hours played.", no_age);
    const auto review = probation_text(ProbationState::Review, settings, "use the guild bank");
    check(review == "Your account is under review and cannot use the guild bank until a moderator has cleared it.", review);
    const auto pending = probation_text(ProbationState::Pending, settings, "use the marketplace");
    check(pending == "Your account is still being checked. Please try to use the marketplace again in a moment.", pending);
    std::cout << "  [ok] the refusal texts\n";
}

}  // namespace

int main() {
    try {
        test_the_trial();
        test_the_settings();
        test_the_elapsed_time();
        test_linked_and_untrusted();
        test_exempt_and_overrides();
        test_a_clear_does_not_cover_a_later_link();
        test_fail_closed_and_the_unbound();
        test_the_texts();
    } catch (const std::exception& error) {
        std::cerr << "test_probation_rules: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_probation_rules: all passed\n";
    return 0;
}
