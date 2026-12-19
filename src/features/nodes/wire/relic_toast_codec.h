#pragma once
// Reliable client RPCs on AAoCPlayerController that drive the client's relic
// spawn and caravan-pickup toasts:
//   - ClientShowRelicPickedUpByCaravanToast(int64 ZOIRecordId, int64 POIRecordId, int64 RelicRecordId)
//   - ClientShowRelicSpawnToast(int64 ZOIRecordId, int64 POIRecordId, int64 RelicRecordId)
// Cited from:
//   - client type layout
//   - client type layout
//   - src/net/rpc/net_function_table.inc:249-250 (anchored at kAoCPlayerControllerBase = 117)

#include "net/rpc/net_function_table.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>

namespace aoc::protocol::emit {

namespace detail {
consteval uint32_t node_relic_client_rpc_field(std::string_view name) {
    const auto& functions = aoc::net::rpc::generated::kAoCPlayerControllerFunctions;
    for (size_t i = 0; i < std::size(functions); ++i) {
        if (name == functions[i].name && !functions[i].net_server && functions[i].net_reliable)
            return aoc::net::rpc::generated::kAoCPlayerControllerBase + static_cast<uint32_t>(i);
    }
    throw "Node relic client toast RPC is absent from the reliable controller client functions";
}
}  // namespace detail

struct RelicToastParams {
    int64_t zoi_record_id = 0;
    int64_t poi_record_id = 0;
    int64_t relic_record_id = 0;

    bool operator==(const RelicToastParams&) const = default;
};

class RelicToastCodec {
public:
    static constexpr uint32_t kClientShowRelicPickedUpByCaravanToastField =
        detail::node_relic_client_rpc_field("ClientShowRelicPickedUpByCaravanToast");
    static constexpr uint32_t kClientShowRelicSpawnToastField =
        detail::node_relic_client_rpc_field("ClientShowRelicSpawnToast");

    static_assert(kClientShowRelicPickedUpByCaravanToastField == 276);
    static_assert(kClientShowRelicSpawnToastField == 277);

    // Writes the three int64 parameters in declaration order, omitting any parameter
    // that holds its default zero value (rpc_parameters.h:9-10, protocol-ref).
    static BunchWriter encode(const RelicToastParams& params);

    // Reads the three int64 parameters back from bit `position` through `bit_count`.
    static std::optional<RelicToastParams> decode(const uint8_t* data, size_t bit_count, size_t position);
};

}  // namespace aoc::protocol::emit
