#pragma once
// A node's tax table: ServerGetNodeTaxTable (530) asks for it, ClientSetNodeTaxTable
// (259) answers with it, ServerSetTaxOverride (918) edits it; retail answers a 918
// with a NODE/TaxRatesUpdated callout on field 115 and does not re-send the 259
// (docs/node-taxes.md, from aoc_cleric_mayor_taxes_20260206_173840.pcap).
//
// The 918 and 259 parameter is one FNodeTaxDetails (GameSystemsPlugin_parameters.hpp:
// 20160, :10661; client type layout: NodeGuid + a
// TMap<FString, FRuntimeTaxDetails>). Its wire shape is the archive form, measured
// bit-exact on 119 918s and five 259s (rest 0 on every one):
//   [1 structure bit][u64 NodeGuid][i32 Count]
//   Count x { FString TaxTag, i64 TaxDetailRecordId, i32 FlatRateAmount,
//             f32 TaxPercent, f32 OwningNodeTaxPercent, u32 bIsUnlocked, u32 bUseOverride }
// Bools are 32 bits here; the 192's flattened FRuntimeTaxDetails writes them as one
// bit (runtime_tax_details.h). Fixtures: src/protocol/tools/captured_tax_*.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/runtime_tax_details.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::protocol::emit {

// One row of FNodeTaxDetails::NodeTaxTable: the map key and its FRuntimeTaxDetails.
struct NodeTaxEntry {
    std::string tag;
    int64_t record_id = 0;
    int32_t flat = 0;
    float tax_percent = 0;
    float owning_percent = 0;
    bool unlocked = false;
    bool use_override = false;
};

struct NodeTaxDetails {
    int64_t node = 0;
    std::vector<NodeTaxEntry> entries;
};

struct TaxDetailsRequest {
    int64_t node = 0;
    int64_t record = 0;
    uint8_t interaction = 0;
};

class NodeTaxCodec {
public:
    // net_function_table.inc row + 27: ServerGetNodeTaxTable :503, ClientSetNodeTaxTable
    // :232, ServerSetTaxOverride :891; the captured field indices agree
    // (captured_tax_*.json "rpc_field").
    static constexpr uint32_t kRequestField = 530;
    static constexpr uint32_t kReplyField = 259;
    static constexpr uint32_t kSetOverrideField = 918;
    static constexpr uint32_t kDetailsRequestField = 535;
    static constexpr uint32_t kDetailsReplyField = 238;

    // Bounds for an untrusted 918: retail's own table has 78 rows, the longest tag
    // in it is under 90 characters (design generator, design/node-tax-tags.json).
    static constexpr size_t kMaxEntries = 128;
    static constexpr size_t kMaxTagChars = 128;
    // 32 bits of FString length + 64 + 32 + 32 + 32 + 32 + 32 of the fixed leaves.
    static constexpr size_t kEntryMinBits = 256;

    // NODE/TaxRatesUpdated (captured_tax_callout_115_f1725.json): ECalloutType::Node
    // (client type layout), EChatCategory::NODE (:718), point size 32.
    static constexpr const char* kRatesUpdatedNamespace = "NODE";
    static constexpr const char* kRatesUpdatedKey = "TaxRatesUpdated";
    static constexpr const char* kRatesUpdatedFormat = "The mayor has altered {node_name}'s taxes!";
    static constexpr const char* kRatesUpdatedArgument = "node_name";
    static constexpr uint8_t kCalloutTypeNode = 3;
    static constexpr uint8_t kChatCategoryNode = 48;

    // 918: the edited rows. nullopt on a truncated payload, an entry count above
    // kMaxEntries or the bits left, a tag over kMaxTagChars, or bits left over;
    // never throws. The structure bit clear is an empty edit.
    static std::optional<NodeTaxDetails> read_set_tax_override(const uint8_t* data, size_t bit_count, size_t pos);

    // 530: the node whose table is wanted; nullopt when truncated or bits are left over.
    static std::optional<int64_t> read_tax_request(const uint8_t* data, size_t bit_count, size_t pos);

    // 535: NodeGuid, RecordIdWithTaxTag, EEconomyInteractionType (three enum bits).
    static std::optional<TaxDetailsRequest> read_details_request(const uint8_t* data, size_t bit_count, size_t pos);

    // 238: one flattened FRuntimeTaxDetails parameter.
    static BunchWriter details_reply(const RuntimeTaxDetails& details);

    // 259.
    static BunchWriter tax_details_reply(const NodeTaxDetails& details);

    // 918 as the client writes it (tests and probes).
    static BunchWriter set_tax_override_request(const NodeTaxDetails& details);

    // 530 as the client writes it (tests and probes).
    static BunchWriter tax_request(int64_t node);

    // The callout retail sends after each 918; `key`/`creation_ticks` are the queue map's
    // own key and time, as for any CalloutCodec::added.
    static Callout rates_updated_callout(std::string_view node_name, uint64_t creation_ticks,
                                         const std::array<uint32_t, 4>& key);

    // One FNodeTaxDetails parameter, its structure bit first: the 259's and the 918's block, and the second parameter of
    // the marketplace's 200 ClientOpenMarketplaceUI (features/marketplace/wire/marketplace_codec.h), which carries the
    // same struct. One writer for all three.
    static void write_details(BunchWriter& out, const NodeTaxDetails& details);
};

}  // namespace aoc::protocol::emit
