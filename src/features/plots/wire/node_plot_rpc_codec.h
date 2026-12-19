#pragma once
// The three plot-mutating RPCs a mayor's client sends: ServerPurchaseServiceBuilding,
// ServerPurchaseExpansion, ServerCommenceDemolition (protocol notes,
// "The three building RPCs"). All three are server-bound only -- none has a
// client-bound answer of its own; retail's own reply is an unrelated
// NodeLayoutReplicator reopen the plot's node channel sends independently
// (same doc, "Retail's answer"), which is why this file has no writer.
//
// Every parameter follows RpcParameterReader's convention
// (rpc_parameters.h:103-121, live against the client's own
// FRepLayout::ReceivePropertiesForRPC, protocol notes):
// an int64 is a written bit plus 64 value bits, a default/zero int64 the
// single written bit 0; a bool is always one value bit with no written bit
// of its own. Four captured payloads (two full-length RPCs, one truncated
// slot, one demolition) are held bit for bit in
// src/tests/test_node_plot_rpc_codec.cpp.
#include "protocol/emit/rpc_parameters.h"
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

// ServerPurchaseServiceBuilding's five parameters, declaration order
// (GameSystemsPlugin_parameters.hpp:18714-18723).
struct PurchaseServiceBuilding {
    int64_t node = 0;
    int64_t plot = 0;
    int64_t building = 0;
    bool free = false;
    bool skip_player_phase = false;
};

// ServerPurchaseExpansion's five parameters, declaration order
// (GameSystemsPlugin_parameters.hpp:18691-18700) -- the two bools come in
// the opposite order from PurchaseServiceBuilding's: bSkipPlayerPhase then
// bFree here, bFree then bSkipPlayerPhase there. Easy to miss, wrong in
// exactly the way that costs nothing to compile and everything to test.
struct PurchaseExpansion {
    int64_t node = 0;
    int64_t plot = 0;
    int64_t rank = 0;
    bool skip_player_phase = false;
    bool free = false;
};

// ServerCommenceDemolition's one parameter
// (GameSystemsPlugin_parameters.hpp:16134-16139).
struct CommenceDemolition {
    int64_t plot = 0;
};

class NodePlotRpcCodec {
public:
    // AoCPlayerController.ServerPurchaseServiceBuilding / .ServerPurchaseExpansion
    // / .ServerCommenceDemolition, all in kAoCPlayerControllerFunctions (base
    // 117, net_function_table.inc:88-89): ServerCommenceDemolition is that
    // array's 325th entry (0-indexed 324, 117+324=441, net_function_table.inc:414);
    // ServerPurchaseExpansion is its 633rd (0-indexed 632, 117+632=749, :722);
    // ServerPurchaseServiceBuilding is its 635th (0-indexed 634, 117+634=751,
    // :724). All three are net_server (client to server) and net_reliable.
    static constexpr uint32_t kPurchaseServiceBuildingField = 751;
    static constexpr uint32_t kPurchaseExpansionField = 749;
    static constexpr uint32_t kCommenceDemolitionField = 441;

    // Whether `field` is one of this codec's three RPCs, so a dispatcher
    // checks one thing instead of three literals.
    static bool handles(uint32_t field) {
        return field == kPurchaseServiceBuildingField || field == kPurchaseExpansionField
            || field == kCommenceDemolitionField;
    }

    // Must never throw: dispatch runs under client_mu_ in the receive parser
    // (the inbound content-block parsing in game_server_inbound.inl), the same contract as
    // NodeSummaryCodec::requested_node (node_summary_codec.h:83-91). Only a
    // truncated/malformed payload is nullopt -- an omitted (still-default)
    // int64 parameter is a real, zero answer.
    static std::optional<PurchaseServiceBuilding> read_purchase_service_building(
            const uint8_t* data, size_t bit_count, size_t pos);

    static std::optional<PurchaseExpansion> read_purchase_expansion(
            const uint8_t* data, size_t bit_count, size_t pos);

    static std::optional<CommenceDemolition> read_commence_demolition(
            const uint8_t* data, size_t bit_count, size_t pos);
};
}
