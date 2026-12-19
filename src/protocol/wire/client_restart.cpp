// Holds the bodies moved out of client_restart.h.
// The header's own comment above client_restart_parameters explains the thing.
#include "protocol/wire/client_restart.h"

#include <array>
#include <cstdint>

namespace aoc::wire {

std::array<uint8_t, 17> client_restart_parameters(
    uint64_t object_id, uint32_t server_id, uint32_t randomizer) {
    std::array<uint8_t, 17> bytes{};
    size_t bit = 0;
    ue5::write_bits(bytes.data(), bytes.size(), bit, 1, 1);
    ue5::write_bits(bytes.data(), bytes.size(), bit, uint32_t(object_id), 32);
    ue5::write_bits(bytes.data(), bytes.size(), bit, uint32_t(object_id >> 32), 32);
    ue5::write_bits(bytes.data(), bytes.size(), bit, server_id, 32);
    ue5::write_bits(bytes.data(), bytes.size(), bit, randomizer, 32);
    return bytes;
}

}  // namespace aoc::wire
