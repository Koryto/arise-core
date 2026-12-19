// Read-ahead demand can change while a file is queued, being read or waiting to be taken. Nothing from an old
// snapshot should reach the navmesh, and an in-flight read still owns one of the bounded worker slots.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/nav_read_ahead.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <iostream>
#include <set>
#include <thread>
#include <vector>

using aoc::world::NavMesh;
using aoc::world::NavReadAhead;

namespace {
NavMesh::RegionFile region(size_t id) {
    NavMesh::RegionFile file;
    file.region = id;
    // A missing file still produces a RegionRead carrying the failure, so these tests need no navmesh asset.
    return file;
}

void cancelled(NavReadAhead& ahead) {
    ahead.replace_wanted({});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (ahead.waiting()) {
        assert(ahead.take().empty());
        assert(std::chrono::steady_clock::now() < deadline);
        std::this_thread::yield();
    }
    assert(ahead.take().empty());
}

void read_all(NavReadAhead& ahead, std::vector<NavMesh::RegionFile> wanted, size_t bound) {
    std::set<size_t> received;
    const size_t expected = wanted.size();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!wanted.empty()) {
        ahead.replace_wanted(wanted);
        assert(ahead.waiting() <= bound);
        for (const auto& read : ahead.take()) {
            const size_t id = NavMesh::region_of(*read);
            const auto it = std::find_if(wanted.begin(), wanted.end(), [id](const auto& file) {
                return file.region == id;
            });
            assert(it != wanted.end());   // no completion from the replaced snapshot
            assert(received.insert(id).second);
            wanted.erase(it);
        }
        assert(std::chrono::steady_clock::now() < deadline);
        std::this_thread::yield();
    }
    assert(received.size() == expected && ahead.waiting() == 0);
}
}  // namespace

int main() {
    {
        NavReadAhead ahead(0);
        assert(ahead.want({region(0)}) == 0 && ahead.waiting() == 0);
        assert(ahead.replace_wanted({region(1)}) == 0 && ahead.take().empty());
    }
    {
        NavReadAhead ahead(2);
        assert(ahead.want({region(0), region(0), region(1), region(2)}) == 2);
        assert(ahead.waiting() == 2);
        // This is valid whether the worker has read neither, one or both old files by now.
        read_all(ahead, {region(1), region(2), region(3)}, 2);
    }
    {
        NavReadAhead ahead(2);
        assert(ahead.replace_wanted({region(4), region(5)}) == 2);
        cancelled(ahead);
        // A region can be wanted again after cancellation; its old result must not remain pending or leak through.
        read_all(ahead, {region(4), region(6)}, 2);
        cancelled(ahead);
    }
    {
        NavReadAhead ahead(1);
        assert(ahead.replace_wanted({region(7)}) == 1);
        ahead.replace_wanted({});
        // Returning while that read is in progress reuses its slot. If cancellation already finished, a new read
        // is queued instead. Either scheduling must return exactly one completion for this request.
        read_all(ahead, {region(7)}, 1);
        cancelled(ahead);
    }
    {
        // One snapshot can contain many tiny chunks. Taking completed reads must refill the two raw-read
        // slots immediately, without waiting for another once-a-second snapshot from the game thread.
        NavReadAhead ahead(2);
        std::vector<NavMesh::RegionFile> wanted;
        for (size_t i = 0; i < 10; ++i) wanted.push_back(region(100 + i));
        assert(ahead.replace_wanted(wanted) == 2);
        std::set<size_t> received;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (received.size() < wanted.size()) {
            assert(ahead.waiting() <= 2);
            for (const auto& read : ahead.take()) {
                const size_t id = NavMesh::region_of(*read);
                assert(id >= 100 && id < 110);
                assert(received.insert(id).second);
            }
            assert(std::chrono::steady_clock::now() < deadline);
            std::this_thread::yield();
        }
        assert(ahead.waiting() == 0 && ahead.take().empty());
    }
    std::cout << "test_nav_read_ahead: ok\n";
}
