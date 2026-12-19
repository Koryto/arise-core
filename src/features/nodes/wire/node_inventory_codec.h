#pragma once
// ServerRequestNodeInventoryData / ClientSendNodeInventoryData: the Buildings
// tab's per-node commodity stockpile and copper (protocol notes,
// "Buildings tab"). The reply's own NetSerialize is protocol-ref
// (protocol notes) -- a plain int64 (Node), a container at
// +0x08 (the commodity entries), and a trailing int64 at +0x58 (Copper); a
// different function at the neighbouring address protocol-ref is
// `FEssentialCitizenshipWindowData::NetSerialize`, unrelated to this reply,
// specced by citizenship_window_codec.h instead. The container's per-element
// shape and both fields around it are what `re-mayor-ui/inv256.py` decoded
// against two retail replies on the same node
// (`aoc_cleric_mayor_empty_slot_bui_20260207_235909.pcap`, frames 244 and
// 1159): 21 entries each, sorted by ascending CommodityDef guid, and present
// on the wire whether or not two different CommodityDefs alias the same
// produced item (protocol notes's own finding).
//
// A building's purchase cost (751) is BuildingRecord::NodeConstructionCostId
// -> ResourceCost (design/resource-costs.json), and NodeInventoryEntry::
// commodity_def's own record lives in design/commodity-defs.json
// (design generator node-costs) -- neither is read by this codec itself,
// which only encodes/decodes the wire shape, but NodeLayoutCatalog reads
// both (resource_cost(), commodity_defs()) and NodePlots::purchase_building
// spends the cost, debiting the node's own per-item inventory that
// NodePlots::inventory_reply answers this reply (805/256) with
// (protocol notes, "Buildings tab"). 749's own cost is the
// expansion rank's FSkillCost (design/skill-trees.json cost_commodities /
// cost_currencies), which NodePlots::purchase_expansion spends the same way;
// 441 was never priced to begin with and stays free.
#include "protocol/emit/rpc_parameters.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

// One TArray element of the Commodities map: a CommodityDef guid
// (design/commodity-defs.json) and how many of it the node holds.
struct NodeInventoryEntry {
    int64_t commodity_def = 0;
    int32_t quantity = 0;
};

// The whole ClientSendNodeInventoryData reply.
struct NodeInventoryData {
    int64_t node = 0;
    std::vector<NodeInventoryEntry> commodities;
    int64_t copper = 0;
};

class NodeInventoryCodec {
public:
    // AoCPlayerController.ServerRequestNodeInventoryData / .ClientSendNodeInventoryData,
    // both in kAoCPlayerControllerFunctions (base 117, net_function_table.inc:89,
    // the same array NodeSummaryCodec/NodePlotRpcCodec read): :778 is that
    // array's 689th entry (0-indexed 688, 117+688=805); :229 is its 140th
    // (0-indexed 139, 117+139=256). Both are net_reliable.
    static constexpr uint32_t kRequestField = 805;
    static constexpr uint32_t kReplyField = 256;

    // Each commodity entry costs 64 (guid) + 32 (quantity) = 96 bits on the
    // wire -- the divisor `decode` bounds an untrusted count against before
    // it reserves anything (protocol notes; 2177 = 161 header
    // bits + 96*21 against both retail replies).
    static constexpr size_t kEntryBits = 96;

    // [1 structure bit][u64 Node][i32 count]{u64 CommodityDef, i32 Quantity}
    // * count [i64 Copper] -- bit-exact against both retail replies (empty_slot_bui
    // f244 and f1159, src/protocol/tools/captured_node_inventory_{f244,f1159}.*).
    // An empty Commodities array is still 161 bits (1 + 64 + 32 + 64): the
    // count is written even when it is zero, there is no separate present
    // bit for the array itself (rpc_parameters.h: a present bit only ever
    // guards a top-level RPC parameter, never one of a struct's own fields).
    static BunchWriter encode(const NodeInventoryData& inventory);

    // Must never throw: dispatch runs under client_mu_ in the receive parser
    // (game_server_inbound.inl:245-251), the same contract as
    // NodeSummaryCodec::requested_node. The structure bit clear is a real,
    // all-default answer (node 0, no commodities, no copper), matching how
    // every other RPC parameter here treats "not written"; only a truncated
    // payload or a count the remaining bits cannot possibly hold is nullopt.
    static std::optional<NodeInventoryData> decode(const uint8_t* data, size_t bit_count, size_t pos);
};
}
