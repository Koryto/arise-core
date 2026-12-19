#include "net/npc/npc_root_motion_feed.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace aoc::net {

namespace {

using Clock = std::chrono::steady_clock;

/// Where the montage is over: `began` plus `ends_s`. A length that is not a positive finite number ends the
/// montage where it began, and an absurd one is capped so that the conversion to the clock's ticks stays defined.
Clock::time_point montage_end(const NpcMontageClock& clock) {
    constexpr double kLongestSeconds = 1.0e6;
    const double seconds =
        std::isfinite(clock.ends_s) && clock.ends_s > 0.0 ? (std::min)(clock.ends_s, kLongestSeconds) : 0.0;
    return clock.began + std::chrono::round<Clock::duration>(std::chrono::duration<double>(seconds));
}

bool montage_over(const NpcMontageClock& clock, Clock::time_point now) { return now >= montage_end(clock); }

}  // namespace

double npc_montage_position(const NpcMontageClock& clock, Clock::time_point now) {
    if (now <= clock.began) return 0.0;
    return std::chrono::duration<double>(now - clock.began).count();
}

NpcRootMotionFeed::NpcRootMotionFeed(INpcRootMotionSink& sink) : sink_(sink) {}

void NpcRootMotionFeed::begin(uint64_t actor, uint32_t use, const abilities::CastSectionCatalog::Montage& montage,
                              Clock::time_point began, double ends_s) {
    for (auto it = feeds_.begin(); it != feeds_.end();) {
        if (it->first != actor && montage_over(it->second.clock, began))
            it = feeds_.erase(it);
        else
            ++it;
    }

    const NpcMontageClock clock{began, ends_s};
    // The same use is the same swing only while its montage plays: a creature's use numbers start again when it is
    // made again, so an old feed that never reached `end` must not stand in for the new swing.
    const auto found = feeds_.find(actor);
    if (found != feeds_.end() && found->second.use == use && !montage_over(found->second.clock, began)) {
        found->second.clock = clock;
        return;
    }
    Feed feed;
    feed.use = use;
    feed.montage = montage;
    feed.clock = clock;
    feeds_.insert_or_assign(actor, std::move(feed));
}

void NpcRootMotionFeed::end(uint64_t actor) { feeds_.erase(actor); }

std::optional<protocol::emit::RepRootMotion> NpcRootMotionFeed::attach(uint64_t actor, const std::string& watcher,
                                                                      Clock::time_point now, double x, double y,
                                                                      double z, double yaw, double vx, double vy,
                                                                      double vz) {
    const auto found = feeds_.find(actor);
    if (found == feeds_.end()) return std::nullopt;
    Feed& feed = found->second;
    if (montage_over(feed.clock, now)) {
        feeds_.erase(found);
        return std::nullopt;
    }

    protocol::emit::RepRootMotion block;
    block.active = true;
    block.position = static_cast<float>(npc_montage_position(feed.clock, now));
    block.x = x;
    block.y = y;
    block.z = z;
    block.yaw_deg = yaw;
    block.vx = vx;
    block.vy = vy;
    block.vz = vz;

    // The montage's reference goes to a watcher once per use. A watcher the sink could not give it to stays
    // untold and gets no block at all for this update, so the next update asks again.
    if (feed.told.find(watcher) == feed.told.end()) {
        const auto guid = sink_.montage_for(watcher, feed.montage);
        if (!guid) return std::nullopt;
        block.animation = *guid;
        feed.told.insert(watcher);
    }
    return block;
}

bool NpcRootMotionFeed::active(uint64_t actor, Clock::time_point now) const {
    const auto found = feeds_.find(actor);
    return found != feeds_.end() && !montage_over(found->second.clock, now);
}

}  // namespace aoc::net
