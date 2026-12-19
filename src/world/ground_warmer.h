#pragma once
// Reads the structure collision around the players ahead of the creatures that will ask it (world/structure_collision.h
// `prefetch`), on a thread of its own: the lag spike when a player first comes into an area (2026-11-10). The collision is
// read lazily, and a tile's first query read and built it holding the lock every query takes -- tens to a couple of
// hundred milliseconds a tile, the combat pass waiting all that time, and a town or a camp asks a few at once when its
// creatures open, place themselves and start to walk. The warmer reads them first, outside that lock, so the pass finds
// them read.
//
// The combat loop hands it where the players are now (`want`, every couple of seconds); the thread reads `radius_cm`
// around each, one place at a time, the newest wish replacing any it has not got to. Reading what is already read costs a
// look under the lock and nothing more.
#include "world/structure_collision.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <thread>
#include <vector>

namespace aoc::world {

class GroundWarmer {
public:
    /// 400 m: past the 250 m a creature opens at, so a player walking in finds the next ring read.
    static constexpr double kRadiusCm = 40000.0;

    explicit GroundWarmer(const StructureCollision& store, double radius_cm = kRadiusCm);
    ~GroundWarmer();
    GroundWarmer(const GroundWarmer&) = delete;
    GroundWarmer& operator=(const GroundWarmer&) = delete;

    /// Read around these places next (x, y in cm), in place of any not reached yet.
    void want(std::vector<std::array<double, 2>> places);
    /// Stops the thread and waits for it; nothing is read after.
    void stop();
    /// Waits until every place asked for has been read (tests).
    void drain();

    size_t tiles_read() const { return tiles_.load(); }
    size_t meshes_read() const { return meshes_.load(); }

private:
    void run();

    const StructureCollision& store_;
    const double radius_;
    std::mutex mu_;
    std::condition_variable wake_, idle_;
    std::vector<std::array<double, 2>> wanted_;
    bool stopping_ = false, busy_ = false;
    std::atomic<size_t> tiles_{0}, meshes_{0};
    std::thread thread_;
};

}  // namespace aoc::world
