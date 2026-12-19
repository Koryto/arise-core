#include "world/ground_warmer.h"

namespace aoc::world {

GroundWarmer::GroundWarmer(const StructureCollision& store, double radius_cm)
    : store_(store), radius_(radius_cm), thread_([this] { run(); }) {}

GroundWarmer::~GroundWarmer() { stop(); }

void GroundWarmer::want(std::vector<std::array<double, 2>> places) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stopping_) return;
        wanted_ = std::move(places);
    }
    wake_.notify_one();
}

void GroundWarmer::stop() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        stopping_ = true;
        wanted_.clear();
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    idle_.notify_all();
}

void GroundWarmer::drain() {
    std::unique_lock<std::mutex> lock(mu_);
    idle_.wait(lock, [this] { return stopping_ || (wanted_.empty() && !busy_); });
}

void GroundWarmer::run() {
    for (;;) {
        std::array<double, 2> place{};
        {
            std::unique_lock<std::mutex> lock(mu_);
            busy_ = false;
            idle_.notify_all();
            wake_.wait(lock, [this] { return stopping_ || !wanted_.empty(); });
            if (stopping_) return;
            place = wanted_.back();
            wanted_.pop_back();
            busy_ = true;
        }
        const auto read = store_.prefetch(place[0] - radius_, place[1] - radius_, place[0] + radius_, place[1] + radius_);
        tiles_ += read.tiles;
        meshes_ += read.meshes;
    }
}

}  // namespace aoc::world
