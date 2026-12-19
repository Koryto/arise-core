#pragma once
// The content block an actor channel carries field records in: an RPC's
// parameters on the PlayerController, a custom delta on the GameState. One
// builder for all of them, so a change to the framing reaches every sender at
// once (GameServer's controller_rpc_block is it with one record).
#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <vector>

namespace aoc::protocol::emit {

/// One field record: the field's index in its class net cache, its payload
/// (an RPC's parameters, or a custom delta's bits), and the bound the index
/// is written against -- the cache's own, kControllerFieldMax for the
/// PlayerController, NodeTableCodec::kFieldMax for the GameState.
struct FieldRecord {
    uint32_t index = 0;
    const BunchWriter* payload = nullptr;
    uint32_t max = 0;
};

/// `[bHasRepLayout=0][bIsActor=1][SIP NumPayloadBits]`, then for each record
/// `[SerializeInt(index, max)][SIP payload bits][payload]`, back to back with
/// no terminator between them. The header is the one the client's content
/// block reader takes (docs/re-plan/poss/REAL-RECEIVER-FRAMING.md:40-97); one
/// record is the shape retail's own RPC blocks have
/// (captured_loot_remove_listener_241_pkt177.meta.txt:3-4), and several are
/// how the replay's GameState open carries idx 25, 26, 28, 29 and 32
/// (protocol notes, the field-index chain).
BunchWriter actor_content_block(const std::vector<FieldRecord>& records);

/// One record's `[SerializeInt(index, max)][SIP payload bits][payload]`,
/// appended to `out`: what actor_content_block writes for each of its
/// records. Here for a block whose field records follow a rep layout
/// stream rather than standing alone under the header above, as
/// ANodeLayoutReplicator's open carries LayoutAssetSetGuids after its
/// handles (features/nodes/wire/node_layout_codec.h, docs/node-layout-wire.md
/// "The one custom-delta record: header").
void write_field_record(BunchWriter& out, const FieldRecord& record);

}
