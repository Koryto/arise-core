#pragma once
// One info line per RELIABLE bunch sent, and one per loss report received,
// gated on `AOC_RELIABLE_TRACE` (default off) -- for lining up a channel's
// outgoing chSeq sequence against a hole a client log shows late or never
// (docs/open-defects.md "Hunting: a wild-creature grant reaches the bag only
// after a relog", docs/wire-format.md §18).
//
// `enabled()` reads the switch once and caches a plain bool, the same shape
// as `WireJournal::enabled()` (net/connection/wire_journal.h): every call
// site pays one memory read when the switch is off, no string building, no
// dev_settings lookup.
#include "config/dev_settings.h"

#include <chrono>
#include <cstdint>

namespace aoc::net::reliable_trace {

inline bool enabled() {
    static const bool value = aoc::config::dev_settings::flag("AOC_RELIABLE_TRACE");
    return value;
}

/// Monotonic milliseconds, so a traced send lines up against the client's
/// own log timestamps without depending on wall-clock sync.
inline int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace aoc::net::reliable_trace
