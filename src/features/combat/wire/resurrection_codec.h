#pragma once
// The controller's resurrection prompt and its one-bit response. Signatures:
// GameSystemsPlugin_parameters.hpp:10173,18669. FGuid uses the established
// RPC parameter format (docs/rpc-parameter-wire.md and player-trade.md).
#include "protocol/emit/bunch_writer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

class ResurrectionCodec {
public:
    // net/rpc/net_function_table.inc:185,720, controller base117.
    static constexpr uint32_t kClientPrompt = 212;
    static constexpr uint32_t kServerResponse = 747;
    static BunchWriter prompt(const std::array<uint32_t, 4>& caster_guid);
    static std::optional<bool> response(const uint8_t* data, size_t end_bits, size_t start);
};

}  // namespace aoc::protocol::emit
