#pragma once
#include <array>
#include <cstdint>
#include "protocol/wire/ue5_primitives.h"

namespace aoc::wire {
// CL439850, live connection flag0: one presence bit, then the raw GUID.
// ReceivePropertiesForRPC protocol-ref -> NetSerializeItem protocol-ref
// -> InternalLoadObject protocol-ref -> GUID serializer protocol-ref.
inline constexpr size_t client_restart_parameter_bits = 129;
std::array<uint8_t, 17> client_restart_parameters(
    uint64_t object_id, uint32_t server_id, uint32_t randomizer);
}