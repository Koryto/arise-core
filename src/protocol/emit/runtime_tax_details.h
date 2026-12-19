#pragma once
// FRuntimeTaxDetails (client type layout), the one tax struct the server holds: what a
// station's 192 ClientOpenCraftingStationUI sends (GameSystemsPlugin_parameters.hpp:10003-10009), what a 238
// ClientReceiveTaxDetails sends (:10441-10448), what a fee is charged by (CraftingCodec::unit_fee) and what a
// node's tax table answers (NodeTaxTable::effective).
//
// The 192 flattens it to 162 bits, members in the SDK's order and the bools one bit each (held bit for bit by
// test_crafting_codec and test_crafting_station_codec, docs/plot-actors.md:382-389); the 238 writes the same leaves
// (node_tax_codec.h; no 238 is in a capture, docs/node-taxes.md:161):
//
//   [i64 TaxDetailRecordId][i32 FlatRateAmount][f32 TaxPercent][f32 OwningNodeTaxPercent]
//   [bIsUnlocked 1 bit][bUseOverride 1 bit]
//
// The 259 and 918 carry the same members in an archive, the bools as 32 bits (NodeTaxEntry, node_tax_codec.h): that
// is a different writer.
#include "protocol/emit/bunch_writer.h"

#include <cstdint>

namespace aoc::protocol::emit {

// Every member is ZeroConstructor in the SDK (structs.hpp:20382-20387), so a default struct is all zero, the bools
// too: a sender that wants retail's unlocked, overriding row sets both itself. The percentages are kept as the float
// the wire carries.
struct RuntimeTaxDetails {
    int64_t record = 0;                 // TaxDetailRecordId, +0x0
    int32_t flat_rate = 0;              // FlatRateAmount, +0x8
    float tax_percent = 0;              // TaxPercent, +0xC
    float owning_node_tax_percent = 0;  // OwningNodeTaxPercent, +0x10
    bool unlocked = false;              // bIsUnlocked, +0x14
    bool use_override = false;          // bUseOverride, +0x15
};

// The leaves of a FRuntimeTaxDetails, 162 bits, written after the parameter's own presence bit (the 192 and the 238
// both write one before them).
void write_runtime_tax_details(BunchWriter& out, const RuntimeTaxDetails& tax);

}  // namespace aoc::protocol::emit
