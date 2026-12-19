// ReplayWindow (net/connection/udp_tunnel.h): RFC 6479 anti-replay over 2048 counters, check and commit apart.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <random>
#include <set>

#include "net/connection/udp_tunnel.h"

using aoc::net::ReplayWindow;
using Verdict = ReplayWindow::Verdict;

static Verdict accept(ReplayWindow& window, uint64_t counter) {
    const Verdict verdict = window.check(counter);
    if (verdict == Verdict::Ok) window.commit(counter);
    return verdict;
}

int main() {
    // Counter 0 is never sent: refused from the start.
    {
        ReplayWindow window;
        assert(window.check(0) == Verdict::Replayed);
        assert(window.check(1) == Verdict::Ok);
    }

    // Duplicate.
    {
        ReplayWindow window;
        assert(accept(window, 1) == Verdict::Ok);
        assert(accept(window, 1) == Verdict::Replayed);
        assert(accept(window, 2) == Verdict::Ok);
        assert(accept(window, 2) == Verdict::Replayed);
        assert(accept(window, 1) == Verdict::Replayed);
    }

    // Out of order, each once.
    {
        ReplayWindow window;
        assert(accept(window, 10) == Verdict::Ok);
        assert(accept(window, 7) == Verdict::Ok);
        assert(accept(window, 9) == Verdict::Ok);
        assert(accept(window, 8) == Verdict::Ok);
        for (uint64_t c : {7, 8, 9, 10}) assert(window.check(c) == Verdict::Replayed);
        assert(window.check(6) == Verdict::Ok);
        assert(window.top() == 10);
    }

    // The edge: top-2047 is the oldest accepted, top-2048 is too old.
    {
        ReplayWindow window;
        assert(accept(window, 5000) == Verdict::Ok);
        assert(window.check(5000 - 2047) == Verdict::Ok);
        assert(window.check(5000 - 2048) == Verdict::TooOld);
        assert(accept(window, 5000 - 2047) == Verdict::Ok);
        assert(accept(window, 5000 - 2047) == Verdict::Replayed);
        // The edge moves with the top: 2953 (accepted above) falls out as 5001 arrives.
        assert(accept(window, 5001) == Verdict::Ok);
        assert(window.check(5000 - 2047) == Verdict::TooOld);
        assert(window.check(5001 - 2047) == Verdict::Ok);  // 2954
    }
    // The same edge at a word boundary of the 33-word ring (top % 64 == 0, 63 and 1).
    for (uint64_t top : {6400ull, 6399ull, 6401ull}) {
        ReplayWindow window;
        assert(accept(window, top) == Verdict::Ok);
        assert(accept(window, top - 2047) == Verdict::Ok);
        assert(window.check(top - 2048) == Verdict::TooOld);
        assert(window.check(top - 2047) == Verdict::Replayed);
        assert(window.check(top - 2046) == Verdict::Ok);
    }

    // A jump of 1e6 forgets everything before the window and clears the ring.
    {
        ReplayWindow window;
        for (uint64_t c = 1; c <= 100; ++c) assert(accept(window, c) == Verdict::Ok);
        assert(accept(window, 1000000) == Verdict::Ok);
        for (uint64_t c = 1; c <= 100; ++c) assert(window.check(c) == Verdict::TooOld);
        // Everything in the new window is fresh, including positions that alias the old bits.
        for (uint64_t c = 1000000 - 2047; c < 1000000; ++c) assert(window.check(c) == Verdict::Ok);
        assert(window.check(1000000) == Verdict::Replayed);
    }

    // Wrap: a long in-order run goes round the ring many times; the last 2048 are replays, nothing older is accepted.
    {
        ReplayWindow window;
        for (uint64_t c = 1; c <= 20000; ++c) assert(accept(window, c) == Verdict::Ok);
        for (uint64_t c = 20000 - 2047; c <= 20000; ++c) assert(window.check(c) == Verdict::Replayed);
        for (uint64_t c = 1; c < 20000 - 2047; c += 97) assert(window.check(c) == Verdict::TooOld);
        assert(window.check(20001) == Verdict::Ok);
    }
    // Wrap with gaps: skipping every other counter leaves the skipped ones acceptable until they age out.
    {
        ReplayWindow window;
        for (uint64_t c = 2; c <= 10000; c += 2) assert(accept(window, c) == Verdict::Ok);
        for (uint64_t c = 10000 - 2047; c < 10000; c += 2) assert(accept(window, c) == Verdict::Ok);   // odd, in window
        for (uint64_t c = 10000 - 2047; c < 10000; ++c) assert(window.check(c) == Verdict::Replayed);
    }

    // check without commit changes nothing, however often it is asked: a forged datagram never moves the window.
    {
        ReplayWindow window;
        assert(accept(window, 100) == Verdict::Ok);
        for (int i = 0; i < 10; ++i) assert(window.check(5000000) == Verdict::Ok);
        assert(window.top() == 100);
        assert(window.check(100) == Verdict::Replayed);
        assert(window.check(99) == Verdict::Ok);
        assert(accept(window, 101) == Verdict::Ok);
    }

    // commit tells whether the counter is the newest so far.
    {
        ReplayWindow window;
        assert(window.commit(5));
        assert(!window.commit(3));
        assert(window.commit(6));
        assert(!window.commit(6));
        assert(window.commit(3000));
        assert(!window.commit(3000 - 2048));  // too old to record: ignored, not a wrap-around write
        assert(window.check(3000 - 2048) == Verdict::TooOld);
        assert(window.check(3001) == Verdict::Ok);
    }

    // The top of the range.
    {
        ReplayWindow window;
        assert(accept(window, UINT64_MAX) == Verdict::Ok);
        assert(accept(window, UINT64_MAX) == Verdict::Replayed);
        assert(window.check(UINT64_MAX - 2047) == Verdict::Ok);
        assert(window.check(UINT64_MAX - 2048) == Verdict::TooOld);
        assert(accept(window, UINT64_MAX - 1) == Verdict::Ok);
        assert(accept(window, 1) == Verdict::TooOld);
        assert(window.check(0) == Verdict::TooOld);
    }
    {
        ReplayWindow window;
        assert(accept(window, UINT64_MAX - 64) == Verdict::Ok);
        assert(accept(window, UINT64_MAX) == Verdict::Ok);
        assert(window.check(UINT64_MAX - 64) == Verdict::Replayed);
        assert(window.check(UINT64_MAX - 63) == Verdict::Ok);
    }

    // reset forgets everything.
    {
        ReplayWindow window;
        accept(window, 50);
        window.reset();
        assert(window.top() == 0 && window.check(50) == Verdict::Ok && window.check(0) == Verdict::Replayed);
    }

    // Against a model: a std::set and the top, over random counters with small steps, big jumps and replays.
    {
        std::mt19937_64 rng(0x6479);
        ReplayWindow window;
        std::set<uint64_t> seen{0};
        uint64_t top = 0;
        for (int i = 0; i < 400000; ++i) {
            uint64_t counter;
            switch (rng() % 4) {
                case 0: counter = top + 1 + rng() % 8; break;                    // forward
                case 1: counter = top > 3000 ? top - rng() % 3000 : rng() % 64; break;  // around the edge
                case 2: counter = top + rng() % 5000; break;                     // sometimes a jump
                default: counter = rng() % 4 == 0 ? rng() : top - rng() % 40 * (top > 40); break;
            }
            Verdict expected;
            if (counter > top) expected = Verdict::Ok;
            else if (top - counter >= 2048) expected = Verdict::TooOld;
            else expected = seen.count(counter) ? Verdict::Replayed : Verdict::Ok;
            assert(window.check(counter) == expected);
            if (expected == Verdict::Ok) {
                assert(window.commit(counter) == (counter > top));
                seen.insert(counter);
                top = std::max(top, counter);
                if (seen.size() > 5000)  // keep the model small: forget what the window cannot see
                    seen.erase(seen.begin(), seen.lower_bound(top > 2048 ? top - 2048 : 0));
            }
            if (top > (1ull << 62)) { window.reset(); seen = {0}; top = 0; }
        }
    }
    std::cout << "test_replay_window: ok\n";
}
