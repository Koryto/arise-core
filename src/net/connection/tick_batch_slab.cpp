#include "net/connection/tick_batch_slab.h"

#include "net/connection/outgoing_packet.h"

#include <memory>

namespace aoc::net {

TickBatchSlab::~TickBatchSlab() {
    if (storage_) {
        std::allocator<OutgoingPacketBuilder>{}.deallocate(storage_, capacity_);
        storage_ = nullptr;
        capacity_ = 0;
    }
}

TickBatchSlab& TickBatchSlab::thread_local_instance() {
    thread_local TickBatchSlab instance;
    return instance;
}

OutgoingPacketBuilder* TickBatchSlab::acquire(size_t count) {
    if (count == 0) return nullptr;
    // Nested scope on the same thread or huge one-off burst: fall back to a
    // dedicated heap allocation so active pointers remain stable and retained
    // memory stays bounded.
    if (in_use_ || count > kMaxRetainedSlots) {
        return std::allocator<OutgoingPacketBuilder>{}.allocate(count);
    }
    if (count > capacity_) {
        std::allocator<OutgoingPacketBuilder> alloc;
        OutgoingPacketBuilder* grown = alloc.allocate(count);
        if (storage_) alloc.deallocate(storage_, capacity_);
        storage_ = grown;
        capacity_ = count;
    }
    in_use_ = true;
    return storage_;
}

void TickBatchSlab::release(OutgoingPacketBuilder* ptr, size_t count) {
    if (!ptr) return;
    if (ptr == storage_) {
        in_use_ = false;
        return;
    }
    std::allocator<OutgoingPacketBuilder>{}.deallocate(ptr, count);
}

} // namespace aoc::net
