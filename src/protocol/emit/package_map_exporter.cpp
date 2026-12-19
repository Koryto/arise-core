// ============================================================================
//  protocol/emit/package_map_exporter.cpp
//
//  Implementation of the AoC package-map export emitter.
//
//  Wire format (mirror of client_routine — the protocol-analyzed NetGUID writer):
//
//      write_export_entry(entry):
//          write 128-bit FIntrepidNetworkGUID            (4 × uint32 LSB-first)
//          if entry.guid.ObjectId != 0:
//              write 8-bit ExportFlags
//              if bHasPath:
//                  write_export_entry(entry.outer)       (recursive)
//                  write FString path
//                  if bHasNetworkChecksum:
//                      write uint32 checksum
//
//  When `entry.outer` is nullptr we emit a terminating null entry: 128 zero
//  bits (ObjectId=ServerId=Randomizer=0), matching what UE5 reads as the
//  chain terminator (`*(_QWORD *)a3 == 0` guard in the RE'd reader).
//
//  LAYER:   Protocol / emit
//  SESSION: H.3d
// ============================================================================
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/intrepid_netguid.h"

#include <optional>
#include <stdexcept>
#include <utility>

namespace aoc { namespace protocol { namespace emit {

// ─── FExportFlags (8-bit) ──────────────────────────────────────────────────

void PackageMapExporter::write_export_flags(BunchWriter& out,
                                              bool b_has_path,
                                              bool b_no_load,
                                              bool b_has_checksum) {
    uint8_t flags = 0;
    if (b_has_path)     flags |= 0x01;   // bit 0
    if (b_no_load)      flags |= 0x02;   // bit 1
    if (b_has_checksum) flags |= 0x04;   // bit 2
    // bits 3-7 reserved zero
    out.write_uint8(flags);
}

// ─── FString (ANSI) ────────────────────────────────────────────────────────
//
// UE5 wire format:
//    int32 save_num   — 0 for empty, else (chars.size() + 1) to include NUL
//    save_num bytes   — ASCII content followed by one NUL terminator

void PackageMapExporter::write_fstring(BunchWriter& out, const std::string& s) {
    // Delegate to BunchWriter's canonical implementation.  This writes
    // exactly the format expected by client_routine (the reader counterpart).
    out.write_fstring_ansi(s);
}

// ─── Single export entry (recursive) ───────────────────────────────────────
//
ExportEntry ExportEntry::known_actor(const FIntrepidNetworkGUID& actor) {
    ExportEntry e;
    e.guid         = actor;
    e.no_load      = true;
    e.has_checksum = true;
    return e;
}

ExportEntry ExportEntry::subobject(const FIntrepidNetworkGUID& component,
                                   const FIntrepidNetworkGUID& actor,
                                   std::string name,
                                   std::optional<uint32_t> checksum) {
    ExportEntry e;
    e.guid         = component;
    e.has_path     = true;
    e.no_load      = true;
    e.has_checksum = checksum.has_value();
    e.path         = std::move(name);
    e.checksum     = checksum.value_or(0);
    e.outer        = std::make_unique<ExportEntry>(known_actor(actor));
    return e;
}

// Direct structural mirror of client_routine.  Each call:
//   1. writes the 128-bit GUID;
//   2. if GUID is non-null, writes the flags byte;
//   3. if bHasPath is set, recurses for the outer entry, then writes the
//      path FString and (optionally) a 32-bit checksum.

size_t PackageMapExporter::write_export_entry(BunchWriter& out,
                                                const ExportEntry& entry) {
    const size_t start_bit = out.bit_pos();

    // 1. Always write the 128-bit GUID.  If ObjectId == 0 the reader stops
    //    here (no flags, no path) — our struct's default-constructed
    //    ExportEntry produces exactly this terminator.
    write_intrepid_guid(out, entry.guid);

    if (entry.guid.ObjectId == 0) {
        return out.bit_pos() - start_bit;
    }

    // 2. 8-bit FExportFlags.
    write_export_flags(out, entry.has_path, entry.no_load, entry.has_checksum);

    if (!entry.has_path) {
        return out.bit_pos() - start_bit;
    }

    // 3a. Recurse for the outer chain.  A nullptr `outer` collapses to a
    //     terminating null entry (128 zero bits) — matches the UE5 reader
    //     which stops recursion at the first zero GUID.
    if (entry.outer) {
        write_export_entry(out, *entry.outer);
    } else {
        // Emit an explicit null terminator.
        ExportEntry null_terminator;
        write_intrepid_guid(out, null_terminator.guid);
    }

    // 3b. FString path.
    write_fstring(out, entry.path);

    // 3c. Optional 32-bit network checksum.
    if (entry.has_checksum) {
        out.write_uint32(entry.checksum);
    }

    return out.bit_pos() - start_bit;
}

// ─── Export section: header + N top-level entries ─────────────────────────
//
// Header:
//    [1 bit]   bHasRepLayoutExport = 0   (we emit NetGUID exports)
//    [uint32]  NumGUIDsInBunch            (LSB-first 32 bits)
//
// Followed by `entries.size()` export entries written via
// write_export_entry (each of which may recurse through its outer chain).

size_t PackageMapExporter::write_export_section(
    BunchWriter& out,
    const std::vector<ExportEntry>& entries) {
    const size_t start_bit = out.bit_pos();

    // bHasRepLayoutExport = 0 — this is a NetGUID-export block, not a
    // RepLayout field-export block.  AoC only uses the NetGUID form in
    // the observed spawn bunches.
    out.write_bit(0);

    // NumGUIDsInBunch: LSB-first 32-bit int.
    out.write_uint32(static_cast<uint32_t>(entries.size()));

    // Top-level entries.  UE5's NET_ENABLE_CHECKSUMS=0 in stock builds,
    // so no per-bunch checksum marker follows.  If AoC enabled checksums
    // in their build a 32-bit marker would appear here — adjust if a
    // captured example forces it.
    for (const ExportEntry& entry : entries) {
        write_export_entry(out, entry);
    }

    return out.bit_pos() - start_bit;
}

// ─── An export section cut at its entries ──────────────────────────────────
//
// Reads the section back the way write_export_entry wrote it (the client's
// client_routine reads the same shape) only to find where each top-level
// entry ends; the entries' bits are copied, never re-encoded.

namespace {

// The bits of one section, refusing to read past its end: a section this
// exporter wrote never runs over, so one that does is not such a section.
class SectionReader {
public:
    SectionReader(const uint8_t* data, size_t pos, size_t end) : data_(data), pos_(pos), end_(end) {}

    uint64_t read(int count) {
        need(static_cast<size_t>(count));
        uint64_t value = 0;
        for (int i = 0; i < count; ++i, ++pos_)
            value |= static_cast<uint64_t>((data_[pos_ >> 3] >> (pos_ & 7)) & 1) << i;
        return value;
    }
    void skip(size_t count) {
        need(count);
        pos_ += count;
    }
    size_t pos() const { return pos_; }

private:
    void need(size_t count) const {
        if (count > end_ - pos_)
            throw std::invalid_argument("export section: an entry runs past the section's end");
    }

    const uint8_t* data_;
    size_t pos_;
    size_t end_;
};

// Deeper than any package path nests; a chain longer than this is bits read
// out of alignment, not an outer chain.
constexpr int kMaxOuterDepth = 32;

// One entry, its outer chain first: the GUID; for a non-null one the flags;
// with bHasPath the outer entry, the FString path (ANSI: SaveNum bytes;
// UCS-2: -SaveNum two-byte characters) and, with bHasNetworkChecksum, the
// checksum.
void skip_export_entry(SectionReader& in, int depth) {
    if (depth > kMaxOuterDepth)
        throw std::invalid_argument("export section: an outer chain too deep to be one");
    const uint64_t object_id = in.read(64);
    in.skip(64);                                   // ServerId, Randomizer
    if (object_id == 0) return;
    const uint64_t flags = in.read(8);
    if (!(flags & 0x01)) return;                   // bHasPath
    skip_export_entry(in, depth + 1);
    const auto save_num = static_cast<int32_t>(static_cast<uint32_t>(in.read(32)));
    if (save_num > 0) in.skip(static_cast<size_t>(save_num) * 8);
    else if (save_num < 0) in.skip(static_cast<size_t>(-static_cast<int64_t>(save_num)) * 16);
    if (flags & 0x04) in.skip(32);                 // bHasNetworkChecksum
}

}  // namespace

std::vector<BunchWriter> PackageMapExporter::split_export_section(const uint8_t* data, size_t begin,
                                                                  size_t section_bits,
                                                                  size_t max_section_bits) {
    if (!data || section_bits < kSectionHeaderBits)
        throw std::invalid_argument("export section: shorter than its own header");
    std::vector<BunchWriter> sections;
    if (section_bits <= max_section_bits) {
        BunchWriter whole;
        whole.write_bit_range(data, begin, section_bits);
        sections.push_back(std::move(whole));
        return sections;
    }

    const size_t end = begin + section_bits;
    SectionReader in(data, begin, end);
    if (in.read(1) != 0)
        throw std::invalid_argument("export section: a rep-layout export cannot be cut at its entries");
    const uint64_t count = in.read(32);
    // Where every entry starts, and where the last one ends.
    std::vector<size_t> bounds{in.pos()};
    for (uint64_t i = 0; i < count; ++i) {
        skip_export_entry(in, 0);
        bounds.push_back(in.pos());
    }
    if (in.pos() != end)
        throw std::invalid_argument("export section: bits left over after its last entry");

    // Greedy, in order, as ExportNetGUID fills its export bunches: an entry
    // goes into the section being filled while it still fits, and opens the
    // next one when it does not.
    const auto close = [&](size_t first, size_t last) {
        BunchWriter section;
        section.write_bit(0);                                        // bHasRepLayoutExport
        section.write_uint32(static_cast<uint32_t>(last - first));   // NumGUIDsInBunch
        section.write_bit_range(data, bounds[first], bounds[last] - bounds[first]);
        sections.push_back(std::move(section));
    };
    size_t first = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t entry_bits = bounds[i + 1] - bounds[i];
        if (kSectionHeaderBits + entry_bits > max_section_bits)
            throw std::invalid_argument("export section: one entry does not fit a section by itself");
        if (kSectionHeaderBits + (bounds[i + 1] - bounds[first]) > max_section_bits) {
            close(first, i);
            first = i;
        }
    }
    close(first, static_cast<size_t>(count));
    return sections;
}

}}} // namespace aoc::protocol::emit
