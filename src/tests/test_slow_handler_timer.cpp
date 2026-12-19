// SlowHandlerTimer (net/connection/slow_handler_timer.h), the measuring line for issue #666 (docs/marketplace.md "Reading the lag lines"):
// a scope that took less than the threshold says nothing, one that took it or longer says one parseable line with the handler that
// took the call, an early return and a throw still say it, a clock that stands still or a log that throws costs the caller nothing.
// GameServer needs a database, so its call site is pinned by reading the source (AOC_REPO_ROOT, source_pins.h, as test_class_pass_pins
// does): the 78 branch of dispatch_client_rpcs holds the timer for its whole length, and each handler of its chain keeps its gate, its
// call, its claim and its place in the order.
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "net/connection/slow_handler_timer.h"
#include "source_pins.h"

using aoc::net::SlowHandlerTimer;
using Clock = SlowHandlerTimer::Clock;
using std::chrono::milliseconds;

namespace {

// A clock the test moves by hand.
struct FakeClock {
    Clock::time_point at{};
    SlowHandlerTimer::Now now() {
        return [this] { return at; };
    }
    void advance(milliseconds by) { at += by; }
};

struct Said {
    std::vector<std::string> lines;
    SlowHandlerTimer::Say say() {
        return [this](const std::string& line) { lines.push_back(line); };
    }
};

constexpr std::string_view kWho = "127.0.0.1:52000";

void below_the_threshold_says_nothing() {
    FakeClock clock;
    Said said;
    {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(50), said.say(), clock.now());
        clock.advance(milliseconds(49));
    }
    assert(said.lines.empty());
    // A scope that took no time at all, with the threshold at zero, still reports: zero is not less than zero.
    {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(0), said.say(), clock.now());
    }
    assert(said.lines.size() == 1);
}

void the_threshold_itself_counts_and_the_line_is_exact() {
    FakeClock clock;
    Said said;
    {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(50), said.say(), clock.now());
        clock.advance(milliseconds(50));
    }
    assert(said.lines.size() == 1);
    assert(said.lines[0] == "[Slow] 78 interact for 127.0.0.1:52000 handler=handle_interact took_ms=50 threshold_ms=50");
    {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(50), said.say(), clock.now());
        clock.advance(milliseconds(1743));
    }
    assert(said.lines.size() == 2);
    assert(said.lines[1] == "[Slow] 78 interact for 127.0.0.1:52000 handler=handle_interact took_ms=1743 threshold_ms=50");
}

void the_handler_that_took_the_call_is_named() {
    FakeClock clock;
    Said said;
    {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(50), said.say(), clock.now());
        clock.advance(milliseconds(120));
        // As in the chain: a claiming handler is `claimed && timer.handled_by("name")`, and the chain's answer is the claim's.
        const bool claimed = true && timer.handled_by("plot_station");
        assert(claimed);
        const bool not_claimed = false && timer.handled_by("node_board");
        assert(!not_claimed);  // the short circuit: a handler that did not claim does not rename the call
    }
    assert(said.lines.size() == 1);
    assert(said.lines[0] == "[Slow] 78 interact for 127.0.0.1:52000 handler=plot_station took_ms=120 threshold_ms=50");
}

std::string early_return(FakeClock& clock, Said& said, bool leave_early) {
    SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(50), said.say(), clock.now());
    clock.advance(milliseconds(80));
    if (leave_early) return "early";
    clock.advance(milliseconds(80));
    return "late";
}

void an_early_return_still_says_it() {
    FakeClock clock;
    Said said;
    assert(early_return(clock, said, true) == "early");
    assert(said.lines.size() == 1);
    assert(said.lines[0].find("took_ms=80 ") != std::string::npos);
    assert(early_return(clock, said, false) == "late");
    assert(said.lines.size() == 2);
    assert(said.lines[1].find("took_ms=160 ") != std::string::npos);
}

// A throw out of the branch is caught and reported with its words further up (game_server.cpp, [Suspect] malformed): the timer still says how
// long the branch took, and the line is the one a branch that returned would have said.
void a_throw_still_says_it() {
    FakeClock clock;
    Said said;
    try {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(50), said.say(), clock.now());
        clock.advance(milliseconds(300));
        throw std::runtime_error("the database does not answer");
    } catch (const std::runtime_error&) {
    }
    assert(said.lines.size() == 1);
    assert(said.lines[0] == "[Slow] 78 interact for 127.0.0.1:52000 handler=handle_interact took_ms=300 threshold_ms=50");
}

void a_log_that_throws_costs_the_caller_nothing() {
    FakeClock clock;
    bool reached = false;
    {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(50),
                               [](const std::string&) { throw std::runtime_error("the log is gone"); }, clock.now());
        clock.advance(milliseconds(100));
        reached = true;
    }
    assert(reached);
}

void the_real_clock_is_the_default() {
    Said said;
    {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(100000), said.say());
    }
    assert(said.lines.empty());
    {
        SlowHandlerTimer timer(kWho, "handle_interact", milliseconds(0), said.say());
    }
    assert(said.lines.size() == 1);
}

// ---------------------------------------------------------------------------------------------------- the call site, by text --

void the_78_branch_holds_the_timer() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server = read_source(root / "src/net/game_server/game_server.cpp");
    pin(has(server, "#include \"net/connection/slow_handler_timer.h\""), "game_server.cpp includes the slow-handler timer");

    // The branch as code: its comments dropped and its white space squashed, so that a re-wrapped line is not a break and a comment that
    // names a handler is not a pin.
    const auto branch = squash(without_comments(between(server, "field == kServerInteractWithInteractableComponent) {",
                                                        "else if (channel == kPawnChannel && field == kServerInterruptChannel)",
                                                        "the 78 branch of dispatch_client_rpcs")));

    // The timer is a local of the branch's own block, declared before the chain, so it lives to the branch's end on every path.
    pin(has(branch, "aoc::net::SlowHandlerTimer slow(client_key, \"handle_interact\", aoc::net::kSlowInteractThreshold,"),
        "the 78 branch times itself: a timer over the connection's key, named for handle_interact, at kSlowInteractThreshold");
    pin(occurrences(branch, "SlowHandlerTimer slow(") == 1, "one timer for the whole branch, not one per handler");
    pin(in_order(branch, "SlowHandlerTimer slow(", "names_creature_ic_without_carcass("), "the timer is declared before the chain");
    pin(has(branch, "spdlog::info(\"{}\", line)"), "the timer's line goes to the log");

    // Each handler is `!(<gate> && <call> && slow.handled_by("<name>"))`: its gate in front of its call, its claim named after it, and
    // the `!(` that keeps the fall-back unrun when it claims. The statements follow each other in the order the chain had before the
    // timer, so a handler whose gate is taken away, whose call is changed, whose name is dropped or that moves fails here by name.
    struct Step {
        const char* rule;
        std::string_view text;
    };
    const Step chain[] = {
        {"a creature's own component that is no carcass goes straight to handle_interact, first",
         "names_creature_ic_without_carcass(data, data_len, pos, payload_bits)"},
        {"a loot pile's, node's or carcass's component answers next, named loot_pile (no gate)",
         "!(handle_loot_pile_interact(cs, addr, client_key, data, data_len, pos, payload_bits) && slow.handled_by(\"loot_pile\"))"},
        {"a node town's plot station answers behind plot_actors_, named plot_station",
         "!(plot_actors_ && station_interaction_->interact(cs, addr, client_key, data, data_len, pos, payload_bits) && "
         "slow.handled_by(\"plot_station\"))"},
        {"a node's commission board answers behind plot_actors_, named node_board",
         "!(plot_actors_ && node_board_interaction_->interact(cs, client_key, data, data_len, pos, payload_bits) && "
         "slow.handled_by(\"node_board\"))"},
        {"a construction scaffold's delivery answers behind construction_delivery_, named construction_delivery",
         "!(construction_delivery_ && construction_delivery_->interact(cs, client_key, data, data_len, pos, payload_bits, "
         "std::chrono::steady_clock::now()) && slow.handled_by(\"construction_delivery\"))"},
        {"everything else is handle_interact's, last", "handle_interact(cs, addr, client_key, data, data_len, pos, payload_bits);"},
    };
    std::size_t at = 0;
    for (const auto& step : chain) {
        const auto found = branch.find(step.text, at);
        pin(found != std::string::npos, std::string("the 78 branch's chain keeps its order and its gates: ") + step.rule, std::string(step.text));
        at = found + step.text.size();
    }
}

}  // namespace

int main() {
    below_the_threshold_says_nothing();
    the_threshold_itself_counts_and_the_line_is_exact();
    the_handler_that_took_the_call_is_named();
    an_early_return_still_says_it();
    a_throw_still_says_it();
    a_log_that_throws_costs_the_caller_nothing();
    the_real_clock_is_the_default();
    the_78_branch_holds_the_timer();
    std::cout << "test_slow_handler_timer: all passed\n";
    return 0;
}
