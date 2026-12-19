#pragma once
// An objective's map circles (GameState field 3, ReplicatedObjectiveMarkerClusters; DESIGN.md 2.3.10): the targets a
// counting Kill objective has in the world, grouped by its FObjectiveMarkerSettings into at most `max_clusters`
// circles. Pure: the runtime (runtime/event_runtime.h) hands the points, the sink writes the circles.
//
// PROVEN (retail Grumpy Grem Outbreak, pkt1294): one target alone is one circle centred on it, radius 5000 (the
// settings' min_radius_cm) -- the boss marker sat on the boss placement point to the centimetre.
// INFERRED, the rest (the client's and server's clustering code is not read): points within epsilon of each other
// (2D, x and y) chain into a cluster when one of them has `min_points` within reach (DBSCAN); a point alone is its
// own circle; a circle's centre is its points' mean (weighted_center) or their box's middle, its radius the farthest
// point from the centre, kept within min_radius..max_radius; centres closer than merge_cm join; the biggest clusters
// are kept, by point count.
#include "features/dynamic_events/data/event_types.h"
#include "features/dynamic_events/data/world_event_catalog.h"

#include <cstddef>
#include <vector>

namespace aoc::dynamic_events {

struct MarkerCluster {
    Vec3 centre;
    double radius_cm = 0;
    size_t points = 0;
    bool operator==(const MarkerCluster&) const = default;
};

std::vector<MarkerCluster> cluster_markers(const std::vector<Vec3>& points, const WorldMarkerSettings& settings);

}  // namespace aoc::dynamic_events
