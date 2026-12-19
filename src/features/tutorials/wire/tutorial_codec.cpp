#include "features/tutorials/wire/tutorial_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/wire/packet_reader.h"
#include <bit>
#include <limits>
#include <stdexcept>

namespace aoc::tutorials {
namespace emit = aoc::protocol::emit;
namespace {
using Reader = aoc::protocol::wire::PacketReader;
emit::FIntrepidNetworkGUID guid(Reader& r) {
    return {r.read_uint64(), r.read_uint32(), r.read_uint32()};
}
bool same(const emit::FIntrepidNetworkGUID& a, const emit::FIntrepidNetworkGUID& b) {
    return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
}
}

TutorialCodec::Call TutorialCodec::read_call(const uint8_t* data, size_t bytes, size_t pos, size_t end,
                                             const emit::FIntrepidNetworkGUID& component,
                                             const emit::FIntrepidNetworkGUID& controller) {
    Call out;
    if (!data || bytes > std::numeric_limits<size_t>::max() / 8 || end > bytes * 8 || pos > end || end - pos < 128)
        return out;
    Reader r(data, bytes, end);
    r.set_pos(pos);
    const auto object = guid(r);
    if (object.ObjectId == 1) {
        // InternalLoadObject, client_routine.txt:174-292. In a content block only the default GUID has export flags.
        const auto flags = r.read_uint8();
        if (r.overflowed() || !(flags & 1)) return out;
        const auto outer = guid(r);
        if (r.overflowed() || !same(outer, controller)) return out;
        const auto path = r.read_fstring(64);
        if (!path || *path != kPath) return out;
        if ((flags & 4) && r.read_uint32() != kChecksum) return out;
        if (r.overflowed()) return out;
        out.by_path = true;
    } else if (!component.ObjectId || !same(object, component)) {
        return out;
    }
    out.addressed = true;
    const auto length = r.read_sip();
    if (!length || !*length || r.overflowed() || *length > r.remaining_bits()) return out;
    const size_t payload_end = r.pos() + static_cast<size_t>(*length);
    Reader payload(data, bytes, payload_end);
    payload.set_pos(r.pos());
    const auto field = payload.read_serialize_int(kFieldBound);
    const auto bits = payload.read_sip();
    if (payload.overflowed() || field != kRemoveField || !bits || *bits != payload.remaining_bits()) return out;
    // SDK Server_RemoveLocaleFTUEs(const TArray<int64>&); live report: written bit, u16 count, int64 ids.
    std::vector<int64_t> ids;
    if (payload.read_bit()) {
        const auto count = payload.read_uint16();
        if (payload.overflowed() || count > kMaxCompleted || static_cast<size_t>(count) > payload.remaining_bits() / 64)
            return out;
        ids.reserve(count);
        for (uint16_t i = 0; i < count; ++i) ids.push_back(std::bit_cast<int64_t>(payload.read_uint64()));
    }
    if (payload.overflowed() || payload.pos() != payload_end) return out;
    out.completed = std::move(ids);
    return out;
}

emit::BunchWriter TutorialCodec::properties(const std::vector<int64_t>& ids) {
    if (ids.size() > kMaxCompleted) throw std::invalid_argument("too many completed tutorials");
    emit::BunchWriter out;
    out.write_bit(0); // Retail FRepLayout stream, fixtures/reference trace bits 382784..383113 (docs/tutorials.md).
    out.write_sip(kCompletedHandle);
    out.write_uint16(static_cast<uint16_t>(ids.size()));
    for (size_t i = 0; i < ids.size(); ++i) {
        out.write_sip(i + 1); // one int64 command per array element; client registration, docs/tutorials.md.
        out.write_uint64(static_cast<uint64_t>(ids[i]));
    }
    out.write_sip(0); // array end
    out.write_sip(0); // property stream end
    return out;
}

emit::BunchWriter TutorialCodec::block(const emit::FIntrepidNetworkGUID& component, const std::vector<int64_t>& ids) {
    emit::BunchWriter out;
    emit::append_component_block(out, properties(ids), component.ObjectId, true, component.ServerId, component.Randomizer);
    return out;
}

emit::BunchWriter TutorialCodec::exports(const emit::FIntrepidNetworkGUID& component,
                                       const emit::FIntrepidNetworkGUID& controller) {
    // The already-bound controller's flags are 6 (no-load/checksum, no path): reference trace bit 355620.
    // With no path, InternalLoadObject returns before reading a checksum value.
    std::vector<emit::ExportEntry> entries;
    entries.push_back(emit::ExportEntry::subobject(component, controller, kPath, kChecksum));
    emit::BunchWriter out;
    emit::PackageMapExporter::write_export_section(out, entries);
    return out;
}
}
