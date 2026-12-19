// ============================================================================
//  protocol/bootstrap/pc_spawn_parser.cpp
// ============================================================================
#include "protocol/bootstrap/pc_spawn_parser.h"
#include "protocol/wire/packet_parser.h"
#include "protocol/wire/packet_reader.h"
#include "protocol/wire/ue5_primitives.h"
#include <spdlog/spdlog.h>

namespace aoc { namespace protocol { namespace bootstrap {

namespace {

// ─── Bit reader wrapper ─────────────────────────────────────────────────

struct Reader {
    const uint8_t* data;
    size_t         data_size;    // bytes
    size_t         pos;          // bit position

    uint64_t read_bits(int n) {
        return ::ue5::read_bits(data, data_size, pos, n);
    }
    uint64_t read_sip() {
        return ::ue5::read_sip(data, data_size, pos);
    }
    uint32_t read_serialize_int(uint32_t max_val) {
        return ::ue5::read_serialize_int(data, data_size, pos, max_val);
    }
    bool read_bit() { return (read_bits(1) & 1) != 0; }
    uint8_t  read_u8()  { return static_cast<uint8_t>(read_bits(8)); }
    uint16_t read_u16() { return static_cast<uint16_t>(read_bits(16)); }
    uint32_t read_u32() { return static_cast<uint32_t>(read_bits(32)); }
    uint64_t read_u64() { return read_bits(64); }
    int32_t  read_i32() { return static_cast<int32_t>(read_u32()); }

    emit::FIntrepidNetworkGUID read_netguid() {
        emit::FIntrepidNetworkGUID g;
        const uint32_t lo = read_u32();
        const uint32_t hi = read_u32();
        g.ObjectId   = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
        g.ServerId   = read_u32();
        g.Randomizer = read_u32();
        return g;
    }

    std::string read_fstring_ansi() {
        const int32_t save_num = read_i32();
        if (save_num == 0) return "";
        if (save_num < 0 || save_num > 512) {
            spdlog::warn("[pc_spawn_parser] implausible FString save_num={} at bit {}",
                         save_num, pos - 32);
            return "";
        }
        std::string s;
        s.reserve(save_num);
        for (int32_t i = 0; i < save_num; ++i) {
            s.push_back(static_cast<char>(read_u8()));
        }
        // Strip trailing NUL for convenience
        while (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }
};

// ─── Parse one export entry (recursive) ──────────────────────────────
// Mirror of client_routine / write_export_entry in PackageMapExporter.

std::unique_ptr<ParsedExport> parse_export_entry(Reader& r, int depth = 0) {
    if (depth > 16) {
        spdlog::warn("[pc_spawn_parser] export entry depth limit exceeded");
        return nullptr;
    }

    auto entry = std::make_unique<ParsedExport>();
    entry->guid = r.read_netguid();

    // If ObjectId == 0, this is a null terminator (no flags, no path)
    if (entry->guid.ObjectId == 0) {
        return entry;
    }

    const uint8_t flags = r.read_u8();
    entry->has_path     = (flags & 0x01) != 0;
    entry->no_load      = (flags & 0x02) != 0;
    entry->has_checksum = (flags & 0x04) != 0;

    if (!entry->has_path) {
        return entry;
    }

    // Recurse for outer
    entry->outer = parse_export_entry(r, depth + 1);

    // FString path
    entry->path = r.read_fstring_ansi();

    // Optional 32-bit checksum
    if (entry->has_checksum) {
        entry->checksum = r.read_u32();
    }

    return entry;
}

} // anonymous namespace


// ─── Parse one bunch header (control or data) and fill `out` ───────────
// Reader is advanced past the header (to bunch payload start).  Returns
// false if the header is malformed.
//
// The header bits themselves are read by the one bunch-header reader,
// `aoc::protocol::wire::parse_bunch_header` -- this function no longer
// walks them itself.  It used to read a 12-bit ChSequence for any channel
// but 0 and gate ChName on `!is_partial || partial_initial`; the client
// (protocol notes, :664-669) reads ChSequence as 10
// bits on every channel and ChName on bReliable||bOpen with no partial
// exception. The old "pkt#22 ch=3 has ChSequence=1978, which requires 12
// bits" reading (docs/world-bootstrap-findings.md:175,
// docs/serialize_new_actor_analysis.md:111) was itself that misread: 1978
// = 954 + 1024, the two bits the 12-bit read swallowed from what is
// actually bPartialInitial (=1 on this bunch) and bPartialCustomExportsFinal
// (=0) -- the 10-bit read gives 954, matching
// test_bunch_chname_partial_gate.cpp's independent decode of the same
// packet through the sibling wire parser.
bool parse_one_bunch_header(Reader& r, ParsedBunchHeader& out) {
    namespace wire = aoc::protocol::wire;

    wire::PacketReader pr(r.data, r.data_size, r.data_size * 8);
    pr.set_pos(r.pos);
    auto bunch = wire::parse_bunch_header(pr, r.data_size * 8);
    if (!bunch) return false;

    out.is_control                = bunch->is_control;
    out.b_open                    = bunch->is_open;
    out.b_close                   = bunch->is_close;
    out.is_replication_paused     = bunch->is_paused;
    out.is_reliable                = bunch->is_reliable;
    out.channel                    = bunch->channel;
    out.has_package_map_exports    = bunch->has_package_map_exports;
    out.has_must_be_mapped_guids   = bunch->has_must_map_guids;
    out.is_partial                 = bunch->is_partial;
    out.ch_sequence                 = static_cast<uint16_t>(bunch->ch_sequence);
    out.partial_initial             = bunch->partial_initial;
    out.partial_custom_exports_final = bunch->partial_has_comp_export;
    out.partial_final                = bunch->partial_final;

    // ChName, present whenever bReliable || bOpen (see the function
    // comment) -- parse_bunch_header already applied that gate; this just
    // copies the raw components this file's callers round-trip through
    // the emitter (ActorBuilder wants bHardcoded/idx or string+number, not
    // the resolved display string).
    out.ch_name_is_hardcoded = true;
    out.ch_name_ename_idx    = 0;
    out.ch_name_string.clear();
    out.ch_name_number       = 0;
    out.channel_name.clear();
    if (out.is_reliable || out.b_open) {
        out.ch_name_is_hardcoded = bunch->channel_name_hardcoded;
        if (bunch->channel_name_hardcoded) {
            out.ch_name_ename_idx = bunch->channel_name_ename_index;
            out.channel_name = "EName[" + std::to_string(out.ch_name_ename_idx) + "]";
        } else {
            out.ch_name_string = bunch->channel_name_fstring;
            out.ch_name_number = bunch->channel_name_fname_number;
            out.channel_name   = out.ch_name_string;
        }
    }

    out.bunch_data_bits   = bunch->bunch_data_bits;
    out.payload_start_bit = bunch->data_start_bit;

    r.pos = pr.pos();
    return true;
}


// ─── Main entry ────────────────────────────────────────────────────────

std::optional<PcSpawnFields> parse_pc_spawn_bunch(const uint8_t* raw,
                                                     size_t raw_size_bytes,
                                                     size_t bunch_start_bit,
                                                     size_t bunch_bits) {
    if (!raw || raw_size_bytes == 0) return std::nullopt;
    if (bunch_start_bit + bunch_bits > raw_size_bytes * 8) {
        spdlog::warn("[pc_spawn_parser] bunch-data range out of bounds "
                     "(start={} bits={} raw_bits={})",
                     bunch_start_bit, bunch_bits, raw_size_bytes * 8);
        return std::nullopt;
    }

    PcSpawnFields fields;
    Reader r{raw, raw_size_bytes, bunch_start_bit};
    const size_t bunch_end_bit = bunch_start_bit + bunch_bits;
    int bunch_idx = 0;

    // ── Iterate through bunches until we find a DATA bunch with exports ──
    // (= the PC ActorOpen).  Skip past control bunches (channel-open etc.)
    while (r.pos < bunch_end_bit) {
        ParsedBunchHeader hdr;
        const size_t hdr_start = r.pos;
        if (!parse_one_bunch_header(r, hdr)) {
            spdlog::warn("[pc_spawn_parser] malformed bunch header at bit {}",
                         hdr_start);
            return std::nullopt;
        }
        spdlog::info("[pc_spawn_parser] bunch[{}] @bit {}: control={} reliable={} "
                     "channel={} ch_seq={} partial={} has_exports={} BDB={} "
                     "payload_start={}",
                     bunch_idx, hdr_start, hdr.is_control, hdr.is_reliable,
                     hdr.channel, hdr.ch_sequence, hdr.is_partial,
                     hdr.has_package_map_exports, hdr.bunch_data_bits,
                     hdr.payload_start_bit);

        // Heuristic: pick the bunch with has_package_map_exports=true.
        // This is the bunch that carries the inline NetGUID export
        // section, which precedes the SerializeNewActor payload in an
        // ActorOpen.  Works across both observed patterns:
        //
        //   pkt#22 (PC): bunch[0] has control=1 (bOpen=1), has_exports=1.
        //                Confirmed by docs/world-bootstrap-findings.md —
        //                ActorOpen IS a control bunch.  (Our earlier
        //                "!is_control" heuristic was wrong; it worked
        //                only for pkt#78 coincidentally.)
        //   pkt#78 (Pawn): bunch[0] is !control with has_exports=1.
        //
        // Bunches without exports (e.g. pkt#79's property-update bunches)
        // won't match, which is correct — they're not ActorOpens.
        if (hdr.has_package_map_exports) {
            fields.header = hdr;
            fields.bunch_start_bit_in_raw = hdr_start;
            fields.bunch_total_bits =
                (hdr.payload_start_bit - hdr_start) + hdr.bunch_data_bits;
            break;
        }

        // Skip past this bunch's payload (BDB bits)
        r.pos = hdr.payload_start_bit + hdr.bunch_data_bits;
        ++bunch_idx;
    }

    if (fields.header.payload_start_bit == 0) {
        spdlog::warn("[pc_spawn_parser] no data bunch with exports found in "
                     "{} bunch-bits (scanned {} bunches)",
                     bunch_bits, bunch_idx);
        return std::nullopt;
    }

    // `r.pos` is now at the payload start of the PC ActorOpen bunch.
    // Parse the payload (export section + SerializeNewActor + tail).

    // ── Export section ────────────────────────────────────────────────
    // Two formats distinguished by the first bit of the payload:
    //   bHasRepLayoutExport=0 → UE5 stock NetGUID path export list
    //     (used by Pawn spawns, subobjects — see docs/aoc-wire-format-decoded.md)
    //   bHasRepLayoutExport=1 → AoC compact field-mask format
    //     (used by PlayerController spawn pkt#22 — see docs/world-
    //      bootstrap-findings.md §7 "Payload decode")
    if (fields.header.has_package_map_exports) {
        const bool b_rep_layout = r.read_bit();
        if (b_rep_layout) {
            // AoC compact field-mask format:
            //   [1 bit]   bHasRepLayoutExport = 1
            //   [u32]     NumExports (total replicated properties in class)
            //   [N bits]  FNetFieldExport bit-vector (1 = this field is
            //             carried in this bunch)
            //   [SerializeNewActor]
            //   [property values for set bits, per-property encoding]
            //
            // Fully decoding the bitmask + property values requires the
            // RepLayout cmd_index catalog (protocol notes, deferred).  For now
            // we treat the WHOLE payload (including bHasRepLayoutExport
            // bit + NumExports + mask + SNA + props) as opaque tail to
            // splice verbatim.  Sufficient for round-trip validation and
            // initial Phase II send-the-captured-bytes synthesis.
            fields.is_rep_layout_export = true;
            // NumExports field is still usable as a sanity check (we
            // read it here even though we splice the full payload below).
            // Note: advancing r here would desync with the splice range;
            // we intentionally DON'T advance past the flag — we want the
            // splice to cover the whole payload from payload_start_bit.
            // Instead, just peek NumExports without advancing (requires
            // a tiny peek helper; for now simpler: leave it and accept
            // that we don't expose NumExports to the caller).
            fields.rep_layout_num_exports = 0;  // unset; not needed for splice
            fields.tail_start_bit_in_bunch =
                fields.header.payload_start_bit - fields.bunch_start_bit_in_raw;
            fields.tail_bit_count = fields.header.bunch_data_bits;
            return fields;  // done — caller splices the full payload
        }
        const uint32_t num_guids = r.read_u32();
        if (num_guids > 100) {
            spdlog::warn("[pc_spawn_parser] implausible NumGUIDs={}", num_guids);
            return std::nullopt;
        }
        fields.exports.reserve(num_guids);
        for (uint32_t i = 0; i < num_guids; ++i) {
            auto entry = parse_export_entry(r, 0);
            if (!entry) return std::nullopt;
            fields.exports.push_back(std::move(*entry));
        }
    }

    // ── SerializeNewActor (3 × 128-bit GUIDs + transform flags) ──────
    fields.sna.actor_guid     = r.read_netguid();
    fields.sna.archetype_guid = r.read_netguid();
    fields.sna.level_guid     = r.read_netguid();

    // bSerializeLocation
    fields.sna.serialize_location = r.read_bit();
    if (fields.sna.serialize_location) {
        fields.sna.quantize_location = r.read_bit();
        if (fields.sna.quantize_location) {
            // SerializePackedVector — offset-binary with 5-bit Bits header
            // (assuming MaxBitsPerComponent=24, matches captured fixture).
            constexpr int kMaxBits = 24;
            fields.sna.loc_max_bits = kMaxBits;
            const uint32_t bits = r.read_serialize_int(kMaxBits + 1);
            if (bits > 0) {
                const uint64_t bias = 1ULL << (bits - 1);
                const uint64_t mask = (bits == 64) ? ~0ULL : ((1ULL << bits) - 1);
                auto decode = [&]() -> int32_t {
                    const uint64_t raw_val = r.read_bits(static_cast<int>(bits));
                    return static_cast<int32_t>((raw_val & mask) - bias);
                };
                fields.sna.loc_scaled_x = decode();
                fields.sna.loc_scaled_y = decode();
                fields.sna.loc_scaled_z = decode();
            }
        } else {
            // Non-quantized: 3 × double (192 bits)
            r.read_u64(); r.read_u64(); r.read_u64();
        }
    }

    // bSerializeRotation
    fields.sna.serialize_rotation = r.read_bit();
    if (fields.sna.serialize_rotation) {
        // Per-axis: 1-bit flag + optional int16
        for (int axis = 0; axis < 3; ++axis) {
            if (r.read_bit()) r.read_u16();
        }
    }

    // bSerializeScale
    fields.sna.serialize_scale = r.read_bit();
    if (fields.sna.serialize_scale) {
        // Same shape as location (packed vector) — skip body
        // TODO: capture fields if we ever need to emit non-identity scale
        const uint32_t bits = r.read_serialize_int(25);
        if (bits > 0) for (int i = 0; i < 3; ++i) r.read_bits(static_cast<int>(bits));
    }

    // bSerializeVelocity
    fields.sna.serialize_velocity = r.read_bit();
    if (fields.sna.serialize_velocity) {
        const uint32_t bits = r.read_serialize_int(21);  // velocity uses MaxBits=20
        if (bits > 0) for (int i = 0; i < 3; ++i) r.read_bits(static_cast<int>(bits));
    }

    // end_bit_in_bunch is relative to the target bunch's start (not
    // pkt.bunch_start_bit which is the start of ALL bunches).
    fields.sna.end_bit_in_bunch = r.pos - fields.bunch_start_bit_in_raw;

    // ── RepLayout tail ───────────────────────────────────────────────
    // The tail spans from the end of SerializeNewActor to the end of
    // THIS bunch (not the end of all bunches in the packet).
    fields.tail_start_bit_in_bunch = fields.sna.end_bit_in_bunch;
    const size_t this_bunch_end =
        fields.bunch_start_bit_in_raw + fields.bunch_total_bits;
    if (this_bunch_end >= r.pos) {
        fields.tail_bit_count = this_bunch_end - r.pos;
    } else {
        spdlog::warn("[pc_spawn_parser] SerializeNewActor overran bunch boundary "
                     "(pos={} bunch_end={})", r.pos, this_bunch_end);
        fields.tail_bit_count = 0;
    }

    (void)bunch_end_bit;  // silence unused warning
    return fields;
}

}}} // namespace aoc::protocol::bootstrap
