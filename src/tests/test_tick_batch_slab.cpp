// Unit tests for TickBatchSlab (net/connection/tick_batch_slab.h):
// verifies slab reuse across ticks, capacity growth, nested fallback allocation,
// burst cap (> kMaxRetainedSlots), and clean release without leaks.
#include "net/connection/outgoing_packet.h"
#include "net/connection/tick_batch_slab.h"

#include <cstdio>
#undef NDEBUG
#include <cassert>

using aoc::net::OutgoingPacketBuilder;
using aoc::net::TickBatchSlab;

int main() {
    TickBatchSlab slab;

    // 1. Zero count returns nullptr and does not mark slab in use.
    assert(slab.acquire(0) == nullptr);
    assert(!slab.in_use());
    assert(slab.retained_capacity() == 0);

    // 2. First acquire allocates; release retains capacity; second acquire reuses same pointer.
    OutgoingPacketBuilder* first = slab.acquire(32);
    assert(first != nullptr);
    assert(slab.in_use());
    assert(slab.retained_capacity() == 32);

    // 3. Nested acquire while in_use falls back to a distinct heap allocation.
    OutgoingPacketBuilder* nested = slab.acquire(8);
    assert(nested != nullptr);
    assert(nested != first);
    assert(slab.in_use());
    assert(slab.retained_capacity() == 32);

    // Releasing nested allocation leaves primary slab still in use.
    slab.release(nested, 8);
    assert(slab.in_use());

    // Releasing primary slab returns it to idle with capacity preserved.
    slab.release(first, 32);
    assert(!slab.in_use());
    assert(slab.retained_capacity() == 32);

    // Re-acquiring <= capacity reuses the exact same slab address.
    OutgoingPacketBuilder* reused = slab.acquire(24);
    assert(reused == first);
    assert(slab.in_use());
    slab.release(reused, 24);
    assert(!slab.in_use());

    // 4. Growing past retained capacity updates retained_capacity and stays reusable.
    OutgoingPacketBuilder* grown = slab.acquire(64);
    assert(grown != nullptr);
    assert(slab.retained_capacity() == 64);
    slab.release(grown, 64);
    assert(!slab.in_use());
    assert(slab.acquire(64) == grown);
    slab.release(grown, 64);

    // 5. Bursts above kMaxRetainedSlots fall back cleanly without inflating retained_capacity.
    const size_t burst = TickBatchSlab::kMaxRetainedSlots + 1;
    OutgoingPacketBuilder* huge = slab.acquire(burst);
    assert(huge != nullptr);
    assert(huge != grown);
    assert(!slab.in_use());
    assert(slab.retained_capacity() == 64);
    slab.release(huge, burst);

    std::printf("  [ok] TickBatchSlab reuse, growth, nesting fallback, and burst cap verified\n");
    return 0;
}
