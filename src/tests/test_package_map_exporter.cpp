// The export section's exact bit budget: the 33-bit header, the 128-bit
// GUID that stops the recursion on its own, the 8-bit flag byte that is
// written before both early returns, and the FString length that counts its
// own NUL terminator.
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ExportEntry;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::PackageMapExporter;
using aoc::protocol::emit::read_intrepid_guid;

// ─── Hand-traced bit widths ───────────────────────────────────────────────
//
//   write_export_flags : 8 bits, one byte, bits 3-7 reserved zero.
//   write_intrepid_guid : 4 x uint32 = 128 bits, always.
//   write_fstring       : int32 save_num (= size + 1, the NUL is counted)
//                         + (size + 1) bytes  ->  32 + 8 * (size + 1).
//   write_export_entry  : 128
//                         + 8            if ObjectId != 0        (flags)
//                         + 128           if has_path && !outer   (null term)
//                         + outer_entry   if has_path &&  outer
//                         + fstring(path) if has_path
//                         + 32           if has_path && has_checksum
//   write_export_section: 1 (bHasRepLayoutExport=0) + 32 (NumGUIDsInBunch)
//                         + every entry.
static constexpr size_t kGuidBits   = 128;
static constexpr size_t kFlagsBits  = 8;
static constexpr size_t kHeaderBits = 33;

static size_t fstring_bits(size_t chars) { return 32 + 8 * (chars + 1); }

// ─── Reader-side mirror, used to walk what the emitter produced ───────────
struct ParsedEntry {
    FIntrepidNetworkGUID guid;
    uint8_t  flags    = 0;
    std::string path;
    uint32_t checksum = 0;
    std::vector<ParsedEntry> outers;   // empty means "no outer was emitted"
};

static ParsedEntry parse_entry(const uint8_t* data, size_t len, size_t& at) {
    ParsedEntry p;
    p.guid = read_intrepid_guid(data, len, at);
    if (p.guid.ObjectId == 0) return p;              // terminator: stops here
    p.flags = static_cast<uint8_t>(ue5::read_bits(data, len, at, 8));
    if ((p.flags & 0x01) == 0) return p;             // bHasPath clear: no more
    p.outers.push_back(parse_entry(data, len, at));  // recursive outer first
    const int32_t save_num =
        static_cast<int32_t>(ue5::read_bits(data, len, at, 32));
    assert(save_num >= 1 && save_num <= 1024);        // a real FString length
    for (int32_t i = 0; i < save_num; ++i) {
        const uint8_t c = static_cast<uint8_t>(ue5::read_bits(data, len, at, 8));
        if (i + 1 < save_num) p.path.push_back(static_cast<char>(c));  // last is NUL
    }
    if (p.flags & 0x04) {
        p.checksum = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
    }
    return p;
}

int main() {
    // Two paths used by the real callers, counted by hand: 53 and 50 chars.
    const std::string kPcPath =
        "/Game/ThirdPersonCPP/Blueprints/AoCPlayerControllerBP";   // 53
    const std::string kLevelPath =
        "/Game/Levels/Verra_World_Master/Verra_World_Master";      // 50

    // ── write_export_flags: one byte per call, three bits used ──────────
    // The header cites 0x05 (bHasPath+bChecksum) and 0x07
    // (bHasPath+bNoLoad+bChecksum) as the values observed in captured
    // packet #22; all eight combinations must map to the documented bits.
    {
        struct FlagCase { bool has_path; bool no_load; bool checksum; uint8_t expect; };
        const FlagCase cases[] = {
            {false, false, false, 0x00},
            {true,  false, false, 0x01},
            {false, true,  false, 0x02},
            {true,  true,  false, 0x03},
            {false, false, true,  0x04},
            {true,  false, true,  0x05},
            {false, true,  true,  0x06},
            {true,  true,  true,  0x07},
        };
        for (const FlagCase& c : cases) {
            BunchWriter w;
            w.write_bit(1);                       // sentinels the flags must not eat
            PackageMapExporter::write_export_flags(w, c.has_path, c.no_load, c.checksum);
            w.write_bit(1);
            assert(w.bit_pos() == 1 + kFlagsBits + 1);
            size_t at = 1;
            assert(ue5::read_bits(w.data(), w.byte_size(), at, 8) == c.expect);
            assert(ue5::read_bits(w.data(), w.byte_size(), at, 1) == 1);
        }
        // The flags byte is exactly one byte, even with nothing set.
        BunchWriter z;
        PackageMapExporter::write_export_flags(z, false, false, false);
        assert(z.bit_pos() == 8);
        assert(z.byte_size() == 1);
    }

    // ── write_fstring: save_num counts the NUL, so an empty string is 1 ──
    {
        BunchWriter w;
        PackageMapExporter::write_fstring(w, "");
        // 32 (save_num=1) + 8 (the lone NUL) -- not 32, and not 0.
        assert(w.bit_pos() == fstring_bits(0));
        assert(w.bit_pos() == 40);
        size_t at = 0;
        assert(static_cast<int32_t>(ue5::read_bits(w.data(), w.byte_size(), at, 32)) == 1);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 8) == 0);

        BunchWriter one;
        PackageMapExporter::write_fstring(one, "A");
        assert(one.bit_pos() == fstring_bits(1));
        assert(one.bit_pos() == 48);
        size_t at1 = 0;
        assert(static_cast<int32_t>(ue5::read_bits(one.data(), one.byte_size(), at1, 32)) == 2);
        assert(ue5::read_bits(one.data(), one.byte_size(), at1, 8) == 'A');
        assert(ue5::read_bits(one.data(), one.byte_size(), at1, 8) == 0);
        assert(at1 == one.bit_pos());

        BunchWriter full;
        PackageMapExporter::write_fstring(full, kPcPath);
        assert(full.bit_pos() == fstring_bits(kPcPath.size()));
        assert(full.bit_pos() == 32 + 8 * 54);   // 53 chars + NUL = 54 bytes
        size_t atf = 0;
        assert(static_cast<int32_t>(ue5::read_bits(full.data(), full.byte_size(), atf, 32)) == 54);
        for (char ch : kPcPath) {
            assert(ue5::read_bits(full.data(), full.byte_size(), atf, 8) == static_cast<uint8_t>(ch));
        }
        assert(ue5::read_bits(full.data(), full.byte_size(), atf, 8) == 0);
        assert(atf == full.bit_pos());
    }

    // ── write_export_entry: ObjectId == 0 is the terminator ─────────────
    {
        ExportEntry e = ExportEntry::null();
        assert(e.guid.ObjectId == 0 && e.guid.ServerId == 0 && e.guid.Randomizer == 0);
        assert(!e.has_path && !e.no_load && !e.has_checksum);
        assert(e.path.empty() && e.checksum == 0 && e.outer == nullptr);
        assert(!e.guid.is_valid() && e.guid.is_default());

        // A null entry writes its 128 bits and nothing else -- even when it
        // also asks for a path, a flag byte and a checksum.
        ExportEntry sneaky = ExportEntry::asset(0, kPcPath, 0xdeadbeef, true);
        assert(sneaky.has_path && sneaky.has_checksum && sneaky.no_load);
        BunchWriter w;
        const size_t bits = PackageMapExporter::write_export_entry(w, sneaky);
        assert(bits == kGuidBits);
        assert(w.bit_pos() == kGuidBits);
        size_t at = 0;
        const FIntrepidNetworkGUID g = read_intrepid_guid(w.data(), w.byte_size(), at);
        assert(g.ObjectId == 0 && g.ServerId == 0 && g.Randomizer == 0);
        assert(at == w.bit_pos());
        // A default-constructed entry emits exactly the same 128 zero bits.
        BunchWriter w2;
        ExportEntry plain;
        assert(PackageMapExporter::write_export_entry(w2, plain) == kGuidBits);
        for (size_t i = 0; i < kGuidBits; ++i) {
            assert(ue5::read_bits_at(w2.data(), w2.byte_size(), i, 1) == 0);
        }
    }

    // ── ObjectId != 0, bHasPath clear: GUID + flags byte, stop ───────────
    {
        // The flags byte is written BEFORE the bHasPath early return, so
        // no_load / has_checksum still land in it -- and because the return
        // happens first, the checksum itself is never written.
        ExportEntry e;
        e.guid.ObjectId   = 303;
        e.guid.ServerId   = 0xaabbccddu;
        e.guid.Randomizer = 0x11223344u;
        e.has_path        = false;
        e.no_load         = true;
        e.has_checksum    = true;
        e.checksum        = 0xdeadbeef;
        e.path            = kPcPath;   // ignored without bHasPath

        BunchWriter w;
        const size_t bits = PackageMapExporter::write_export_entry(w, e);
        assert(bits == kGuidBits + kFlagsBits);
        assert(bits == 136);
        assert(w.bit_pos() == bits);

        size_t at = 0;
        // Field order is ObjectId low, ObjectId high, ServerId, Randomizer.
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 303u);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 0u);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 0xaabbccddu);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 0x11223344u);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 8) == 0x06);  // bNoLoad|bChecksum
        assert(at == w.bit_pos());
        // Nothing follows: the bHasPath early return means the 32-bit checksum
        // is never emitted, so the same GUID without the checksum request
        // differs in the flags byte alone -- same length, same 16 GUID bytes,
        // and no 4 trailing checksum bytes.
        ExportEntry no_cksum;
        no_cksum.guid         = e.guid;
        no_cksum.has_path     = false;
        no_cksum.no_load      = true;
        no_cksum.has_checksum = false;
        no_cksum.checksum     = 0;
        no_cksum.path         = kPcPath;
        BunchWriter w2;
        assert(PackageMapExporter::write_export_entry(w2, no_cksum) == bits);
        assert(w2.byte_size() == w.byte_size());
        for (size_t i = 0; i < w2.byte_size(); ++i) {
            // Byte 16 is the flags byte; every other byte must match.
            const bool is_flags = (i == kGuidBits / 8);
            assert((w2.data()[i] == w.data()[i]) == !is_flags);
        }
        assert(ue5::read_bits_at(w2.data(), w2.byte_size(), kGuidBits, 8) == 0x02);

        // The plain 0x00 flags case, for the 0x00 boundary.
        ExportEntry bare;
        bare.guid.ObjectId = 1;
        BunchWriter wb;
        assert(PackageMapExporter::write_export_entry(wb, bare) == 136);
        size_t atb = kGuidBits;
        assert(ue5::read_bits(wb.data(), wb.byte_size(), atb, 8) == 0x00);

        // The 64-bit ObjectId is split low half first.
        ExportEntry wide;
        wide.guid.ObjectId = 0x0123456789abcdefull;
        BunchWriter ww;
        assert(PackageMapExporter::write_export_entry(ww, wide) == 136);
        size_t atw = 0;
        assert(ue5::read_bits(ww.data(), ww.byte_size(), atw, 32) == 0x89abcdefu);
        assert(ue5::read_bits(ww.data(), ww.byte_size(), atw, 32) == 0x01234567u);
    }

    // ── bHasPath set with no outer: an explicit 128-bit null terminator ──
    {
        // 128 guid + 8 flags + 128 null terminator + 40 fstring("") = 304.
        ExportEntry e = ExportEntry::asset(7, "");
        assert(e.has_path && !e.no_load && !e.has_checksum);
        BunchWriter w;
        const size_t bits = PackageMapExporter::write_export_entry(w, e);
        assert(bits == kGuidBits + kFlagsBits + kGuidBits + fstring_bits(0));
        assert(bits == 304);

        size_t at = 0;
        assert(read_intrepid_guid(w.data(), w.byte_size(), at).ObjectId == 7);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 8) == 0x01);
        const FIntrepidNetworkGUID term = read_intrepid_guid(w.data(), w.byte_size(), at);
        assert(term.ObjectId == 0 && term.ServerId == 0 && term.Randomizer == 0);
        assert(static_cast<int32_t>(ue5::read_bits(w.data(), w.byte_size(), at, 32)) == 1);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 8) == 0);
        assert(at == w.bit_pos());

        // A hand-built nullptr outer must be byte-identical to an explicitly
        // constructed default ExportEntry used as the outer.
        ExportEntry with_null_outer = ExportEntry::asset(7, "");
        with_null_outer.outer = std::make_unique<ExportEntry>();
        BunchWriter wa;
        assert(PackageMapExporter::write_export_entry(wa, with_null_outer) == bits);
        for (size_t i = 0; i < wa.byte_size(); ++i) {
            assert(wa.data()[i] == w.data()[i]);
        }
    }

    // ── the checksum boundary: nonzero sets bHasNetworkChecksum ──────────
    {
        // checksum == 0 -> 0x01 and 312 bits; checksum == 1 -> 0x05 and 344.
        ExportEntry none = ExportEntry::asset(5, "A", 0, /*no_load=*/false);
        assert(!none.has_checksum);
        BunchWriter wn;
        const size_t n = PackageMapExporter::write_export_entry(wn, none);
        assert(n == kGuidBits + kFlagsBits + kGuidBits + fstring_bits(1));
        assert(n == 128 + 8 + 128 + 48);
        assert(n == 312);
        size_t at = kGuidBits;
        assert(ue5::read_bits(wn.data(), wn.byte_size(), at, 8) == 0x01);

        ExportEntry one = ExportEntry::asset(5, "A", 1, /*no_load=*/false);
        assert(one.has_checksum && one.checksum == 1);
        BunchWriter wo;
        const size_t o = PackageMapExporter::write_export_entry(wo, one);
        assert(o == 128 + 8 + 128 + 48 + 32);
        assert(o == 344);
        size_t ato = 0;
        assert(read_intrepid_guid(wo.data(), wo.byte_size(), ato).ObjectId == 5);
        assert(ue5::read_bits(wo.data(), wo.byte_size(), ato, 8) == 0x05);
        assert(read_intrepid_guid(wo.data(), wo.byte_size(), ato).ObjectId == 0);
        assert(static_cast<int32_t>(ue5::read_bits(wo.data(), wo.byte_size(), ato, 32)) == 2);
        assert(ue5::read_bits(wo.data(), wo.byte_size(), ato, 8) == 'A');
        assert(ue5::read_bits(wo.data(), wo.byte_size(), ato, 8) == 0);
        assert(ue5::read_bits(wo.data(), wo.byte_size(), ato, 32) == 1u);
        assert(ato == wo.bit_pos());
    }

    // ── recursion: guid+flags descend, path+checksum ascend ─────────────
    {
        ExportEntry root = ExportEntry::asset(0x33333333u, "R", 0x33333333u, true);
        ExportEntry mid  = ExportEntry::asset(0x22222222u, "M", 0, true);
        mid.outer = std::make_unique<ExportEntry>(std::move(root));
        ExportEntry leaf = ExportEntry::asset(0x11111111u, "L", 0x11111111u, false);
        leaf.outer = std::make_unique<ExportEntry>(std::move(mid));

        BunchWriter w;
        const size_t bits = PackageMapExporter::write_export_entry(w, leaf);
        // 3 x (128 + 8) + 128 null terminator
        //   + root  "R" 48 + 32 + mid "M" 48 + 0 + leaf "L" 48 + 32 = 744
        assert(bits == 3 * (kGuidBits + kFlagsBits) + kGuidBits
                     + (fstring_bits(1) + 32) + fstring_bits(1)
                     + (fstring_bits(1) + 32));
        assert(bits == 744);

        const uint8_t* d = w.data();
        const size_t len = w.byte_size();
        size_t at = 0;
        const ParsedEntry pl = parse_entry(d, len, at);
        assert(at == bits);
        assert(pl.guid.ObjectId == 0x11111111u);
        assert(pl.flags == 0x05);
        assert(pl.path == "L");
        assert(pl.checksum == 0x11111111u);
        assert(pl.outers.size() == 1);

        const ParsedEntry& pm = pl.outers[0];
        assert(pm.guid.ObjectId == 0x22222222u);
        // mid was built with checksum=0, and ExportEntry::asset sets
        // has_checksum=(checksum != 0), so bit 2 is clear: 0x01|0x02 = 0x03.
        assert(pm.flags == 0x03);              // bHasPath + bNoLoad, no checksum
        assert(pm.path == "M");
        assert(pm.checksum == 0);
        assert(pm.outers.size() == 1);

        const ParsedEntry& pr = pm.outers[0];
        assert(pr.guid.ObjectId == 0x33333333u);
        assert(pr.flags == 0x07);              // bHasPath + bNoLoad + bChecksum
        assert(pr.path == "R");
        assert(pr.checksum == 0x33333333u);
        assert(pr.outers.size() == 1);
        assert(pr.outers[0].guid.ObjectId == 0);   // the null terminator
        assert(pr.outers[0].guid.is_default());
        assert(pr.outers[0].flags == 0);
    }

    // ── the return value is a delta, and it lands mid-byte cleanly ──────
    {
        BunchWriter w;
        w.write_bit(1);
        w.write_bit(1);
        w.write_bit(1);                        // three bits of prior payload
        ExportEntry bare;
        bare.guid.ObjectId = 55;
        const size_t bits = PackageMapExporter::write_export_entry(w, bare);
        assert(bits == 136);
        assert(w.bit_pos() == 3 + 136);
        assert(w.bit_pos() == 139);
        size_t at = 3;
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 55u);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 0u);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 0u);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 0u);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 8) == 0x00);
        assert(at == w.bit_pos());
        // The three sentinel bits ahead of it are untouched.
        for (size_t i = 0; i < 3; ++i) {
            assert(ue5::read_bits_at(w.data(), w.byte_size(), i, 1) == 1);
        }
    }

    // ── write_export_section: header, count, then every entry ───────────
    {
        // The empty section is exactly the 33-bit header.
        BunchWriter empty;
        const std::vector<ExportEntry> none;
        assert(PackageMapExporter::write_export_section(empty, none) == kHeaderBits);
        assert(empty.bit_pos() == 33);
        size_t at0 = 0;
        assert(ue5::read_bits(empty.data(), empty.byte_size(), at0, 1) == 0);  // NetGUID exports
        assert(ue5::read_bits(empty.data(), empty.byte_size(), at0, 32) == 0); // NumGUIDsInBunch
        assert(at0 == empty.bit_pos());

        // One path entry with a null outer and no checksum:
        //   33 + 128 + 8 + 128 + fstring(53) = 33 + 128 + 8 + 128 + 464 = 761.
        BunchWriter one_w;
        std::vector<ExportEntry> one;
        one.push_back(ExportEntry::asset(1012, kPcPath, 0, true));
        assert(one[0].no_load && !one[0].has_checksum);
        const size_t one_bits = PackageMapExporter::write_export_section(one_w, one);
        assert(one_bits == kHeaderBits + kGuidBits + kFlagsBits + kGuidBits
                           + fstring_bits(kPcPath.size()));
        assert(one_bits == 761);

        size_t at1 = 0;
        assert(ue5::read_bits(one_w.data(), one_w.byte_size(), at1, 1) == 0);
        assert(ue5::read_bits(one_w.data(), one_w.byte_size(), at1, 32) == 1);
        const ParsedEntry p1 = parse_entry(one_w.data(), one_w.byte_size(), at1);
        assert(at1 == one_bits);
        assert(p1.guid.ObjectId == 1012);
        assert(p1.flags == 0x03);              // bHasPath + bNoLoad
        assert(p1.path == kPcPath);
        assert(p1.checksum == 0);
        assert(p1.outers.size() == 1);
        assert(p1.outers[0].guid.ObjectId == 0);

        // A null ObjectId still counts toward NumGUIDsInBunch but writes
        // only its 128 bits.
        BunchWriter null_w;
        std::vector<ExportEntry> with_null;
        with_null.push_back(ExportEntry::null());
        assert(PackageMapExporter::write_export_section(null_w, with_null) == 33 + 128);
        size_t atn = 0;
        assert(ue5::read_bits(null_w.data(), null_w.byte_size(), atn, 1) == 0);
        assert(ue5::read_bits(null_w.data(), null_w.byte_size(), atn, 32) == 1);
        assert(parse_entry(null_w.data(), null_w.byte_size(), atn).guid.ObjectId == 0);
        assert(atn == null_w.bit_pos());
    }

    // ── three mixed entries, counted from the parts ─────────────────────
    {
        std::vector<ExportEntry> entries;
        // [0] path + checksum                -> 128+8+128+464+32 = 760
        entries.push_back(ExportEntry::asset(0x0123456789abcdefull, kPcPath,
                                             0xdeadbeef, false));
        // [1] bare NetGUID, no path          -> 128+8             = 136
        ExportEntry bare;
        bare.guid.ObjectId = 303;
        bare.guid.ServerId = 7;
        entries.push_back(std::move(bare));
        // [2] path + no_load + checksum       -> 128+8+128+440+32 = 736
        entries.push_back(ExportEntry::asset(502, kLevelPath, 0xcafebabe, true));

        // The section is the header plus the sum of the entries written alone.
        size_t parts = kHeaderBits;
        for (const ExportEntry& e : entries) {
            BunchWriter solo;
            parts += PackageMapExporter::write_export_entry(solo, e);
        }
        assert(parts == 33 + 760 + 136 + 736);
        assert(parts == 1665);

        BunchWriter w;
        const size_t bits = PackageMapExporter::write_export_section(w, entries);
        assert(bits == parts);
        assert(bits == 1665);

        const uint8_t* d = w.data();
        const size_t len = w.byte_size();
        size_t at = 0;
        assert(ue5::read_bits(d, len, at, 1) == 0);          // bHasRepLayoutExport
        assert(ue5::read_bits(d, len, at, 32) == 3);         // NumGUIDsInBunch
        const size_t after_header = at;
        assert(after_header == kHeaderBits);

        const ParsedEntry a = parse_entry(d, len, at);
        assert(a.guid.ObjectId == 0x0123456789abcdefull);
        assert(a.flags == 0x05);                             // captured pkt#22 value
        assert(a.path == kPcPath);
        assert(a.checksum == 0xdeadbeef);
        assert(a.outers.size() == 1 && a.outers[0].guid.ObjectId == 0);

        const ParsedEntry b = parse_entry(d, len, at);
        assert(b.guid.ObjectId == 303 && b.guid.ServerId == 7);
        assert(b.flags == 0x00);
        assert(b.outers.empty());
        assert(b.path.empty());

        const ParsedEntry c = parse_entry(d, len, at);
        assert(c.guid.ObjectId == 502);
        assert(c.flags == 0x07);                             // captured pkt#22 value
        assert(c.path == kLevelPath);
        assert(c.checksum == 0xcafebabe);
        assert(c.outers.size() == 1 && c.outers[0].guid.ObjectId == 0);

        assert(at == bits);
        // No per-bunch checksum marker follows the last entry: every bit up
        // to the end of the final byte is still zero.
        for (size_t i = bits; i < len * 8; ++i) {
            assert(ue5::read_bits_at(d, len, i, 1) == 0);
        }
    }

    // ── the section honours a non-zero starting bit offset ──────────────
    {
        std::vector<ExportEntry> entries;
        entries.push_back(ExportEntry::asset(1012, kPcPath, 0, true));

        BunchWriter w;
        for (int i = 0; i < 5; ++i) w.write_bit(1);           // 5 bits of prior payload
        const size_t bits = PackageMapExporter::write_export_section(w, entries);
        assert(bits == 761);                                  // still the delta
        assert(w.bit_pos() == 5 + 761);
        assert(w.bit_pos() == 766);

        size_t at = 5;
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 1) == 0);
        assert(ue5::read_bits(w.data(), w.byte_size(), at, 32) == 1);
        const ParsedEntry p = parse_entry(w.data(), w.byte_size(), at);
        assert(at == w.bit_pos());
        assert(p.guid.ObjectId == 1012);
        assert(p.flags == 0x03);
        assert(p.path == kPcPath);
        for (size_t i = 0; i < 5; ++i) {
            assert(ue5::read_bits_at(w.data(), w.byte_size(), i, 1) == 1);
        }
    }

    // ── known_actor / subobject: the named component under a known actor ──
    //   outer: the bare GUID, flags 6 (NoLoad | HasChecksum), no path;
    //   leaf : HasPath | NoLoad = 3, plus HasChecksum = 7 with a checksum.
    {
        const FIntrepidNetworkGUID actor{4001, 7, 9};
        const FIntrepidNetworkGUID comp{4003, 7, 9};

        const ExportEntry bare = ExportEntry::known_actor(actor);
        assert(bare.guid.ObjectId == 4001 && bare.guid.ServerId == 7 && bare.guid.Randomizer == 9);
        assert(!bare.has_path && bare.no_load && bare.has_checksum && !bare.outer);
        {
            BunchWriter w;
            const size_t bits = PackageMapExporter::write_export_entry(w, bare);
            assert(bits == kGuidBits + kFlagsBits);          // no path, no checksum word
            size_t at = 0;
            const ParsedEntry p = parse_entry(w.data(), w.byte_size(), at);
            assert(p.flags == 0x06 && p.path.empty() && p.outers.empty());
        }

        // With a checksum (a stored zero included): flags 7.
        for (const uint32_t cks : {0xA1B2C3D4u, 0u}) {
            const ExportEntry e = ExportEntry::subobject(comp, actor, "InteractableComponent", cks);
            assert(e.has_path && e.no_load && e.has_checksum && e.checksum == cks);
            assert(e.path == "InteractableComponent" && e.guid.ObjectId == 4003);
            assert(e.outer && e.outer->guid.ObjectId == 4001 && !e.outer->has_path && e.outer->no_load &&
                   e.outer->has_checksum && !e.outer->outer);
            BunchWriter w;
            const size_t bits = PackageMapExporter::write_export_entry(w, e);
            assert(bits == kGuidBits + kFlagsBits + (kGuidBits + kFlagsBits) +
                               fstring_bits(std::string("InteractableComponent").size()) + 32);
            size_t at = 0;
            const ParsedEntry p = parse_entry(w.data(), w.byte_size(), at);
            assert(at == w.bit_pos());
            assert(p.flags == 0x07 && p.path == "InteractableComponent" && p.checksum == cks);
            assert(p.outers.size() == 1 && p.outers[0].guid.ObjectId == 4001 && p.outers[0].flags == 0x06);
        }

        // Without one: flags 3, no checksum word.
        {
            const ExportEntry e = ExportEntry::subobject(comp, actor, "CollisionCylinder", std::nullopt);
            assert(e.has_path && e.no_load && !e.has_checksum && e.checksum == 0);
            BunchWriter w;
            const size_t bits = PackageMapExporter::write_export_entry(w, e);
            assert(bits == kGuidBits + kFlagsBits + (kGuidBits + kFlagsBits) +
                               fstring_bits(std::string("CollisionCylinder").size()));
            size_t at = 0;
            const ParsedEntry p = parse_entry(w.data(), w.byte_size(), at);
            assert(at == w.bit_pos());
            assert(p.flags == 0x03 && p.path == "CollisionCylinder" && p.checksum == 0);
            assert(p.outers.size() == 1 && p.outers[0].flags == 0x06);
        }
    }

    std::cout << "package map exporter: 33-bit header, 128-bit GUIDs, "
              << "8-bit flags, path entries at 304/312/344/736/760 bits, "
              << "3-entry section 1665 bits\n";
    return 0;
}
