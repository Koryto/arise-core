// The console's quiet tags (config/quiet_log_tags.h, AOC_LOG_QUIET_TAGS): which lines stay off stdout, and that the
// wrapped sink keeps the logger's pattern.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "config/quiet_log_tags.h"

#include <spdlog/logger.h>
#include <spdlog/sinks/ostream_sink.h>

#include <cassert>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>

using aoc::config::parse_quiet_tags;
using aoc::config::quiet_line;
using aoc::config::QuietTagsSink;
namespace level = spdlog::level;

int main() {
    // Parsing: commas, spaces and brackets around a name, empty names dropped; empty text is no tag.
    assert((parse_quiet_tags("Combat, [Event],Timing,,C>S-RPC ") ==
            std::vector<std::string>{"Combat", "Event", "Timing", "C>S-RPC"}));
    assert(parse_quiet_tags("").empty());
    assert(parse_quiet_tags(" , ,").empty());

    const auto tags = parse_quiet_tags("Combat,Event");
    // Info and debug of a quiet tag stay off; a warning or worse always passes.
    assert(quiet_line(level::info, "[Combat] Hit confirmation for X sent", tags));
    assert(quiet_line(level::debug, "[Event] {\"t\":1.0}", tags));
    assert(!quiet_line(level::warn, "[Combat] the combat loop fell behind", tags));
    assert(!quiet_line(level::err, "[Event] broken", tags));
    // Only the first bracketed word counts, whole: another tag, a prefix of one, no tag or an unclosed bracket all pass.
    assert(!quiet_line(level::info, "[Tick] a combat pass took 40 ms", tags));
    assert(!quiet_line(level::info, "[Comba] x", tags));
    assert(!quiet_line(level::info, "[CombatX] x", tags));
    assert(!quiet_line(level::info, "Log: stdout only [Combat]", tags));
    assert(!quiet_line(level::info, "[Combat unclosed", tags));
    assert(!quiet_line(level::info, "", tags));
    assert(!quiet_line(level::info, "[Combat] x", {}));

    // The sink: quiet lines never reach the inner sink, the rest arrive in the logger's pattern.
    std::ostringstream out;
    auto inner = std::make_shared<spdlog::sinks::ostream_sink_st>(out);
    spdlog::logger logger("t", std::make_shared<QuietTagsSink>(inner, tags));
    logger.set_level(level::trace);
    logger.set_pattern("[%l] %v");
    logger.info("[Combat] {} hits", "Bonebinder");
    logger.info("[Population] {} respawns", 18);
    logger.warn("[Combat] fell behind");
    logger.debug("[Event] {{}}");
    logger.flush();
    assert(out.str() == "[info] [Population] 18 respawns\n[warning] [Combat] fell behind\n");

    std::cout << "test_quiet_log_tags: all passed\n";
    return 0;
}
