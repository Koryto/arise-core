// Edges for protocol/wire/level_visibility.h: packed-integer group limit and final-group range, the NAME_None hardcoded filename, the 512-char FString bound, and the documented defaults.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/wire/level_visibility.h"
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <random>
#include <string>
#include <vector>

namespace {
std::atomic<bool> g_count_allocs{false};
std::atomic<size_t> g_alloc_count{0};
}  // namespace

void* operator new(size_t sz) {
    if (g_count_allocs.load(std::memory_order_relaxed))
        g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(sz ? sz : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {

// Bit writer mirroring visibility_detail::Reader: bit i of a field occupies
// data[pos/8] bit (pos%8), least significant bit first, no byte alignment.
struct Bits {
    std::vector<uint8_t> bytes;
    std::size_t n = 0;

    void put(uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            if (n / 8 >= bytes.size()) bytes.resize(n / 8 + 1, uint8_t(0));
            if (((value >> i) & 1u) != 0) bytes[n / 8] |= uint8_t(1u << (n % 8));
            ++n;
        }
    }
    void put_byte(uint32_t b) { put(b, 8); }

    // SerializeIntPacked: 7 payload bits per byte, byte bit 0 = "another group".
    void put_packed(uint32_t v) {
        do {
            put(((v & 0x7fu) << 1) | (v > 0x7fu ? 1u : 0u), 8);
            v >>= 7;
        } while (v != 0);
    }

    // The three leading flag bits: filename-is-package, is-visible, try-make-visible.
    void put_header(bool filename_is_package, bool is_visible, bool try_make_visible) {
        put(filename_is_package ? 1u : 0u, 1);
        put(is_visible ? 1u : 0u, 1);
        put(try_make_visible ? 1u : 0u, 1);
    }

    // name() soft form: hardcoded bit 0, uint32 char count including the NUL,
    // the chars, then the uint32 FName number which the recognizer requires to be 0.
    void put_string(const std::string& s) {
        put(0u, 1);
        put(static_cast<uint32_t>(s.size() + 1), 32);
        for (std::size_t i = 0; i < s.size(); ++i)
            put(static_cast<uint32_t>(static_cast<unsigned char>(s[i])), 8);
        put(0u, 8);
        put(0u, 32);
    }

    // One spare byte past the last used bit keeps end/8 < size for the guard.
    std::vector<uint8_t> finish() {
        if (bytes.size() <= n / 8) bytes.resize(n / 8 + 1, uint8_t(0));
        return bytes;
    }
};

} // namespace

int main() {
    using aoc::wire::LevelVisibility;
    using aoc::wire::read_level_visibility;

    // 1. Declared defaults: nothing visible, nothing to acknowledge.
    {
        LevelVisibility fresh;
        assert(!fresh.filename_is_package && "default filename_is_package");
        assert(!fresh.b_is_visible && "default b_is_visible");
        assert(!fresh.b_try_make_visible && "default b_try_make_visible");
        assert(fresh.visibility_request_id == 0 && "default request id");
        assert(!fresh.needs_ack() && "default needs_ack");
        assert(fresh.package_name.empty() && "default package_name");
        assert(fresh.filename.empty() && "default filename");
    }

    // 2. Control: filename-is-package entry, instigator bit set, 3-group index.
    {
        Bits b;
        b.put_header(true, true, false);
        b.put_string("_Generated_/A");
        b.put(1u, 1);
        b.put_packed(0x00ABCDEFu);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        assert(read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == b.n);
        assert(out.filename_is_package && out.b_is_visible && !out.b_try_make_visible);
        assert(out.package_name == "_Generated_/A");
        assert(out.filename == out.package_name);
        assert(out.visibility_request_id == 0x80ABCDEFu);
        assert(!out.needs_ack());
    }

    // 3. Control: explicit filename, try-make-visible, 4-group index.
    {
        Bits b;
        b.put_header(false, true, true);
        b.put_string("_Generated_/A");
        b.put_string("_Generated_/B");
        b.put(1u, 1);
        b.put_packed(0x01000000u);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        assert(read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == b.n);
        assert(!out.filename_is_package && out.b_is_visible && out.b_try_make_visible);
        assert(out.filename == "_Generated_/B");
        assert(out.visibility_request_id == 0x81000000u);
        assert(out.needs_ack());
    }

    // 4. packed() runs groups at shift 0,7,14,21,28: a sixth group (shift 35)
    //    does not exist in a 32-bit value, so five continuation bytes with a
    //    sixth byte present is malformed and must be rejected, not decoded.
    {
        Bits b;
        b.put_header(true, true, false);
        b.put_string("_Generated_/A");
        b.put(0u, 1);
        for (int i = 0; i < 5; ++i) b.put_byte(0x03);
        b.put_byte(0x02);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        out.package_name = "untouched";
        assert(!read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == 0);
        assert(out.package_name == "untouched");
    }

    // 5. The shift==28 group is the last one that fits: 16 cannot, 15 can.
    //    Group value 16 in a fifth byte is out of range for a uint32 result.
    {
        Bits b;
        b.put_header(true, true, false);
        b.put_string("_Generated_/A");
        b.put(0u, 1);
        for (int i = 0; i < 4; ++i) b.put_byte(0x03);
        b.put_byte(0x20); // (0x20 >> 1) == 16 > 15
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        out.package_name = "untouched";
        assert(!read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == 0);
        assert(out.package_name == "untouched");
    }

    // 6. Same shape, group value 15: the largest fifth group that still fits,
    //    so the index is exactly 0xF0000000 before the instigator bit.
    {
        Bits b;
        b.put_header(true, true, true);
        b.put_string("_Generated_/A");
        b.put(1u, 1);
        for (int i = 0; i < 4; ++i) b.put_byte(0x01);
        b.put_byte(0x1e); // (0x1e >> 1) == 15
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        assert(read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == b.n);
        assert(out.visibility_request_id == 0xF0000000u);
        assert(out.needs_ack());
    }

    // 7. hardcoded FName = NAME_None is the explicit empty filename: the whole
    //    entry decodes, with an empty filename and the cursor at the end.
    {
        Bits b;
        b.put_header(false, true, true);
        b.put_string("_Generated_/A");
        b.put(1u, 1);     // FName hardcoded bit
        b.put_byte(0x00); // SerializeIntPacked(0): NAME_None
        b.put(1u, 1);
        b.put_packed(0x123u);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        assert(read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == b.n);
        assert(!out.filename_is_package);
        assert(out.filename.empty());
        assert(out.visibility_request_id == 0x80000123u);
        assert(out.needs_ack());
    }

    // 8. Any other hardcoded name is unsupported, so packed count 1 is rejected.
    {
        Bits b;
        b.put_header(false, true, true);
        b.put_string("_Generated_/A");
        b.put(1u, 1);
        b.put_byte(0x02); // SerializeIntPacked(1) is not NAME_None
        b.put(1u, 1);
        b.put_packed(0x123u);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        out.package_name = "untouched";
        assert(!read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == 0);
        assert(out.package_name == "untouched");
    }

    // 9. count 512 is the largest accepted FString length: 511 chars plus NUL.
    {
        Bits b;
        b.put_header(false, true, false);
        b.put_string("_Generated_/A");
        b.put(0u, 1);
        b.put(512u, 32);
        for (int i = 0; i < 511; ++i) b.put_byte(uint32_t('A'));
        b.put_byte(0u);
        b.put(0u, 32); // FName number
        b.put(0u, 1);
        b.put_packed(0u);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        assert(read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == b.n);
        assert(out.filename.size() == 511);
    }

    // 10. count 513 is one past the bound, so it is rejected even though the
    //     buffer is long enough to hold the chars it promises.
    {
        Bits b;
        b.put_header(false, true, false);
        b.put_string("_Generated_/A");
        b.put(0u, 1);
        b.put(513u, 32);
        for (int i = 0; i < 512; ++i) b.put_byte(uint32_t('A'));
        b.put_byte(0u);
        b.put(0u, 32);
        b.put(0u, 1);
        b.put_packed(0u);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        out.package_name = "untouched";
        assert(!read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == 0);
        assert(out.package_name == "untouched");
    }

    // 11. A count whose chars run past end is refused by the length guard
    //     before a single char is read.
    {
        Bits b;
        b.put_header(false, true, false);
        b.put_string("_Generated_/A");
        b.put(0u, 1);
        b.put(200u, 32); // 1600 promised char bits, none present
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        out.package_name = "untouched";
        assert(!read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == 0);
        assert(out.package_name == "untouched");
    }

    // 12. Exact minimum-length boundary ("_Generated_/", 12 chars + NUL, 181 bits)
    //     decodes at every bit alignment 0..7, while 11 chars ("_Generated_") fails.
    for (unsigned shift = 0; shift < 8; ++shift) {
        Bits b;
        b.put(0x55u, shift);
        b.put_header(true, true, false);
        b.put_string("_Generated_/");
        b.put(0u, 1);
        b.put_packed(0u);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = shift;
        LevelVisibility out;
        assert(read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == b.n);
        assert(out.package_name == "_Generated_/");
        assert(out.filename == "_Generated_/");
        assert(b.n - shift == 181);
    }
    {
        Bits b;
        b.put_header(true, true, false);
        b.put_string("_Generated_");
        b.put(0u, 1);
        b.put_packed(0u);
        const std::vector<uint8_t> data = b.finish();
        std::size_t pos = 0;
        LevelVisibility out;
        out.package_name = "untouched";
        assert(!read_level_visibility(data.data(), data.size(), b.n, pos, out));
        assert(pos == 0 && out.package_name == "untouched");
    }

    // 13. Scanning every bit offset of non-SULV bunches (including long >SSO FStrings
    //     at every bit alignment and random/zero payloads) must make zero heap allocations.
    {
        std::vector<std::vector<uint8_t>> payloads;
        std::vector<std::size_t> payload_bits;
        for (unsigned shift = 0; shift < 8; ++shift) {
            Bits b;
            b.put(0u, shift);
            b.put_header(true, true, false);
            b.put_string("/Game/Maps/NotAGeneratedStreamingCellPathName");
            b.put(0u, 1);
            b.put_packed(7u);
            payload_bits.push_back(b.n);
            payloads.push_back(b.finish());
        }
        // All-zeros payload (matches hardcoded=0, count=0 at every offset) + random bytes.
        payloads.emplace_back(128, uint8_t(0));
        payload_bits.push_back(128 * 8);
        std::mt19937 rng(0x5017u);
        std::vector<uint8_t> noise(256);
        for (auto& byte : noise) byte = static_cast<uint8_t>(rng() & 0xFFu);
        payloads.push_back(noise);
        payload_bits.push_back(noise.size() * 8);

        LevelVisibility out;
        out.package_name = "untouched";
        g_alloc_count.store(0, std::memory_order_relaxed);
        g_count_allocs.store(true, std::memory_order_relaxed);
        for (std::size_t i = 0; i < payloads.size(); ++i) {
            const auto& data = payloads[i];
            const std::size_t end = payload_bits[i];
            for (std::size_t bit = 0; bit < end; ++bit) {
                std::size_t pos = bit;
                const bool ok = read_level_visibility(data.data(), data.size(), end, pos, out);
                assert(!ok && pos == bit);
            }
        }
        g_count_allocs.store(false, std::memory_order_relaxed);
        const std::size_t allocs = g_alloc_count.load(std::memory_order_relaxed);
        std::cout << "non-SULV bit-scan heap allocs: " << allocs << "\n";
        assert(allocs == 0 && "rejected bit offsets must not heap-allocate");
        assert(out.package_name == "untouched");
    }

    std::cout << "level visibility edge tests passed\n";
    return 0;
}
