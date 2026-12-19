#include "world/boats/ship_radar.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::world::boats {
namespace {

bool valid_candidate(const RadarShipCandidate& candidate) {
    if (candidate.guid == TrackingGuid{}) return false;
    for (const double coord : candidate.where)
        if (!std::isfinite(coord)) return false;
    return std::isfinite(candidate.yaw_deg) && std::isfinite(candidate.max_health);
}

}  // namespace

double ShipRadarPlanner::distance_2d(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1]);
}

bool ShipRadarPlanner::changed_enough(const TrackedShipEntry& sent, const RadarShipCandidate& now) {
    if (sent.owner_name != now.owner_name || sent.max_health != now.max_health) return true;
    const double dx = now.where[0] - sent.where[0];
    const double dy = now.where[1] - sent.where[1];
    const double dz = now.where[2] - sent.where[2];
    if (dx * dx + dy * dy + dz * dz >= kMoveDeadbandCm * kMoveDeadbandCm) return true;
    double turn = std::fmod(std::fabs(static_cast<double>(now.yaw_deg) - static_cast<double>(sent.yaw_deg)), 360.0);
    if (turn > 180.0) turn = 360.0 - turn;
    return turn >= kYawDeadbandDeg;
}

ShipRadarPlan ShipRadarPlanner::plan(const std::map<TrackingGuid, TrackedShipEntry>& current_tracked,
                                     uint32_t next_item_id,
                                     const std::optional<std::array<double, 3>>& radar_origin,
                                     const std::vector<RadarShipCandidate>& candidates) {
    std::map<TrackingGuid, RadarShipCandidate> selected;
    struct Ranked {
        double dist_sq = 0.0;
        const RadarShipCandidate* candidate = nullptr;
    };
    std::vector<Ranked> nearby;
    const double max_range_sq = kRangeCm * kRangeCm;

    // Own afloat ships are always tracked so the owner sees their vessel on the map even while not manning radar
    // (summoning_corsair_ship_in_dock pkt2675, corsair_ship_movement pkt205/7870, corsair_docking pkt1002).
    for (const auto& candidate : candidates) {
        if (!valid_candidate(candidate)) continue;
        if (candidate.is_own) {
            selected.try_emplace(candidate.guid, candidate);
            continue;
        }
        if (!radar_origin) continue;
        const double dx = candidate.where[0] - (*radar_origin)[0];
        const double dy = candidate.where[1] - (*radar_origin)[1];
        const double dist_sq = dx * dx + dy * dy;
        if (dist_sq <= max_range_sq) nearby.push_back({dist_sq, &candidate});
    }

    if (radar_origin && !nearby.empty()) {
        std::sort(nearby.begin(), nearby.end(), [](const Ranked& a, const Ranked& b) {
            if (a.dist_sq != b.dist_sq) return a.dist_sq < b.dist_sq;
            return a.candidate->guid < b.candidate->guid;
        });
        size_t added = 0;
        for (const auto& entry : nearby) {
            if (added >= kMaxRadarShips) break;
            if (selected.try_emplace(entry.candidate->guid, *entry.candidate).second) ++added;
        }
    }

    ShipRadarPlan out;
    out.next_item_id = next_item_id;

    for (const auto& [guid, prev] : current_tracked) {
        if (!selected.count(guid)) out.deleted.push_back(prev.item_id);
    }

    for (const auto& [guid, candidate] : selected) {
        const auto existing = current_tracked.find(guid);
        if (existing != current_tracked.end() && !changed_enough(existing->second, candidate)) {
            // Preserve the last-sent snapshot so sub-deadband drift accumulates against what the client holds.
            out.next_tracked.emplace(guid, existing->second);
            continue;
        }
        const uint32_t item_id = existing != current_tracked.end() ? existing->second.item_id : out.next_item_id++;
        out.changed.push_back(
            ShipRadarChange{item_id, guid, candidate.where, candidate.yaw_deg, candidate.owner_name, candidate.max_health});
        out.next_tracked.emplace(
            guid, TrackedShipEntry{item_id, candidate.where, candidate.yaw_deg, candidate.owner_name, candidate.max_health});
    }

    return out;
}

}  // namespace aoc::world::boats
