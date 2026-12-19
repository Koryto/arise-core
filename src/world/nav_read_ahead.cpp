// Holds the bodies of world/nav_read_ahead.h; its file comment explains the thing.
#include "world/nav_read_ahead.h"

#include <algorithm>

namespace aoc::world {

NavReadAhead::~NavReadAhead() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

size_t NavReadAhead::want(const std::vector<NavMesh::RegionFile>& files) {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& file : files) wanted_.insert(file.region);
    return queue_wanted(files);
}

size_t NavReadAhead::replace_wanted(const std::vector<NavMesh::RegionFile>& files) {
    std::lock_guard<std::mutex> lk(mu_);
    wanted_.clear();
    for (const auto& file : files) wanted_.insert(file.region);
    std::erase_if(queue_, [this](const auto& file) {
        if (wanted_.count(file.region)) return false;
        pending_.erase(file.region);
        return true;
    });
    std::erase_if(done_, [this](const auto& read) {
        const size_t region = NavMesh::region_of(*read);
        if (wanted_.count(region)) return false;
        pending_.erase(region);
        return true;
    });
    // Anything still pending outside queue_ and done_ is in read_region. Keeping its slot avoids a second
    // disk read if the player leaves this region and returns before the first read finishes.
    backlog_.clear();
    std::set<size_t> queued;
    for (const auto& file : files)
        if (!pending_.count(file.region) && queued.insert(file.region).second) backlog_.push_back(file);
    return fill_queue();
}

size_t NavReadAhead::queue_wanted(const std::vector<NavMesh::RegionFile>& files) {
    size_t taken = 0;
    for (const auto& file : files) {
        if (pending_.size() >= most_waiting_) break;
        if (!pending_.insert(file.region).second) continue;
        queue_.push_back(file);
        ++taken;
    }
    if (taken && !thread_.joinable()) thread_ = std::thread([this] { run(); });
    if (taken) wake_.notify_one();
    return taken;
}

size_t NavReadAhead::fill_queue() {
    std::vector<NavMesh::RegionFile> next;
    while (!backlog_.empty() && pending_.size() + next.size() < most_waiting_) {
        if (!pending_.count(backlog_.front().region)) next.push_back(std::move(backlog_.front()));
        backlog_.pop_front();
    }
    return queue_wanted(next);
}

std::vector<NavMesh::RegionReadPtr> NavReadAhead::take() {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<NavMesh::RegionReadPtr> out = std::move(done_);
    done_.clear();
    for (const auto& read : out) pending_.erase(NavMesh::region_of(*read));
    // Four raw reads bounds memory. Refill between demand snapshots so tiny chunks are not limited to four/sec.
    fill_queue();
    return out;
}

size_t NavReadAhead::waiting() const {
    std::lock_guard<std::mutex> lk(mu_);
    return pending_.size();
}

void NavReadAhead::run() {
    for (;;) {
        NavMesh::RegionFile file;
        {
            std::unique_lock<std::mutex> lk(mu_);
            wake_.wait(lk, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            file = std::move(queue_.front());
            queue_.pop_front();
        }
        auto read = NavMesh::read_region(file);
        std::lock_guard<std::mutex> lk(mu_);
        if (wanted_.count(file.region)) done_.push_back(std::move(read));
        else {
            pending_.erase(file.region);
            fill_queue();
        }
    }
}

}  // namespace aoc::world
