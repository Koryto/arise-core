// The Tier-1 replay patcher rewrites fixed-width properties byte-for-byte: the
// int32/float/1-byte needles each typed add_* helper builds, the anchored
// prefix+suffix copy, the non-overlapping match scan, the real value every
// add_* rule ends up with for max_safe_hits, the count-vs-cap safety abort and
// its quick-fail counter, the expected_hits sanity check, and the exact text of
// every report note are all pinned to values traced from the header.
#include "protocol/tools/replay_property_patcher.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
#include <utility>

using aoc::protocol::tools::PatchReport;
using aoc::protocol::tools::PatchRule;
using aoc::protocol::tools::ReplayPropertyPatcher;

namespace {

// Any type with a `raw` member of a byte container satisfies the apply_all
// template; the real caller passes ReplayData::packets (ReplayPacketInfo).
struct TestPacket {
    std::vector<uint8_t> raw;
};

TestPacket mk(std::vector<uint8_t> bytes) {
    TestPacket p;
    p.raw = std::move(bytes);
    return p;
}

/// The int32 needle the patcher writes is memcpy'd host-endian; read it back
/// with the independent LSB-first bit reader in ue5_primitives.h. At a
/// byte-aligned offset read_bits(32) reproduces the little-endian word.
uint32_t le32(const std::vector<uint8_t>& b, size_t byte_off) {
    size_t at = byte_off * 8;
    return static_cast<uint32_t>(ue5::read_bits(b.data(), b.size(), at, 32));
}

float le32f(const std::vector<uint8_t>& b, size_t byte_off) {
    size_t at = byte_off * 8;
    const uint64_t bits = ue5::read_bits(b.data(), b.size(), at, 32);
    float f = 0.0f;
    std::memcpy(&f, &bits, 4);
    return f;
}

/// n copies of the int32 LE encoding of 1: {01,00,00,00}. Only offsets that are
/// multiples of 4 can match, so n repetitions yield exactly n non-overlapping
/// matches with no accidental shifted hits.
std::vector<uint8_t> ones4(int n) {
    std::vector<uint8_t> v;
    v.reserve(static_cast<size_t>(n) * 4);
    for (int k = 0; k < n; ++k) {
        v.push_back(0x01); v.push_back(0x00);
        v.push_back(0x00); v.push_back(0x00);
    }
    return v;
}

/// The tail of the SAFETY ABORT note, for max_safe_hits == 1 -- the value every
/// add_* rule actually carries (see the aggregate-init note in main). The
/// separator before the count is U+2014 EM DASH; the expected notes below spell
/// it as its UTF-8 bytes so they do not depend on the compiler's source charset.
const char* kAbortTail =
    " matches exceeds max_safe_hits=1 (captured value too generic; patch skipped)";

/// The whole SAFETY ABORT note for a given match count, byte for byte.
std::string abort_note(size_t matches) {
    return "SAFETY ABORT \xE2\x80\x94 " + std::to_string(matches) + kAbortTail;
}

} // namespace

int main() {
    // ── Struct defaults: the field values a default-constructed rule carries ─
    //
    // NOTE: the PatchRule *member* default really is 10, but every rule the
    // patcher holds is built by add_raw's aggregate init
    //     push_back({name, needle, replacement, expected_hits, true})
    // PatchRule's declaration order is name, needle, replacement,
    // expected_hits, max_safe_hits, enabled -- so that trailing `true` lands in
    // max_safe_hits (1) and `enabled` falls back to its `= true` default.
    // Rules therefore run with a cap of 1, not 10; every abort threshold below
    // is derived from that.
    PatchRule def;
    assert(def.name.empty());
    assert(def.needle.empty());
    assert(def.replacement.empty());
    assert(def.expected_hits == -1);   // -1 = don't care
    assert(def.max_safe_hits == 10);   // the struct member default ...
    assert(def.enabled);
    // ... which add_raw's aggregate init never reaches.
    {
        ReplayPropertyPatcher p;
        p.add_int32("probe", 1, 2);
        assert(p.rules()[0].max_safe_hits == 1);
        assert(p.rules()[0].enabled);   // from the `= true` NSDMI, not the `true`
    }

    PatchReport rep_def;
    assert(rep_def.name.empty());
    assert(rep_def.applied_count == 0u);
    assert(rep_def.sanity_ok);        // only cleared by an explicit failure
    assert(rep_def.note.empty());

    // ── add_raw: size guard is a silent skip, not a push_back ───────────────
    {
        ReplayPropertyPatcher p;
        p.add_raw("mismatch", {0x01, 0x02}, {0x03});          // too short
        p.add_raw("mismatch2", {0x01}, {0x02, 0x03});          // too long
        p.add_raw("empty", {}, {});                            // equal, both 0
        p.add_raw("ok", {0xAA}, {0xBB}, 4);
        assert(p.rules().size() == 2u);
        assert(p.enabled_rule_count() == 2u);
        assert(p.rules()[0].name == "empty");
        assert(p.rules()[0].needle.empty() && p.rules()[0].replacement.empty());
        assert(p.rules()[0].max_safe_hits == 1);
        assert(p.rules()[1].name == "ok");
        assert(p.rules()[1].expected_hits == 4);
        assert(p.rules()[1].max_safe_hits == 1);
        assert(p.rules()[1].enabled);
    }

    // ── Typed helpers: the exact needle/replacement bytes they build ─────────
    {
        ReplayPropertyPatcher p;
        p.add_int32("i32", 1, 99);                    // 0x00000063
        p.add_int32("neg", -1, 300);                  // 0xFFFFFF2C
        p.add_uint32("u32", 0x01020304u, 0xA0B0C0D0u);
        p.add_float("f", 1.0f, 2.0f);                 // 0x3F800000 -> 0x40000000
        p.add_int8("i8", -1, 127);
        p.add_int8("i8b", 5, -3);
        p.add_uint8("u8", 0x41, 0x5A);
        assert(p.rules().size() == 7u);

        // 1 is 0x00000001 little-endian; 99 is 0x00000063.
        assert(p.rules()[0].needle == std::vector<uint8_t>({0x01, 0x00, 0x00, 0x00}));
        assert(p.rules()[0].replacement == std::vector<uint8_t>({0x63, 0x00, 0x00, 0x00}));
        // -1 sign-extends to 0xFFFFFFFF; 300 is 0x0000012C.
        assert(p.rules()[1].needle == std::vector<uint8_t>({0xFF, 0xFF, 0xFF, 0xFF}));
        assert(p.rules()[1].replacement == std::vector<uint8_t>({0x2C, 0x01, 0x00, 0x00}));
        // 0x01020304 stored LE.
        assert(p.rules()[2].needle == std::vector<uint8_t>({0x04, 0x03, 0x02, 0x01}));
        assert(p.rules()[2].replacement == std::vector<uint8_t>({0xD0, 0xC0, 0xB0, 0xA0}));
        // 1.0f is 0x3F800000, 2.0f is 0x40000000 — the byte pattern the header's
        // own usage comment passes for a captured float.
        assert(p.rules()[3].needle == std::vector<uint8_t>({0x00, 0x00, 0x80, 0x3F}));
        assert(p.rules()[3].replacement == std::vector<uint8_t>({0x00, 0x00, 0x00, 0x40}));
        // Both 1-byte helpers wrap the value, not the other argument.
        assert(p.rules()[4].needle == std::vector<uint8_t>({0xFF}));
        assert(p.rules()[4].replacement == std::vector<uint8_t>({0x7F}));
        assert(p.rules()[5].needle == std::vector<uint8_t>({0x05}));
        assert(p.rules()[5].replacement == std::vector<uint8_t>({0xFD}));
        assert(p.rules()[6].needle == std::vector<uint8_t>({0x41}));
        assert(p.rules()[6].replacement == std::vector<uint8_t>({0x5A}));
        // All typed helpers default expected_hits to "don't care".
        for (const auto& r : p.rules()) assert(r.expected_hits == -1);
        // ... and every one of them inherits the same cap of 1.
        for (const auto& r : p.rules()) assert(r.max_safe_hits == 1);
    }

    // The 1-byte needle of add_int8 and of add_uint8 agree byte-for-byte, so a
    // swapped argument in either one shows up as a difference against add_raw.
    {
        ReplayPropertyPatcher a, b;
        a.add_int8("x", 0x7E, 0x7F);
        b.add_raw("x", {0x7E}, {0x7F});
        assert(a.rules()[0].needle == b.rules()[0].needle);
        assert(a.rules()[0].replacement == b.rules()[0].replacement);
    }

    // ── add_int32_anchored: prefix and suffix are copied into BOTH sides ────
    {
        ReplayPropertyPatcher p;
        p.add_int32_anchored("anch", {0xAA, 0xBB}, 1, 99, {0xCC, 0xDD});
        p.add_int32_anchored("prefix_only", {0x11}, 7, 8);
        p.add_int32_anchored("bare", {}, 7, 8);
        assert(p.rules().size() == 3u);
        assert(p.rules()[0].needle ==
               std::vector<uint8_t>({0xAA, 0xBB, 0x01, 0x00, 0x00, 0x00, 0xCC, 0xDD}));
        assert(p.rules()[0].replacement ==
               std::vector<uint8_t>({0xAA, 0xBB, 0x63, 0x00, 0x00, 0x00, 0xCC, 0xDD}));
        assert(p.rules()[1].needle ==
               std::vector<uint8_t>({0x11, 0x07, 0x00, 0x00, 0x00}));
        assert(p.rules()[1].replacement ==
               std::vector<uint8_t>({0x11, 0x08, 0x00, 0x00, 0x00}));
        // No prefix and no suffix collapses to the plain 4-byte int32 needle.
        assert(p.rules()[2].needle == std::vector<uint8_t>({0x07, 0x00, 0x00, 0x00}));
        assert(p.rules()[2].replacement == std::vector<uint8_t>({0x08, 0x00, 0x00, 0x00}));
        // Equal sizes keep the rule (the size guard would drop it otherwise).
        assert(p.rules()[0].needle.size() == p.rules()[0].replacement.size());
        // A non-zero cap would let the anchored rule survive; the real 1 does too.
        assert(p.rules()[0].max_safe_hits == 1);
    }

    // ── enabled_rule_count / disable ─────────────────────────────────────────
    {
        ReplayPropertyPatcher p;
        p.add_int32("a", 1, 2);
        p.add_float("b", 1.0f, 2.0f);
        p.add_uint8("c", 0x41, 0x42);
        assert(p.enabled_rule_count() == 3u);
        p.disable("b");
        assert(p.enabled_rule_count() == 2u);
        p.disable("b");                                  // already off, stays off
        assert(p.enabled_rule_count() == 2u);
        p.disable("does_not_exist");                     // no-op
        assert(p.enabled_rule_count() == 2u);
        assert(p.rules()[1].enabled == false);
        assert(p.rules()[0].enabled && p.rules()[2].enabled);
    }

    // disable() clears EVERY rule carrying the name, not just the first.
    {
        ReplayPropertyPatcher p;
        p.add_int32("dup", 1, 2);
        p.add_uint8("dup", 0x41, 0x42);
        p.add_int32("other", 3, 4);
        assert(p.enabled_rule_count() == 3u);
        p.disable("dup");
        assert(p.enabled_rule_count() == 1u);

        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(1)));
        const auto reports = p.apply_all(pk);
        assert(reports.size() == 3u);
        assert(reports[0].name == "dup" && reports[1].name == "dup");
        assert(reports[0].note == "disabled");
        assert(reports[1].note == "disabled");
        assert(reports[0].applied_count == 0u);
        assert(reports[0].sanity_ok);                    // disabled is not a failure
        assert(reports[0].note != "invalid rule");
        assert(reports[2].name == "other");
        // "other" looks for 3; the packet holds 1, so it takes the 0-match path.
        assert(reports[2].note.compare(0, 9, "0 matches") == 0);
        // A disabled rule never touches a packet, even an exact-size hit.
        assert(pk[0].raw == ones4(1));
    }

    // ── The one hit: in-place rewrite, decoded with ue5::read_bits ───────────
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0xAA, 0x01, 0x00, 0x00, 0x00, 0xBB}));
        const auto reports = p.apply_all(pk);
        assert(reports.size() == 1u);
        assert(reports[0].name == "lvl");
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);
        assert(reports[0].note.empty());                // expected_hits == 1, got 1
        // The surrounding context bytes are untouched.
        assert(pk[0].raw.size() == 6u);
        assert(pk[0].raw[0] == 0xAA && pk[0].raw[5] == 0xBB);
        assert(le32(pk[0].raw, 1) == 99u);
    }

    // ── Match scan edges: exact-size packet, too-short packet, empty set ─────
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x01, 0x00, 0x00, 0x00}));     // needle length == raw length
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);          // the i + nsz <= size edge
        assert(reports[0].sanity_ok);
        assert(reports[0].note.empty());
        assert(le32(pk[0].raw, 0) == 99u);
    }
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x01, 0x00, 0x00}));           // one byte short of the needle
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 0u);
        assert(reports[0].sanity_ok);
        assert(reports[0].note.compare(0, 9, "0 matches") == 0);
        assert(pk[0].raw == std::vector<uint8_t>({0x01, 0x00, 0x00}));
    }
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99);
        std::vector<TestPacket> pk;                      // no packets at all
        const auto reports = p.apply_all(pk);
        assert(reports.size() == 1u);
        assert(reports[0].applied_count == 0u);
        assert(reports[0].sanity_ok);
    }

    // A hit in a later packet is found, and a short packet before it is skipped
    // by the raw.size() < needle.size() continue.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x00, 0x01}));                 // too short
        pk.push_back(mk({0xAA, 0xAA}));                 // no hit
        pk.push_back(mk({0x01, 0x00, 0x00, 0x00}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);
        assert(le32(pk[2].raw, 0) == 99u);
        assert(pk[0].raw == std::vector<uint8_t>({0x00, 0x01}));
        assert(pk[1].raw == std::vector<uint8_t>({0xAA, 0xAA}));
    }

    // ── Non-overlapping scan: i += nsz - 1 after every match ─────────────────
    //
    // A 3-byte packet {AA,AA,AA} holds a 2-byte needle at offset 0 only, because
    // the skip lands i on 2, and 2 + 2 > 3 ends the loop. A scan that advanced
    // by one byte would find the shifted hit at offset 1 as well, count 2, and
    // trip the max_safe_hits = 1 abort instead of applying.
    {
        ReplayPropertyPatcher p;
        p.add_raw("aa", {0xAA, 0xAA}, {0xBB, 0xBB}, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0xAA, 0xAA, 0xAA}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);
        assert(reports[0].note.empty());
        // The trailing 0xAA is the one byte the skip refused to rescan.
        assert(pk[0].raw == std::vector<uint8_t>({0xBB, 0xBB, 0xAA}));
    }
    // The count in the abort note is the non-overlapping count: 4 bytes of 0xAA
    // under a 2-byte needle give 2, where a naive every-offset scan gives 3.
    {
        ReplayPropertyPatcher p;
        p.add_raw("aa", {0xAA, 0xAA}, {0xBB, 0xBB});
        std::vector<TestPacket> pk;
        pk.push_back(mk({0xAA, 0xAA, 0xAA, 0xAA}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 0u);
        assert(reports[0].sanity_ok == false);
        // The whole note, byte for byte: 2 non-overlapping matches, not 3.
        assert(reports[0].note == abort_note(2));
        assert(pk[0].raw == std::vector<uint8_t>({0xAA, 0xAA, 0xAA, 0xAA}));
    }
    // 6 bytes of 0xAA: matches at 0, 2, 4 -> 3, where a naive scan gives 5.
    {
        ReplayPropertyPatcher p;
        p.add_raw("aa", {0xAA, 0xAA}, {0xBB, 0xBB});
        std::vector<TestPacket> pk;
        pk.push_back(mk({0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].note == abort_note(3));
        assert(pk[0].raw == std::vector<uint8_t>({0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA}));
    }
    // nsz == 1 makes the skip a no-op (i += 0), so every occurrence is counted:
    // 3 bytes of 0x41 count 3. Skipping by nsz instead would land on offset 2
    // and count only 2.
    {
        ReplayPropertyPatcher p;
        p.add_int8("A", 0x41, 0x5A);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x41, 0x41, 0x41}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].note == abort_note(3));
        assert(reports[0].applied_count == 0u);
        assert(pk[0].raw == std::vector<uint8_t>({0x41, 0x41, 0x41}));
    }
    // nsz == 1 with a single occurrence is the only 1-byte rule that survives.
    {
        ReplayPropertyPatcher p;
        p.add_int8("A", 0x41, 0x5A, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x41, 0x42, 0x43}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);
        assert(pk[0].raw == std::vector<uint8_t>({0x5A, 0x42, 0x43}));
    }

    // ── SAFETY ABORT: match_count > max_safe_hits (1) — the two edges ───────
    //
    // Exactly 1 == max_safe_hits is not "greater than": the rule runs.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(1)));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);         // count pass == apply pass
        assert(reports[0].sanity_ok);
        assert(reports[0].note.empty());
        assert(le32(pk[0].raw, 0) == 99u);
    }
    // 2 > 1 aborts before any byte is written, and the note reports 2.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 2);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(2)));
        const std::vector<uint8_t> before = pk[0].raw;
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 0u);
        assert(reports[0].sanity_ok == false);
        // The whole note, byte for byte, em dash included.
        assert(reports[0].note == abort_note(2));
        assert(pk[0].raw == before);                    // nothing was modified
    }
    // The abort note is reached before the expected_hits check: asking for
    // exactly 2 hits still reports the abort, not a count mismatch.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 2);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(2)));
        const auto reports = p.apply_all(pk);
        assert(reports[0].sanity_ok == false);
        assert(reports[0].note == abort_note(2));
        assert(reports[0].note.find("hit count mismatch") == std::string::npos);
    }

    // ── Pass-1 quick-fail: counting stops at max_safe_hits * 3 + 1 == 4 ─────
    // 40 real matches exist, but the note reports the capped count of 4.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(40)));
        const std::vector<uint8_t> before = pk[0].raw;
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 0u);
        assert(reports[0].note == abort_note(4));  // 1*3 + 1, not 3, 30 or 40
        assert(pk[0].raw == before);
    }
    // 3 matches: not over the quick-fail threshold (3 > 3 is false), so the full
    // count reaches the abort. 4 matches trips the quick-fail first -- both
    // still report the abort, but only 3 proves the cap is 3+1 and not 2+1.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(3)));
        const auto reports = p.apply_all(pk);
        assert(reports[0].sanity_ok == false);
        assert(reports[0].note == abort_note(3));
        assert(reports[0].applied_count == 0u);
    }
    // The counter is per-rule and spans every packet. One hit in each of two
    // packets is 2 overall: a per-packet cap of 1 would have applied to both.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(1)));
        pk.push_back(mk(ones4(1)));
        const std::vector<uint8_t> b0 = pk[0].raw, b1 = pk[1].raw;
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 0u);
        assert(reports[0].note == abort_note(2));  // 1 + 1 across both packets
        assert(pk[0].raw == b0 && pk[1].raw == b1);
    }
    // 2 + 2 across two packets: the second hit of the second packet is the one
    // that pushes the shared counter past max_safe_hits * 3, capping the note.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(2)));
        pk.push_back(mk(ones4(2)));
        const auto reports = p.apply_all(pk);
        assert(reports[0].sanity_ok == false);
        assert(reports[0].note == abort_note(4));
    }

    // ── expected_hits sanity check: match, mismatch, and the -1 / 0 edges ────
    // Only a rule that survives the cap of 1 ever reaches this check, so every
    // count below is 0 or 1.
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 5);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(1)));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok == false);
        assert(reports[0].note == "hit count mismatch (expected 5, got 1)");
    }
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(1)));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);
        assert(reports[0].note.empty());
    }
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 0);
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(1)));
        const auto reports = p.apply_all(pk);
        // 0 is >= 0, so it is a real expectation, and 1 != 0 fails.
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok == false);
        assert(reports[0].note == "hit count mismatch (expected 0, got 1)");
    }
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 0);
        std::vector<TestPacket> pk;                      // zero matches short-circuits
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 0u);
        assert(reports[0].sanity_ok);
        assert(reports[0].note.compare(0, 9, "0 matches") == 0);
        assert(reports[0].note.find("hit count mismatch") == std::string::npos);
    }
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99, 2);
        std::vector<TestPacket> pk;                      // -1 is never compared
        const auto reports = p.apply_all(pk);
        assert(reports[0].sanity_ok);
        assert(reports[0].note.compare(0, 9, "0 matches") == 0);
    }

    // The 0-match note text, pinned around its em-dash separator:
    // "0 matches " + <dash> + " " + "captured_* value likely wrong".
    {
        ReplayPropertyPatcher p;
        p.add_int32("lvl", 1, 99);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0xFF, 0xFF, 0xFF, 0xFF}));
        const auto reports = p.apply_all(pk);
        // The whole note, byte for byte: "0 matches " already carries the
        // leading space, so only the em dash and a space follow it.
        assert(reports[0].note ==
               "0 matches \xE2\x80\x94 " "captured_* value likely wrong");
    }

    // ── "invalid rule": an empty needle is refused at apply time ─────────────
    {
        ReplayPropertyPatcher p;
        p.add_raw("empty", {}, {});
        p.add_int32("lvl", 1, 99, 1);
        assert(p.enabled_rule_count() == 2u);           // still "enabled", just invalid
        std::vector<TestPacket> pk;
        pk.push_back(mk(ones4(1)));
        const auto reports = p.apply_all(pk);
        assert(reports.size() == 2u);
        assert(reports[0].name == "empty");
        assert(reports[0].note == "invalid rule");
        assert(reports[0].applied_count == 0u);
        assert(reports[0].sanity_ok);
        assert(reports[1].name == "lvl");
        assert(reports[1].applied_count == 1u);
        assert(reports[1].sanity_ok);
        // The refused rule's empty needle never ran the scan, so it cannot abort.
        assert(reports[0].note.find("SAFETY ABORT") == std::string::npos);
    }

    // ── Rules are applied in insertion order over shared packet bytes ────────
    {
        ReplayPropertyPatcher p;
        p.add_int32("one_to_seven", 1, 7);
        p.add_int32("seven_to_nine", 7, 9);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x01, 0x00, 0x00, 0x00}));
        const auto reports = p.apply_all(pk);
        assert(reports.size() == 2u);
        assert(reports[0].name == "one_to_seven" && reports[0].applied_count == 1u);
        assert(reports[1].name == "seven_to_nine" && reports[1].applied_count == 1u);
        assert(le32(pk[0].raw, 0) == 9u);               // chained through rule 1
    }
    // Reversed, the second rule never sees the value the first one writes.
    {
        ReplayPropertyPatcher p;
        p.add_int32("seven_to_nine", 7, 9);
        p.add_int32("one_to_seven", 1, 7);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x01, 0x00, 0x00, 0x00}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].name == "seven_to_nine");
        assert(reports[0].applied_count == 0u);
        assert(reports[0].note.compare(0, 9, "0 matches") == 0);
        assert(reports[1].name == "one_to_seven" && reports[1].applied_count == 1u);
        assert(le32(pk[0].raw, 0) == 7u);
    }

    // ── A float patch is a byte-identical 4-byte overwrite ──────────────────
    {
        ReplayPropertyPatcher p;
        p.add_float("hp", 1.0f, 2.0f, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x5A, 0x00, 0x00, 0x80, 0x3F}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);
        assert(pk[0].raw[0] == 0x5A);
        assert(le32(pk[0].raw, 1) == 0x40000000u);      // 2.0f
        assert(le32f(pk[0].raw, 1) == 2.0f);
    }

    // ── An anchored rule replaces only the middle 4 bytes ───────────────────
    {
        ReplayPropertyPatcher p;
        p.add_int32_anchored("anch", {0xAA, 0xBB}, 1, 99, {0xCC, 0xDD}, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0x00, 0xAA, 0xBB, 0x01, 0x00, 0x00, 0x00, 0xCC, 0xDD, 0x00}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);
        // Only the 4 bytes at needle offset 2 change; prefix, suffix and the
        // packet's own first and last bytes are byte-identical.
        assert(pk[0].raw == std::vector<uint8_t>(
            {0x00, 0xAA, 0xBB, 0x63, 0x00, 0x00, 0x00, 0xCC, 0xDD, 0x00}));
        assert(le32(pk[0].raw, 3) == 99u);             // the 4 bytes after 2 prefix
    }
    // A 6-byte packet exactly filled by the 6-byte anchored needle matches at
    // offset 0, applies, and is rewritten in place.
    {
        ReplayPropertyPatcher p;
        p.add_int32_anchored("anch", {0xAA}, 1, 99, {0xBB}, 1);
        std::vector<TestPacket> pk;
        pk.push_back(mk({0xAA, 0x01, 0x00, 0x00, 0x00, 0xBB}));
        const auto reports = p.apply_all(pk);
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);
        assert(pk[0].raw == std::vector<uint8_t>({0xAA, 0x63, 0x00, 0x00, 0x00, 0xBB}));
    }

    // ── format_report ───────────────────────────────────────────────────────
    {
        std::vector<PatchReport> rps;
        PatchReport ok;
        ok.name = "lvl"; ok.applied_count = 3u; ok.sanity_ok = true; ok.note = "";
        PatchReport warned;
        warned.name = "generic"; warned.applied_count = 0u;
        warned.sanity_ok = false; warned.note = "boom";
        PatchReport noted;
        noted.name = "missed"; noted.applied_count = 1u;
        noted.sanity_ok = true; noted.note = "0 matches";
        rps.push_back(ok);
        rps.push_back(warned);
        rps.push_back(noted);

        const std::string expect =
            "  lvl: 3 patch(es)\n"
            "  generic: 0 patch(es) [SANITY WARN: boom]\n"
            "  missed: 1 patch(es) [0 matches]\n";
        assert(ReplayPropertyPatcher::format_report(rps) == expect);

        // sanity_ok false wins over an empty note: the bracket is still emitted.
        PatchReport silent_warn;
        silent_warn.name = "w"; silent_warn.applied_count = 0u;
        silent_warn.sanity_ok = false; silent_warn.note = "";
        std::vector<PatchReport> one{silent_warn};
        assert(ReplayPropertyPatcher::format_report(one) ==
               "  w: 0 patch(es) [SANITY WARN: ]\n");

        // sanity_ok true with an empty note gets no bracket at all.
        std::vector<PatchReport> quiet{ok};
        assert(ReplayPropertyPatcher::format_report(quiet) ==
               "  lvl: 3 patch(es)\n");

        // An empty report list formats to an empty string, not a newline.
        std::vector<PatchReport> none;
        assert(ReplayPropertyPatcher::format_report(none).empty());
    }

    // End to end: a mixed batch keeps one report per rule, in rule order, and
    // the formatted summary carries all four note texts. With the cap at 1 a
    // rule's count is 0 or 1, so "wide" is given a single 7 -- with an
    // expected_hits of 4 it reaches the sanity check and reports a genuine
    // mismatch, while "generic" is given two hits and takes the abort instead.
    {
        ReplayPropertyPatcher p;
        p.add_int32("hit", 1, 99, 1);              // one 1, in pk[0] at offset 0
        p.add_raw("empty", {}, {});               // refused at apply time
        p.add_int32("wide", 7, 70, 4);             // one 7, in pk[0] at offset 4
        p.add_uint32("generic", 0x01020304u, 5);   // 2 hits, in pk[2] at 0 and 4
        p.add_int32("off", 5, 55);                 // never counted: disabled first
        p.disable("off");
        assert(p.rules().size() == 5u);
        assert(p.enabled_rule_count() == 4u);

        std::vector<TestPacket> pk;
        pk.push_back(mk({0x01, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00,
                         0xAA, 0xBB}));
        pk.push_back(mk({0xFF, 0xFF, 0xFF, 0xFF}));   // matches nothing
        pk.push_back(mk({0x04, 0x03, 0x02, 0x01, 0x04, 0x03, 0x02, 0x01}));

        const auto reports = p.apply_all(pk);
        assert(reports.size() == p.rules().size());
        assert(reports.size() == 5u);
        assert(reports[0].name == "hit");
        assert(reports[0].applied_count == 1u);
        assert(reports[0].sanity_ok);                 // expected 1, got 1
        assert(reports[0].note.empty());
        assert(reports[1].name == "empty" && reports[1].note == "invalid rule");
        assert(reports[1].applied_count == 0u);
        assert(reports[2].name == "wide");
        assert(reports[2].applied_count == 1u);
        assert(reports[2].sanity_ok == false);       // expected 4, got 1
        assert(reports[2].note == "hit count mismatch (expected 4, got 1)");
        assert(reports[3].name == "generic");
        assert(reports[3].applied_count == 0u);
        assert(reports[3].sanity_ok == false);       // 2 hits > max_safe_hits 1
        assert(reports[3].note == abort_note(2));
        assert(reports[4].name == "off" && reports[4].note == "disabled");
        assert(reports[4].applied_count == 0u);

        assert(le32(pk[0].raw, 0) == 99u);           // the 1 at offset 0
        assert(le32(pk[0].raw, 4) == 70u);           // the 7 at offset 4
        assert(pk[0].raw.size() == 10u);
        assert(pk[0].raw[8] == 0xAA && pk[0].raw[9] == 0xBB);
        assert(pk[1].raw == std::vector<uint8_t>({0xFF, 0xFF, 0xFF, 0xFF}));
        // The aborted rule left pk[2] byte-for-byte alone.
        assert(pk[2].raw ==
               std::vector<uint8_t>({0x04, 0x03, 0x02, 0x01,
                                      0x04, 0x03, 0x02, 0x01}));

        const std::string expect =
            "  hit: 1 patch(es)\n"
            "  empty: 0 patch(es) [invalid rule]\n"
            "  wide: 1 patch(es) [SANITY WARN: hit count mismatch (expected 4, got 1)]\n"
            "  generic: 0 patch(es) [SANITY WARN: SAFETY ABORT \xE2\x80\x94 2 matches"
            " exceeds max_safe_hits=1 (captured value too generic; patch skipped)]\n"
            "  off: 0 patch(es) [disabled]\n";
        assert(ReplayPropertyPatcher::format_report(reports) == expect);

        const std::string text = ReplayPropertyPatcher::format_report(reports);
        assert(text.find("  hit: 1 patch(es)\n") == 0u);
        assert(text.find("  empty: 0 patch(es) [invalid rule]\n") != std::string::npos);
        assert(text.find("  wide: 1 patch(es) [SANITY WARN: hit count mismatch") !=
               std::string::npos);
        assert(text.find("  off: 0 patch(es) [disabled]\n") != std::string::npos);
        // One line per report, each newline-terminated.
        size_t lines = 0;
        for (char ch : text) if (ch == '\n') ++lines;
        assert(lines == 5u);
        assert(text.back() == '\n');
    }

    std::cout << "replay property patcher: 1-byte int8/uint8 + 4-byte int32/"
                 "/anchored needles, max_safe_hits=1 cap, report notes\n";
    return 0;
}
