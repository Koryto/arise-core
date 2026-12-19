#pragma once
// Ship tracking on UActorTrackingComponent::ActorLocations (docs/boats.md 4.16, #1929):
// pure selection, range/cap, deadband, and FastArray delta planning for ships (variant 2,
// FTrackingPropertyBag_ShipMapVisuals) sharing the pawn's ActorTrackingComponent with sport
// fishing grounds (variant 3). No socket, no database, no GameServer.
//
// Retail constants (BP_RadarStation CDO TrackerRegistrations[0] + transport_caravels PCAPs):
//   range 100000 cm (1000 m, 2D from the manned radar station), cap 20 nearest ships,
//   plus the player's own afloat ship whenever afloat (summoning_corsair_ship_in_dock pkt2675,
//   corsair_ship_movement pkt205/7870, corsair_docking pkt1002).
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world::boats {

using TrackingGuid = std::array<uint32_t, 4>;

/// One afloat ship candidate offered to the radar planner (online or parked).
struct RadarShipCandidate {
    TrackingGuid guid{};                // ActiveBoat::character_guid (zero: ignored)
    std::array<double, 3> where{};      // world position in cm
    float yaw_deg = 0.0f;               // heading in degrees
    std::string owner_name;             // raw owner character name (e.g. "Chadnar")
    float max_health = 0.0f;            // ActiveBoat::hull_max
    bool is_own = false;                // belongs to the receiving player (tracked while afloat)
};

/// Last snapshot of one tracked ship accepted by the client on ActorLocations.
struct TrackedShipEntry {
    uint32_t item_id = 0;               // FastArray ReplicationID shared with fishing grounds
    std::array<double, 3> where{};
    float yaw_deg = 0.0f;
    std::string owner_name;
    float max_health = 0.0f;
};

/// Per-connection ship radar state carried on ClientState.
struct ShipRadarState {
    std::map<TrackingGuid, TrackedShipEntry> tracked;
    double next_at = 0.0;               // synchronized seconds for the next rate-limited sync (0: immediate)

    /// Clears all tracked ships and resets the rate limiter (reconnect / session reset).
    void reset() {
        tracked.clear();
        next_at = 0.0;
    }
};

/// One changed or added ship item to emit on ActorLocations.
struct ShipRadarChange {
    uint32_t item_id = 0;
    TrackingGuid guid{};
    std::array<double, 3> where{};
    float yaw_deg = 0.0f;
    std::string owner_name;
    float max_health = 0.0f;
};

/// Result of one radar planning pass. Commit `next_tracked` and `next_item_id` ONLY after the wire send succeeds.
struct ShipRadarPlan {
    std::vector<uint32_t> deleted;
    std::vector<ShipRadarChange> changed;
    std::map<TrackingGuid, TrackedShipEntry> next_tracked;
    uint32_t next_item_id = 1;

    /// True when the plan carries no additions, updates, or deletions.
    bool empty() const { return deleted.empty() && changed.empty(); }
};

/// Pure ship-radar selector and FastArray delta planner.
class ShipRadarPlanner {
public:
    static constexpr double kRangeCm = 100000.0;          // BP_RadarStation TrackerRegistrations[0]: 1000 m (2D)
    static constexpr size_t kMaxRadarShips = 20;          // BP_RadarStation TrackerRegistrations[0]: 20 nearest
    static constexpr double kMoveDeadbandCm = 100.0;      // suppress position jitter < 1 m
    static constexpr double kYawDeadbandDeg = 1.0;        // suppress heading jitter < 1 deg
    static constexpr double kIntervalSeconds = 1.0;       // rate limit between periodic updates

    /// 2D horizontal distance in cm between two world points.
    static double distance_2d(const std::array<double, 3>& a, const std::array<double, 3>& b);

    /// True when a candidate moved/rotated past the deadband or changed owner name / max health relative to `sent`.
    static bool changed_enough(const TrackedShipEntry& sent, const RadarShipCandidate& now);

    /// Plans the FastArray delta from `current_tracked` to the ships visible from `radar_origin` (nullopt when not
    /// manning a radar station). Own afloat ships (`is_own`) are always retained; when `radar_origin` is present, up
    /// to `kMaxRadarShips` nearest non-own ships within `kRangeCm` (2D) are also tracked. `next_item_id` is shared
    /// with sport fishing's `ActorLocations` array and is advanced for newly added ships in the returned plan.
    static ShipRadarPlan plan(const std::map<TrackingGuid, TrackedShipEntry>& current_tracked,
                              uint32_t next_item_id,
                              const std::optional<std::array<double, 3>>& radar_origin,
                              const std::vector<RadarShipCandidate>& candidates);
};

}  // namespace aoc::world::boats
