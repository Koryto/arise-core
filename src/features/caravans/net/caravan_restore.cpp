// ============================================================================
//  features/caravans/net/caravan_restore.cpp -- see caravan_restore.h and docs/caravans.md (M7.4 slice 4 "as built", the review CR4a).
// ============================================================================
#include "features/caravans/net/caravan_restore.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <exception>
#include <string>

namespace aoc::net {

bool CaravanRestore::begin(TimePoint now) {
    pending_ = true;
    return attempt(now);
}

void CaravanRestore::tick(TimePoint now) {
    if (!pending_ || now < retry_at_) return;
    attempt(now);
}

bool CaravanRestore::attempt(TimePoint now) {
    ++attempts_;
    std::vector<WorldVehicle> world;
    try {
        world = sink_.world_vehicles();
    } catch (const std::exception& error) {
        retry_at_ = now + std::chrono::milliseconds(static_cast<int64_t>(kRetrySeconds * 1000.0));
        spdlog::error("[Caravan] The vehicles of the world could not be read ({}): no caravan stands yet, and the read is tried again every {:.0f} s until it answers (attempt {})", error.what(), kRetrySeconds,
                      attempts_);
        return false;
    }
    pending_ = false;
    const size_t wagons = sink_.stand_wagons(world);
    const size_t piles = sink_.stand_piles(world);
    if (!world.empty())
        spdlog::info("[Caravan] {} vehicle(s) stand in the world after the restart: {} wagon(s) stand again and {} construction pile(s){}", world.size(), wagons, piles,
                     attempts_ > 1 ? fmt::format(" (the read answered at attempt {})", attempts_) : std::string());
    return true;
}

}  // namespace aoc::net
