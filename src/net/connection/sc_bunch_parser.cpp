// Holds the bodies moved out of sc_bunch_parser.h.
// The header's own file comment explains the thing.
#include "net/connection/sc_bunch_parser.h"

namespace aoc {

const char* bunch_kind_name(BunchKind k) {
    switch (k) {
        case BunchKind::Control:       return "Control";
        case BunchKind::ActorOpen:     return "ActorOpen";
        case BunchKind::ActorClose:    return "ActorClose";
        case BunchKind::GUIDExport:    return "GUIDExport";
        case BunchKind::PartialCont:   return "PartialCont";
        case BunchKind::ActorReliable: return "ActorReliable";
        case BunchKind::ActorUpdate:   return "ActorUpdate";
    }
    return "?";
}

BunchKind classify_bunch(const BunchSummary& b) {
    if (b.b_control && b.b_open)  return BunchKind::ActorOpen;
    if (b.b_control && b.b_close) return BunchKind::ActorClose;
    if (b.b_control)              return BunchKind::Control;
    if (b.b_partial && !b.b_partial_initial) return BunchKind::PartialCont;
    if (b.b_exports || b.b_guids) return BunchKind::GUIDExport;
    if (b.b_reliable)             return BunchKind::ActorReliable;
    return BunchKind::ActorUpdate;
}

uint64_t fnv1a64(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 0x100000001b3ULL; }
    return h;
}

bool parse_sc_bunch(const uint8_t* data, size_t len, size_t eff_bits,
                    size_t& b, BunchSummary& out) {
    namespace wire = aoc::protocol::wire;

    wire::PacketReader r(data, len, eff_bits);
    r.set_pos(b);
    auto bunch = wire::parse_bunch_header(r, eff_bits);
    if (!bunch) return false;

    // Same drift guard this parser has always used: a channel index this
    // large means the walk landed inside payload bits, not a real header.
    if (bunch->channel > 32766u) return false;

    out.b_control         = bunch->is_control;
    out.b_open            = bunch->is_open;
    out.b_close           = bunch->is_close;
    out.b_reliable        = bunch->is_reliable;
    out.ch_idx            = bunch->channel;
    out.b_exports         = bunch->has_package_map_exports;
    out.b_guids           = bunch->has_must_map_guids;
    out.b_partial         = bunch->is_partial;
    out.b_partial_initial = bunch->partial_initial;
    out.b_partial_cef     = bunch->partial_has_comp_export;
    out.b_partial_final   = bunch->partial_final;
    out.ch_seq            = static_cast<uint16_t>(bunch->ch_sequence);
    out.ch_name           = bunch->channel_name;

    if (bunch->bunch_data_bits > 16383) return false;
    out.bunch_data_bits = static_cast<uint16_t>(bunch->bunch_data_bits);

    size_t data_start = bunch->data_start_bit;
    if (data_start + out.bunch_data_bits > eff_bits) return false;

    // Reproduce payload as bytes (bit-accurate) for hashing + diff.
    size_t payload_end = data_start + out.bunch_data_bits;
    size_t tb = data_start;
    while (tb + 8 <= payload_end) {
        out.payload_bytes.push_back(
            static_cast<uint8_t>(ue5::read_bits(data, len, tb, 8)));
    }
    size_t leftover = (payload_end > tb) ? (payload_end - tb) : 0;
    if (leftover > 0) {
        out.payload_bytes.push_back(
            static_cast<uint8_t>(ue5::read_bits(data, len, tb, (int)leftover)));
    }
    out.payload_hash = fnv1a64(out.payload_bytes.data(), out.payload_bytes.size());

    b = data_start + out.bunch_data_bits;
    out.parse_ok = true;
    out.kind = classify_bunch(out);
    return true;
}

}  // namespace aoc
