#pragma once
// Navmesh tile chunks read before walkers reach them (docs/navmesh.md, "Read ahead";
// config/creature-ai.json `navmesh.read_ahead`). Whole-region reads used to stop every player: 100-150 MB,
// a fifth of a second warm and 3.7 s measured on the combat tick. The server hands in its complete player/query
// demand (`replace_wanted`); one thread reads the selected tiles, and the combat tick takes them (`take`) for
// sliced installation (`NavMesh::hand_in`, `hold_ahead`).
//
// The thread touches nothing but the files: `NavMesh::read_region` reads a region off a `RegionFile` copied out on the
// combat thread. The metadata backlog refills as reads are taken. At most `most_waiting` chunks are queued,
// being read or completed at once; that bounds raw payloads without limiting throughput to one demand pass.
#include "world/nav_mesh.h"

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace aoc::world {

class NavReadAhead {
public:
    explicit NavReadAhead(size_t most_waiting = 4) : most_waiting_(most_waiting) {}
    ~NavReadAhead();
    NavReadAhead(const NavReadAhead&) = delete;
    NavReadAhead& operator=(const NavReadAhead&) = delete;

    /// Asks for these regions to be read, in order, as far as there is room: one already asked for, in reading or
    /// read and not taken is skipped. The thread starts on the first ask. How many were taken on.
    size_t want(const std::vector<NavMesh::RegionFile>& files);
    /// The complete current demand: forget queued and completed reads outside it before asking for new ones.
    /// A read already in progress keeps its slot until it returns; it is discarded unless wanted again by then.
    /// How many new reads were queued, within the same `most_waiting` bound as `want`.
    size_t replace_wanted(const std::vector<NavMesh::RegionFile>& files);
    /// The regions read since the last take.
    std::vector<NavMesh::RegionReadPtr> take();
    /// Asked for, in reading or read and not taken.
    size_t waiting() const;

private:
    size_t queue_wanted(const std::vector<NavMesh::RegionFile>& files);
    size_t fill_queue();
    void run();

    const size_t most_waiting_;
    mutable std::mutex mu_;
    std::condition_variable wake_;
    std::deque<NavMesh::RegionFile> queue_;
    std::vector<NavMesh::RegionReadPtr> done_;
    std::set<size_t> pending_;   // regions asked for and not taken yet
    std::set<size_t> wanted_;    // the latest demand; cancelled in-flight reads stay in pending_ until they return
    std::deque<NavMesh::RegionFile> backlog_;   // unqueued metadata; raw reads still share most_waiting_
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace aoc::world
