#pragma once
// ============================================================================
//  protocol/emit/node_plot_codec.h
//
//  The 225-bit `UAoCNodePlotComponent` body every actor of a node's plot
//  carries -- a station, board, scaffold or light (PlotActorEmitter), and a
//  plot NPC (NpcEmitter, retail's captured_plot_npc_f26718 [11329,11554)):
//  `NodeRecordGuid`, `PlotRecordGuid`, `BuildingRecordGuid` (handles 3, 4,
//  5 -- `bReplicates`/`bIsActive` sit at their default and are never sent,
//  the construction-progress handles 6-9 only apply to a plot under
//  construction). docs/plot-actors.md, "RE finding B". Moved here from
//  PlotActorEmitter::node_plot_properties unchanged.
// ============================================================================
#include "protocol/emit/bunch_writer.h"

#include <cstdint>

namespace aoc::protocol::emit {

struct NodePlotCodec {
    /// The component's class checksum, the same across all four plot-actor
    /// fixtures and the NPC's (docs/plot-actors.md).
    static constexpr uint32_t kChecksum = 0x56123ee8u;

    static BunchWriter properties(int64_t node, int64_t plot, int64_t building) {
        BunchWriter out;
        out.write_bit(0);  // no checksum
        out.write_sip(3);
        out.write_uint64(static_cast<uint64_t>(node));
        out.write_sip(4);
        out.write_uint64(static_cast<uint64_t>(plot));
        out.write_sip(5);
        out.write_uint64(static_cast<uint64_t>(building));
        out.write_sip(0);
        return out;
    }
};

}  // namespace aoc::protocol::emit
