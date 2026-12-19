#pragma once
// ANodeLayoutReplicator.LayoutAssetSetGuids: the node's buildings and the
// Landscape_Platforms level instance that fills the hole every node town
// has in the main landscape (docs/node-layout-wire.md). One custom-delta
// FastArray field, the same shape as AAoCGameStateBase's own node fields
// (features/nodes/wire/node_table_codec.h) -- this codec is built directly on
// that one's `write_array_header()` and `write_tag_container()`, and on
// `write_field_record()` (protocol/emit/actor_content_block.h), rather
// than duplicating them, because the wire shape past the header is
// identical: a delta-struct flag, a header, this class's own single
// gameplay tag ("War.Siege.States.SiegeInactive", the same string
// `NodeTableCodec::kTag` already hardcodes), then the FastArray itself.
#include "protocol/emit/bunch_writer.h"
#include <array>
#include <cstdint>
#include <vector>

namespace aoc::protocol::emit {

// One item of LayoutAssetSetGuids: which asset set replicates at which
// array index, owned by a node (secondary 0), a plot (secondary its
// building's state) or an expansion (secondary the low 32 bits of its
// plot's guid, as an int32: 0x4e180087 and 0x4e4200ac in
// src/protocol/tools/captured_node_layout_revive_pkt236.json:301 and :715;
// docs/node-layout-wire.md, "Selection rule"), and the FTransform it places
// that asset set's meshes at (docs/node-layout-wire.md, "Payload").
// `transform` is rotation.xyz then translation.xyz then scale.xyz -- nine
// doubles, quaternion W implied.
struct NodeLayoutItem {
    uint32_t replication_id = 0;
    int64_t owner = 0;
    int32_t secondary = 0;
    int32_t array_index = 0;
    int64_t asset_set = 0;
    std::array<double, 9> transform{};
};

// NodeLevel/NodeCulture/NodeSeason (each a plain byte, not the 4-bit
// ENodeLevel/ECharacterRace width `NodeTableCodec`'s own idx-26 field uses --
// the two structs simply encode these differently, protocol notes)
// and PlotChangeVersion, which a server bumps by one on every change it
// makes to this node's own item list.
struct NodeLayoutHeader {
    uint8_t level = 0;
    uint8_t culture = 0;
    uint8_t season = 0;
    uint8_t plot_change_version = 1;
};

class NodeLayoutCodec {
public:
    // ClassNetCache field index: AActor's 13 replicated properties (0-12),
    // then LayoutAssetSetGuids (13) and NodeGuid (14) -- 15 fields,
    // MaxIndex+1 = 16 (design generator fields
    // LayoutAssetSetGuids, after the CPF_REP_SKIP fix; docs/node-layout-wire.md
    // "The one custom-delta record: header").
    static constexpr uint32_t kFieldIndex = 13;
    static constexpr uint32_t kFieldMax = 16;

    // The field record: `[SerializeInt(13, 16)][SIP NumPayloadBits][1][body]`,
    // body = `[level][culture][season][tag container][plot_change_version]
    // [array header][items]`. The leading bit -- `bSupportsFastArrayDeltaStructSerialization`
    // (protocol notes) -- is the flag
    // `NodeTableCodec::delta()` writes first too (the same ida-dump citation,
    // the same FFastArraySerializer base this class shares with
    // `NodeIDToClientNodeData`): the payload's first bit, which
    // `NumPayloadBits` counts, and `write_field_record()` writes the index
    // and the length ahead of it. `deleted`/`changed` follow
    // `write_array_header`'s own convention -- deleted ids first, then the
    // changed items, both ordered as the caller hands them in.
    static BunchWriter record(const NodeLayoutHeader& header, uint32_t array_key, int32_t base_key,
                             const std::vector<uint32_t>& deleted, const std::vector<NodeLayoutItem>& changed);

private:
    static void write_item(BunchWriter& out, const NodeLayoutItem& item);
};
}
