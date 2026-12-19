#pragma once
// ============================================================================
//  net/connection/tick_batch_slab.h
//
//  Reusable raw-memory slab for `TickBatchScope`'s contiguous
//  `OutgoingPacketBuilder` array.
//
//  Why: `TickBatchScope` opens once per 60 Hz combat tick and holds one
//  ~4.1 KB `OutgoingPacketBuilder` per connected post-bootstrap client
//  (~611 KB at 147 players, ~2.5 MB at 600 players). Allocating and freeing
//  that slab on every tick caused 36-150 MB/s of allocator churn on the
//  combat thread. Reusing one thread-local slab eliminates per-tick
//  allocation while keeping `TickBatchScope`'s API and nesting semantics
//  unchanged (nested scopes fall back to direct allocation).
// ============================================================================
#include <cstddef>

namespace aoc::net {

class OutgoingPacketBuilder;

class TickBatchSlab {
public:
    // Upper bound on retained slot count between ticks (~8.5 MB at 2048 slots);
    // larger one-off bursts still work and release back to heap on completion.
    static constexpr size_t kMaxRetainedSlots = 2048;

    TickBatchSlab() = default;
    ~TickBatchSlab();

    TickBatchSlab(const TickBatchSlab&) = delete;
    TickBatchSlab& operator=(const TickBatchSlab&) = delete;
    TickBatchSlab(TickBatchSlab&&) = delete;
    TickBatchSlab& operator=(TickBatchSlab&&) = delete;

    // Returns the calling thread's reusable slab instance.
    static TickBatchSlab& thread_local_instance();

    // Acquires uninitialized storage suitably aligned for `count`
    // `OutgoingPacketBuilder` objects. Must be paired with `release(ptr, count)`.
    OutgoingPacketBuilder* acquire(size_t count);

    // Returns storage obtained from `acquire(count)`. All objects constructed
    // in `[ptr, ptr + count)` must already be destroyed.
    void release(OutgoingPacketBuilder* ptr, size_t count);

    size_t retained_capacity() const { return capacity_; }
    bool in_use() const { return in_use_; }

private:
    OutgoingPacketBuilder* storage_ = nullptr;
    size_t capacity_ = 0;
    bool in_use_ = false;
};

} // namespace aoc::net
