#pragma once
// The one clock everything that holds or reads a status effect's time goes by: the effect engine's own reads
// (net/effect_engine.h, an entry point without a `now` of its own, the defaulted `now` arguments, its `started_`), a
// character's snapshot of its ability effects (world/character.h), and the character world's "already over" check
// (net/character/character_effect_world.cpp). `std::chrono::steady_clock` unless a test handed `set` another source.
//
// One source so a test can hold the time still. Each of those used to read `steady_clock::now()` for itself, and the
// real time between two reads -- a loaded CI runner, a log line flushed to a slow pipe -- shaved seconds off what a
// test expected: test_effect_engine read Status_Chilled's 10.5 s extension as 10.43 (pipelines 706, 731, 1727), and
// under load on the Windows runner one run in ten died in some such assert (2026-10-22). The server never calls
// `set`; the game thread is the only reader.
#include <chrono>

namespace aoc::world {

struct EffectClock {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point now() { return source_ ? source_() : Clock::now(); }
    /// A test seam: `nullptr` puts the steady clock back.
    static void set(Clock::time_point (*source)()) { source_ = source; }
private:
    inline static Clock::time_point (*source_)() = nullptr;
};

}  // namespace aoc::world
