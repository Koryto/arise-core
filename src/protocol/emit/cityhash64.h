#pragma once
// CityHash64 v1.1 (Google; UE's Core/Hash/CityHash.cpp), which is what a
// quest variable's key is: RepQuestVariables names each variable by the
// CityHash64 of its UTF-8 name, "<QuestRecordId>.<Suffix>" or
// "<QuestRecordId>.<ObjectiveRecordId>.<Suffix>" with the ids as signed
// decimal (docs/crafting.md section 1; design generator/
// cityhash.py, which reproduces 7,816 captured keys). Ported from that
// script; test_quest_codec holds it to the 22 keys of rottenrogues pkt202
// and requisition pkt249.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

namespace aoc::protocol::emit {

namespace cityhash_detail {

inline constexpr uint64_t k0 = 0xc3a5c85c97cb3127ULL;
inline constexpr uint64_t k1 = 0xb492b66fbe98f273ULL;
inline constexpr uint64_t k2 = 0x9ae16a3b2f90404fULL;

inline uint64_t fetch64(const unsigned char* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}
inline uint32_t fetch32(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}
inline uint64_t rotate(uint64_t v, int shift) { return shift == 0 ? v : ((v >> shift) | (v << (64 - shift))); }
inline uint64_t shift_mix(uint64_t v) { return v ^ (v >> 47); }
inline uint64_t bswap(uint64_t v) {
    uint64_t out = 0;
    for (int i = 0; i < 8; ++i) out = (out << 8) | ((v >> (8 * i)) & 0xff);
    return out;
}
inline uint64_t hash16(uint64_t u, uint64_t v, uint64_t mul = 0x9ddfea08eb382d69ULL) {
    uint64_t a = (u ^ v) * mul;
    a ^= a >> 47;
    uint64_t b = (v ^ a) * mul;
    b ^= b >> 47;
    return b * mul;
}
inline uint64_t len0to16(const unsigned char* s, size_t n) {
    if (n >= 8) {
        const uint64_t mul = k2 + n * 2;
        const uint64_t a = fetch64(s) + k2;
        const uint64_t b = fetch64(s + n - 8);
        const uint64_t c = rotate(b, 37) * mul + a;
        const uint64_t d = (rotate(a, 25) + b) * mul;
        return hash16(c, d, mul);
    }
    if (n >= 4) {
        const uint64_t mul = k2 + n * 2;
        const uint64_t a = fetch32(s);
        return hash16(n + (a << 3), fetch32(s + n - 4), mul);
    }
    if (n > 0) {
        const uint8_t a = s[0], b = s[n >> 1], c = s[n - 1];
        const uint32_t y = static_cast<uint32_t>(a) + (static_cast<uint32_t>(b) << 8);
        const uint32_t z = static_cast<uint32_t>(n) + (static_cast<uint32_t>(c) << 2);
        return shift_mix(y * k2 ^ z * k0) * k2;
    }
    return k2;
}
inline uint64_t len17to32(const unsigned char* s, size_t n) {
    const uint64_t mul = k2 + n * 2;
    const uint64_t a = fetch64(s) * k1;
    const uint64_t b = fetch64(s + 8);
    const uint64_t c = fetch64(s + n - 8) * mul;
    const uint64_t d = fetch64(s + n - 16) * k2;
    return hash16(rotate(a + b, 43) + rotate(c, 30) + d, a + rotate(b + k2, 18) + c, mul);
}
inline uint64_t len33to64(const unsigned char* s, size_t n) {
    const uint64_t mul = k2 + n * 2;
    uint64_t a = fetch64(s) * k2;
    uint64_t b = fetch64(s + 8);
    const uint64_t c = fetch64(s + n - 24);
    const uint64_t d = fetch64(s + n - 32);
    const uint64_t e = fetch64(s + 16) * k2;
    const uint64_t f = fetch64(s + 24) * 9;
    const uint64_t g = fetch64(s + n - 8);
    const uint64_t h = fetch64(s + n - 16) * mul;
    const uint64_t u = rotate(a + g, 43) + (rotate(b, 30) + c) * 9;
    const uint64_t v = ((a + g) ^ d) + f + 1;
    const uint64_t w = bswap((u + v) * mul) + h;
    const uint64_t x = rotate(e + f, 42) + c;
    const uint64_t y = (bswap((v + w) * mul) + g) * mul;
    const uint64_t z = e + f + c;
    a = bswap((x + z) * mul + y) + b;
    b = shift_mix((z + a) * mul + d + h) * mul;
    return b + x;
}
inline std::pair<uint64_t, uint64_t> weak32(uint64_t w, uint64_t x, uint64_t y, uint64_t z, uint64_t a, uint64_t b) {
    a += w;
    b = rotate(b + a + z, 21);
    const uint64_t c = a;
    a += x;
    a += y;
    b += rotate(a, 44);
    return {a + z, b + c};
}
inline std::pair<uint64_t, uint64_t> weak32(const unsigned char* s, uint64_t a, uint64_t b) {
    return weak32(fetch64(s), fetch64(s + 8), fetch64(s + 16), fetch64(s + 24), a, b);
}

}  // namespace cityhash_detail

inline uint64_t cityhash64(std::string_view text) {
    using namespace cityhash_detail;
    const auto* s = reinterpret_cast<const unsigned char*>(text.data());
    size_t n = text.size();
    if (n <= 32) return n <= 16 ? len0to16(s, n) : len17to32(s, n);
    if (n <= 64) return len33to64(s, n);
    uint64_t x = fetch64(s + n - 40);
    uint64_t y = fetch64(s + n - 16) + fetch64(s + n - 56);
    uint64_t z = hash16(fetch64(s + n - 48) + n, fetch64(s + n - 24));
    auto v = weak32(s + n - 64, n, z);
    auto w = weak32(s + n - 32, y + k1, x);
    x = x * k1 + fetch64(s);
    size_t left = (n - 1) & ~static_cast<size_t>(63);
    do {
        x = rotate(x + y + v.first + fetch64(s + 8), 37) * k1;
        y = rotate(y + v.second + fetch64(s + 48), 42) * k1;
        x ^= w.second;
        y += v.first + fetch64(s + 40);
        z = rotate(z + w.first, 33) * k1;
        v = weak32(s, v.second * k1, x + w.first);
        w = weak32(s + 32, z + w.second, y + fetch64(s + 16));
        std::swap(z, x);
        s += 64;
        left -= 64;
    } while (left != 0);
    return hash16(hash16(v.first, w.first) + shift_mix(y) * k1 + z, hash16(v.second, w.second) + x);
}

}  // namespace aoc::protocol::emit
