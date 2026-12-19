// ============================================================================
//  net/emitters/world_data_layers_emitter.cpp -- see world_data_layers_emitter.h
//  and docs/world-data-layers.md for the wire layout and where each bit comes
//  from.
// ============================================================================
#include "net/emitters/world_data_layers_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/connection/outgoing_chseq_scan.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"

#include <memory>
#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;

namespace {

// ArrayNum is sixteen bits on the wire (pkt 1619: 3 at payload bit 71).
constexpr size_t kMaxArrayNum = 0xffff;

void write_names(BunchWriter& out, uint32_t handle, const std::vector<std::string>& names) {
    if (names.empty()) return;
    if (names.size() > kMaxArrayNum) throw std::invalid_argument("too many data layers for one array");
    out.write_sip(handle);
    out.write_uint16(static_cast<uint16_t>(names.size()));
    for (size_t i = 0; i < names.size(); ++i) {
        out.write_sip(i + 1);
        out.write_fname_string(names[i]);
    }
    out.write_sip(0);
}

} // namespace

BunchWriter WorldDataLayersEmitter::properties(const std::vector<std::string>& activated,
                                               const std::vector<std::string>& loaded) {
    BunchWriter out;
    out.write_bit(0);                     // no checksum
    out.write_sip(kAuthServerIdHandle);
    out.write_uint32(0);
    out.write_sip(kRemoteRoleHandle);
    out.write_bits(kSimulatedProxy, 3);
    out.write_sip(kRoleHandle);
    out.write_bits(kAuthority, 3);
    write_names(out, kActiveHandle, activated);
    write_names(out, kLoadedHandle, loaded);
    write_names(out, kEffectiveActiveHandle, activated);
    write_names(out, kEffectiveLoadedHandle, loaded);
    out.write_sip(0);
    return out;
}

std::vector<BunchWriter> WorldDataLayersEmitter::build_open(const std::vector<std::string>& activated,
                                                            const std::vector<std::string>& loaded,
                                                            uint32_t channel, uint32_t ch_sequence) {
    if (!channel || channel > kMaxValidOutgoingChannel)
        throw std::invalid_argument("invalid WorldDataLayers channel");
    // The actor by its name under PersistentLevel. The level goes as its bare
    // GUID, flags 0x06 and no path: every connection has had its full chain
    // with the controller's open long before this one (pc_emitter.cpp).
    ExportEntry actor = ExportEntry::asset(kActorId, kPath, kChecksum, true);
    actor.outer = std::make_unique<ExportEntry>(
        ExportEntry::known_actor({bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0}));
    std::vector<ExportEntry> exports;
    exports.push_back(std::move(actor));
    BunchWriter payload;
    PackageMapExporter::write_export_section(payload, exports);
    const size_t split = payload.bit_pos();

    write_intrepid_guid(payload, {kActorId, 0, 0});
    const BunchWriter state = properties(activated, loaded);
    payload.write_bit(1);                 // a rep layout stream
    payload.write_bit(1);                 // the channel's actor itself
    payload.write_sip(state.bit_pos());
    payload.write_bit_range(state.data(), 0, state.bit_pos());
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}} // namespace aoc::net
