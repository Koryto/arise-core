#pragma once

#include "net/rpc/net_function_table.h"
#include <cstdint>
#include <iterator>
#include <string_view>

namespace aoc::protocol::emit {

namespace detail {
// CL439850 FunctionsInfo.json -> net_function_table.inc:88-997. The anchored
// controller base is 117 (docs/classnetcache-field-index.md); source line
// numbers in the generated table are not FieldNetIndex values.
consteval uint32_t node_relic_rpc_field(std::string_view name) {
    const auto& functions = aoc::net::rpc::generated::kAoCPlayerControllerFunctions;
    for (size_t i = 0; i < std::size(functions); ++i) {
        if (name == functions[i].name && functions[i].net_server && functions[i].net_reliable)
            return aoc::net::rpc::generated::kAoCPlayerControllerBase + static_cast<uint32_t>(i);
    }
    throw "Node relic RPC is absent from the reliable controller server functions";
}
}

struct NodeRelicRpcFields {
    static constexpr uint32_t kTakeNodeRelicActionField = detail::node_relic_rpc_field("ServerTakeNodeRelicAction");
    static constexpr uint32_t kGMAddActiveRelicSlotsField = detail::node_relic_rpc_field("ServerGMAddActiveRelicSlotsToNode");
    static constexpr uint32_t kGMGiveNodeARelicField = detail::node_relic_rpc_field("ServerGMGiveNodeARelic");
    static constexpr uint32_t kGMRemoveAllRelicsField = detail::node_relic_rpc_field("ServerGMRemoveAllRelicsFromNode");
    static constexpr uint32_t kGMRemoveRelicTypeField = detail::node_relic_rpc_field("ServerGMRemoveRelicTypeFromNode");
    static constexpr uint32_t kGMRequestSpawnRelicOrCrateField = detail::node_relic_rpc_field("ServerGMRequestSpawnRelicOrCrate");

    static constexpr bool handles(uint32_t field) {
        return field == kTakeNodeRelicActionField || field == kGMAddActiveRelicSlotsField ||
               field == kGMGiveNodeARelicField || field == kGMRemoveAllRelicsField ||
               field == kGMRemoveRelicTypeField || field == kGMRequestSpawnRelicOrCrateField;
    }
};

}
