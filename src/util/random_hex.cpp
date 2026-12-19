#include "util/random_hex.h"

#include <chrono>
#include <functional>
#include <random>
#include <thread>

namespace aoc::util {

// splitmix64's finalizer (Steele, Lea and Flood, "Fast splittable pseudorandom number generators", 2014; the
// constants are Stafford's mix13): a bijective mixer that spreads a few changed input bits over all 64.
uint64_t splitmix64(uint64_t value) {
    value = (value ^ (value >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    value = (value ^ (value >> 27)) * UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31);
}

uint64_t random_seed64(const std::function<uint32_t()>& words) {
    uint64_t mix = 0;
    for (int i = 0; i < 4; ++i)
        mix = splitmix64(mix + static_cast<uint64_t>(words()) + UINT64_C(0x9e3779b97f4a7c15));

    const auto steady = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto system = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    mix = splitmix64(mix ^ static_cast<uint64_t>(steady));
    mix = splitmix64(mix ^ static_cast<uint64_t>(system));
    mix = splitmix64(mix ^ static_cast<uint64_t>(
        std::hash<std::thread::id>{}(std::this_thread::get_id())));
    mix = splitmix64(mix ^ static_cast<uint64_t>(
        reinterpret_cast<uintptr_t>(&mix)));
    return mix == 0 ? UINT64_C(1) : mix;
}

uint64_t random_seed64() {
    std::random_device device;
    return random_seed64([&device] { return device(); });
}

std::string random_hex(size_t digits, const std::function<uint32_t()>& words) {
    uint64_t stream = random_seed64(words);
    if (digits == 0) return std::string();
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(digits);
    bool any_nonzero = false;
    for (size_t i = 0; i < digits; ++i) {
        if (i % 16 == 0) stream = splitmix64(stream + UINT64_C(0x9e3779b97f4a7c15));
        const unsigned digit = static_cast<unsigned>((stream >> (4 * (i % 16))) & 15);
        result.push_back(hex[digit]);
        any_nonzero = any_nonzero || digit != 0;
    }
    if (!any_nonzero) result.back() = '1';
    return result;
}

std::string random_hex(size_t digits) {
    std::random_device device;
    return random_hex(digits, [&device] { return device(); });
}

}  // namespace aoc::util
