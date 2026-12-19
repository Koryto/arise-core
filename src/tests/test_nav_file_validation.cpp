// SandalCore a321daa5 checks encoded counts and remaining bytes before allocating from file headers.
// Arise's file layout differs: guard inline tile sizes and the tile count that sizes Detour's table.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/nav_mesh.h"

#include <DetourAlloc.h>
#include <DetourNavMesh.h>

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

using aoc::world::NavMesh;

namespace {
// A malformed file cannot trigger a large allocation just to discover that its payload is missing. These tiny
// fixtures need less than this for Detour's query nodes; the corrupt tile claims twice as much.
constexpr size_t kAllocationLimit = 2 * 1024 * 1024;

void* bounded_alloc(size_t size, dtAllocHint) {
    assert(size < kAllocationLimit);
    return std::malloc(size);
}

void bounded_free(void* memory) { std::free(memory); }

template <class T>
void put(std::vector<uint8_t>& bytes, const T& value) {
    const auto* begin = reinterpret_cast<const uint8_t*>(&value);
    bytes.insert(bytes.end(), begin, begin + sizeof value);
}

std::vector<uint8_t> file_header(uint32_t count, uint32_t version = NavMesh::kVersion) {
    std::vector<uint8_t> bytes(NavMesh::kMagic, NavMesh::kMagic + 8);
    put(bytes, version);
    put(bytes, uint32_t{1});
    // The agent header is written field by field by src/world/nav_build.cpp:598-610. This is an artificial
    // one-tile grid; agent numbers do not change how the loader checks its encoded counts.
    char name[16] = "Default";
    put(bytes, name);
    put(bytes, 35.f);
    put(bytes, 144.f);
    put(bytes, 100.f);
    const float origin[3] = {};
    put(bytes, origin);
    put(bytes, 1280.f);
    put(bytes, 1280.f);
    put(bytes, int32_t{1});
    put(bytes, int32_t{1024});
    put(bytes, count);
    return bytes;
}

void refused(const std::vector<uint8_t>& bytes) {
    const auto nav = NavMesh::from_bytes(bytes);
    assert(nav.empty() && !nav.problem().empty());
}
}  // namespace

int main() {
    dtAllocSetCustom(bounded_alloc, bounded_free);
    {
        // Broken code sizes the tile table from this count before checking whether any tiles follow it.
        refused(file_header(std::numeric_limits<uint32_t>::max()));
        auto missing = file_header(1);
        refused(missing);
        // Enough bytes remain for one minimum tile record, so this reaches the payload-size guard, separately
        // from the count guard. Broken code requests 4 MiB before its short read fails.
        for (const uint32_t version : {uint32_t{1}, NavMesh::kVersion}) {
            auto large = file_header(1, version);
            put(large, uint32_t{kAllocationLimit * 2});
            large.resize(large.size() + sizeof(dtMeshHeader));
            refused(large);
        }
        auto short_header = file_header(1);
        put(short_header, uint32_t{sizeof(dtMeshHeader) - 1});
        short_header.resize(short_header.size() + sizeof(dtMeshHeader));
        refused(short_header);
        // Count zero remains a valid empty file; the guard must not turn it into a malformed one.
        const auto empty = NavMesh::from_bytes(file_header(0));
        assert(empty.empty() && empty.problem().empty());
    }
    dtAllocSetCustom(nullptr, nullptr);
    std::cout << "test_nav_file_validation: ok\n";
}
