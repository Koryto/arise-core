#pragma once

#include <cstdint>
#include <map>

namespace aoc::combat {

struct ZoneActorReceipt {
    uint64_t ticket = 0;
    uint64_t instance = 0;
    uint32_t channel = 0;
    uint64_t actor = 0;
};

// The caller holds the connection lock after the actor open has finished.
// A completed open belongs only to the session and channel that queued it.
bool remember_zone_actor(const ZoneActorReceipt& completed, uint64_t current_ticket,
                         bool connected, const std::map<uint64_t, uint32_t>& shown,
                         std::map<uint64_t, uint64_t>& opened);

}  // namespace aoc::combat
