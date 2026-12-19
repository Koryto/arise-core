#pragma once
// Who takes part in each world-event run (DESIGN.md D3, 2.3.8), per connection. Pure: the server settles each
// connection with its position once an upkeep step (`settle`) and sends what the changes say.
//
//  * A player joins by being inside the slot place's extents (x and y; INFERRED: the zone is drawn flat on the map)
//    or within the marker radius of its centre: either will do (a place without extents: the circle alone).
//    The circle is the zone field 2 draws for a participant (the slot's marker radius), and retail's own spawn data
//    stands kill targets in it outside the extents: Innocent Favor's 20 highwaymen by the bridge, up to 195 m from
//    Cordanin Crossroads, whose extents reach 44-51 m (#1158). They leave only once 10% outside that (the box grown
//    by 10% of its size about its centre, or 1.1 times the radius), so the edge does not flicker.
//  * A legacy EventTracker as the area (2026-11-23, `EventArea::of_trackers`, approximation legacy_event_tracker): the
//    shapes of the same-named pre-V2 event (CacheDB t112 -> t117 -> t118; WorldEvent::trackers) -- spheres and capsules
//    as their radius, boxes by their half extents turned by yaw, all flat on the map -- at the legacy origin, with the
//    marker circle, in place of the place's extents, when they hold at least as many of the run's creatures as the
//    place's area (EventRuntime::tracker_area). Boundless: no area limit. Retail's AoCQuestTriggerVolume is spawned server-side, its extent not in the client: INFERRED. The leave
//    bound grows each shape by 10% as above.
//  * Leave Event (951) leaves and marks the player ignored for that run: they do not join it again ("you will not be
//    able to rejoin", the retail dialog, VIDEO.md).
//  * The dead stay members until they respawn ([critique 12]): no leave is taken while dead, and a dead player who is
//    not a member does not join. A respawn outside leaves, without the ignore mark, so walking back in rejoins.
//  * A hidden controller (no title) counts everyone who settles (the `Everyone` area; INFERRED, retail counts by
//    level zone, DESIGN.md 2.3.8): no toast and no tracker go to them. A hidden creature event at a point (M4b:
//    Kingfish) counts its place, as a titled one does, still with no toast and no tracker (EventRuntime::start).
//  * The ids the server sent a member for a run (fields 2/3/4 ReplicationIDs) are kept, and handed back when they
//    leave, so the deletes name them.
#include "features/dynamic_events/data/event_types.h"
#include "features/dynamic_events/data/world_event_catalog.h"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::dynamic_events {

struct EventArea {
    enum class Kind { Extents, Radius, Everyone, Shapes } kind = Kind::Radius;
    /// Shapes: a legacy EventTracker's circle (SphereArea, CapsuleArea: its radius) or box (BoxArea: half extents x
    /// and y, turned by yaw), flat on the map like the rest (x and y; INFERRED).
    struct Shape {
        bool box = false;
        double cx = 0, cy = 0, radius_cm = 0, half_x = 0, half_y = 0, yaw_deg = 0;
    };
    std::vector<Shape> shapes;  // Shapes: inside any of them
    double min_x = 0, max_x = 0, min_y = 0, max_y = 0;  // Extents
    double cx = 0, cy = 0, radius_cm = 0;              // Radius, and Extents' circle (the centre of either)
    bool has_z = false;                                 // #1076: underground cave Z bounds
    double min_z = 0, max_z = 0;
    /// Inside the area grown by `grow` (1.0: the area itself; 1.1: the leave bound). Extents: the box or the circle.
    bool inside(double x, double y, double grow = 1.0, std::optional<double> z = std::nullopt) const;
    /// A slot's area: its place's extents with the marker radius about `centre`, else that circle alone.
    static EventArea of(const WorldLocation* location, const Vec3& centre, double radius_cm);
    static EventArea everyone() { return EventArea{Kind::Everyone}; }
    /// A legacy event's EventTracker shapes (WorldEvent::trackers) at `origin`, each moved by its offset (not turned:
    /// the legacy origin's facing is not in the data). Any Boundless one: everyone. The trackers of every stage are
    /// one area (a stage's own shape is not followed). Box extents are half sizes, UE's convention (INFERRED).
    static EventArea of_trackers(const std::vector<WorldTracker>& trackers, const Vec3& origin);
    /// Restricts membership vertically to `[min_z_cm, max_z_cm]` (grown by `grow` about its midpoint).
    EventArea with_z(double min_z_cm, double max_z_cm) const;
    /// The same area moved by (dx, dy, dz) (`!worldevent start ... here`).
    EventArea moved(double dx, double dy, double dz = 0.0) const;
};

enum class LeaveReason { WalkedOut, Respawned, LeaveButton, Ended, Disconnected };
const char* leave_reason_name(LeaveReason reason);

class EventMembership {
public:
    static constexpr double kLeaveGrow = 1.1;

    struct Change {
        uint64_t run = 0;
        std::string key;
        bool joined = false;
        LeaveReason reason = LeaveReason::WalkedOut;  // a leave's
        std::vector<uint32_t> sent;                   // a leave's: the ids to delete
    };

    void open(uint64_t run, const EventArea& area);
    /// The run ends: every member, as leaves with reason Ended.
    std::vector<Change> close(uint64_t run);
    /// One connection's place now: the joins and leaves it makes, in run order.
    std::vector<Change> settle(const std::string& key, double x, double y, bool alive,
                               std::optional<double> z = std::nullopt);
    /// Leave Event (951) for one run: the leave, and the player is ignored for it. Nothing when not a member.
    std::optional<Change> leave_request(const std::string& key, uint64_t run);
    /// The connection is gone: the runs it was a member of (nothing is sent to it).
    std::vector<uint64_t> disconnect(const std::string& key);

    bool member(uint64_t run, const std::string& key) const;
    bool ignored(uint64_t run, const std::string& key) const;
    size_t count(uint64_t run) const;
    std::vector<std::string> members(uint64_t run) const;
    std::vector<uint64_t> runs_of(const std::string& key) const;
    const EventArea* area(uint64_t run) const;

    /// The ids sent to a member for a run; replaced each time.
    void remember_sent(uint64_t run, const std::string& key, std::vector<uint32_t> ids);
    std::vector<uint32_t> sent(uint64_t run, const std::string& key) const;

private:
    struct Member {
        std::vector<uint32_t> sent;
    };
    struct Run {
        EventArea area;
        std::map<std::string, Member> members;
        std::set<std::string> ignored;
    };
    Change leave(uint64_t run, Run& r, const std::string& key, LeaveReason reason);
    std::map<uint64_t, Run> runs_;
    std::set<std::string> dead_;
};

}  // namespace aoc::dynamic_events
