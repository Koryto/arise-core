// #1225: one part of the combat loop's pass run through `TickStageGuard` (features/metrics/net/tick_stage_guard.h):
//  - a part that throws a std::exception is caught, the call says so, and the part's counter
//    (arise_tick_stage_failures_total{part}) goes up once per call, other parts' not at all;
//  - over 1000 failing calls in a row the log carries one "[Combat] <part> failed: <what>" line, and with a hand-made
//    clock one more only after kLogEvery, saying how many it left out; each part has its own limit;
//  - a throw that is not a std::exception is caught too;
//  - a part that does not throw runs and is not counted; an injected fault runs ahead of the part and cuts it short.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/metrics/net/tick_stage_guard.h"
#include "features/metrics/data/server_metrics.h"

#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <cassert>
#include <chrono>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

using aoc::metrics::TickPart;
using aoc::metrics::TickStageGuard;
using namespace std::chrono_literals;

namespace {

uint64_t failures(TickPart part) {
    return aoc::metrics::g_metrics.tick_stage_failures[static_cast<size_t>(part)].load(std::memory_order_relaxed);
}

size_t count_of(const std::string& text, const std::string& what) {
    size_t n = 0;
    for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

}  // namespace

int main() {
    std::ostringstream log;
    auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(log);
    // Lines end in "\n" on every platform (the sink's default, SPDLOG_EOL, is "\r\n" on Windows).
    sink->set_formatter(std::make_unique<spdlog::pattern_formatter>("%v", spdlog::pattern_time_type::local, "\n"));
    spdlog::set_default_logger(std::make_shared<spdlog::logger>("test", sink));

    {   // a std::exception, 1000 times: caught every time, counted every time, logged once
        TickStageGuard guard;
        const auto before = failures(TickPart::Population);
        const auto others = failures(TickPart::Ai);
        size_t ran = 0;
        for (int i = 0; i < 1000; ++i) {
            const bool through = guard.run(TickPart::Population, [&] {
                ++ran;
                throw std::runtime_error("a placement with no blueprint");
            });
            assert(!through);
        }
        assert(ran == 1000);
        assert(failures(TickPart::Population) - before == 1000);
        assert(failures(TickPart::Ai) == others);
        sink->flush();
        assert(count_of(log.str(), "[Combat] ") == 1);
        assert(count_of(log.str(), "[Combat] population failed: a placement with no blueprint\n") == 1);
        std::cout << "  [ok] 1000 throws: 1000 counted, one log line\n";
    }

    {   // the limit on a hand-made clock, per part
        log.str("");
        TickStageGuard guard;
        const TickStageGuard::Clock::time_point t0 = TickStageGuard::Clock::now();
        guard.failed(TickPart::Movement, "first", t0);
        assert(guard.last_line(TickPart::Movement) == "movement failed: first");
        guard.failed(TickPart::Movement, "second", t0 + 1s);
        guard.failed(TickPart::Movement, "third", t0 + TickStageGuard::kLogEvery - 1ms);
        assert(guard.last_line(TickPart::Movement) == "movement failed: first");
        // Another part is not held back by this one's line.
        guard.failed(TickPart::Respawns, "its own", t0 + 1s);
        assert(guard.last_line(TickPart::Respawns) == "respawns failed: its own");
        guard.failed(TickPart::Movement, "fourth", t0 + TickStageGuard::kLogEvery);
        assert(guard.last_line(TickPart::Movement) ==
               "movement failed: fourth (2 more failures of this part since the last line)");
        guard.failed(TickPart::Movement, "fifth", t0 + TickStageGuard::kLogEvery + 1s);
        assert(guard.last_line(TickPart::Movement) ==
               "movement failed: fourth (2 more failures of this part since the last line)");
        sink->flush();
        assert(count_of(log.str(), "[Combat] movement failed: ") == 2);
        assert(count_of(log.str(), "[Combat] respawns failed: ") == 1);
        std::cout << "  [ok] one line per part every " << TickStageGuard::kLogEvery.count()
                  << " s, the ones left out counted into the next\n";
    }

    {   // not a std::exception
        log.str("");
        TickStageGuard guard;
        const auto before = failures(TickPart::Spawns);
        assert(!guard.run(TickPart::Spawns, [] { throw 42; }));
        assert(failures(TickPart::Spawns) - before == 1);
        assert(guard.last_line(TickPart::Spawns) ==
               "spawns failed: " + std::string(TickStageGuard::kNotStdException));
        sink->flush();
        assert(count_of(log.str(), "[Combat] spawns failed: an exception that is not a std::exception") == 1);
        std::cout << "  [ok] a throw that is not a std::exception is caught and counted\n";
    }

    {   // a part that runs through, and an injected fault
        TickStageGuard guard;
        const auto before = failures(TickPart::World);
        int ran = 0;
        assert(guard.run(TickPart::World, [&] { ++ran; }));
        assert(ran == 1 && failures(TickPart::World) == before);
        guard.inject_fault(TickPart::World, [] { throw std::logic_error("injected"); });
        assert(!guard.run(TickPart::World, [&] { ++ran; }));
        assert(ran == 1 && failures(TickPart::World) - before == 1);
        assert(guard.last_line(TickPart::World) == "world failed: injected");
        // Only that part.
        assert(guard.run(TickPart::Ai, [&] { ++ran; }) && ran == 2);
        guard.inject_fault(TickPart::World, {});
        assert(guard.run(TickPart::World, [&] { ++ran; }) && ran == 3);
        std::cout << "  [ok] a part that runs through is not counted; a fault runs ahead of its part only\n";
    }

    std::cout << "test_tick_stage_guard: all passed\n";
    return 0;
}
