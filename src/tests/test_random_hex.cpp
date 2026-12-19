#undef NDEBUG
#include <cassert>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "util/random_hex.h"

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

std::string_view body(std::string_view source, std::string_view name, std::string_view end_marker) {
    const auto begin = source.find(name);
    assert(begin != std::string_view::npos);
    const auto end = source.find(end_marker, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

void check_hex(const std::string& value, size_t length) {
    assert(value.size() == length);
    for (const char c : value)
        assert((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    if (length != 0) assert(value != std::string(length, '0'));
}

void check_source_pin(std::string_view source, std::string_view name, std::string_view end_marker) {
    const auto code = body(source, name, end_marker);
    assert(code.find("static std::mt19937") == std::string_view::npos);
    assert(code.find("aoc::util::random_hex(32)") != std::string_view::npos);
}

// splitmix64's finalizer, which a spawn's key is mixed with (world/npc_face.h) and which every server process of one world
// must compute alike. The reference generator (Vigna, https://prng.di.unimi.it/splitmix64.c) adds 0x9e3779b97f4a7c15 to its
// state and then mixes, so its outputs for seed 0 are this function at the multiples of that constant; the others were
// computed by an independent implementation of the same two multiplications and three shifts.
void splitmix64_is_the_published_mixer() {
    constexpr uint64_t kGamma = UINT64_C(0x9e3779b97f4a7c15);
    assert(aoc::util::splitmix64(kGamma) == UINT64_C(0xe220a8397b1dcdaf));
    assert(aoc::util::splitmix64(2 * kGamma) == UINT64_C(0x6e789e6aa1b965f4));
    assert(aoc::util::splitmix64(3 * kGamma) == UINT64_C(0x06c45d188009454f));
    assert(aoc::util::splitmix64(4 * kGamma) == UINT64_C(0xf88bb8a8724c81ec));
    // It fixes zero, and a single set bit comes out spread over the word.
    assert(aoc::util::splitmix64(0) == 0);
    assert(aoc::util::splitmix64(1) == UINT64_C(0x5692161d100b05e5));
    assert(aoc::util::splitmix64(UINT64_C(0x8000000000000000)) == UINT64_C(0x25c26ea579cea98a));
    assert(aoc::util::splitmix64(~UINT64_C(0)) == UINT64_C(0xb4d055fcf2cbbd7b));
}

}  // namespace

int main() {
    splitmix64_is_the_published_mixer();

    const std::function<uint32_t()> zeros = [] { return uint32_t{0}; };
    const auto first = aoc::util::random_hex(32, zeros);
    check_hex(first, 32);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto second = aoc::util::random_hex(32, zeros);
    check_hex(second, 32);
    assert(first != second);

    const auto first_seed = aoc::util::random_seed64(zeros);
    assert(first_seed != 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto second_seed = aoc::util::random_seed64(zeros);
    assert(second_seed != 0 && first_seed != second_seed);

    assert(aoc::util::random_hex(0).empty());
    check_hex(aoc::util::random_hex(1), 1);
    check_hex(aoc::util::random_hex(64), 64);

    std::array<std::vector<std::string>, 8> generated;
    std::vector<std::thread> threads;
    for (auto& group : generated) {
        threads.emplace_back([&group] {
            group.reserve(2000);
            for (int i = 0; i < 2000; ++i)
                group.push_back(aoc::util::random_hex(32));
        });
    }
    for (auto& thread : threads) thread.join();
    std::set<std::string> unique;
    for (const auto& group : generated)
        for (const auto& id : group) {
            check_hex(id, 32);
            assert(unique.insert(id).second);
        }
    assert(unique.size() == 16000);

    const std::filesystem::path root = AOC_REPO_ROOT;
    check_source_pin(read_source(root / "src/net/game_server/game_server.h"),
                     "static std::string random_item_instance_id()", "\n    }");
    check_source_pin(read_source(root / "src/services/xclient/xclient_service.h"),
                     "static std::string generate_msg_uuid()", "\n}");
    check_source_pin(read_source(root / "src/services/auth/auth_service.cpp"),
                     "std::string AuthServiceImpl::generate_jwt(", "\n}");

    const auto source_root = root / "src";
    for (const auto& entry : std::filesystem::recursive_directory_iterator(source_root)) {
        if (!entry.is_regular_file()) continue;
        const auto relative = entry.path().lexically_relative(source_root);
        if (*relative.begin() == "tests" || relative == std::filesystem::path("util/random_hex.cpp") ||
            relative == std::filesystem::path("util/random_hex.h")) continue;
        const bool clean = read_source(entry.path()).find("std::random_device") == std::string::npos;
        if (!clean) std::cerr << "std::random_device in " << entry.path().string() << "\n";
        assert(clean);
    }
}
