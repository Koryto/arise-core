#include "features/dynamic_events/runtime/event_markers.h"

#include <algorithm>
#include <cmath>
#include <deque>

namespace aoc::dynamic_events {

namespace {

double flat_distance(const Vec3& a, const Vec3& b) { return std::hypot(a.x - b.x, a.y - b.y); }

MarkerCluster circle_of(const std::vector<Vec3>& points, const std::vector<size_t>& members,
                        const WorldMarkerSettings& s) {
    MarkerCluster out;
    out.points = members.size();
    if (s.weighted_center) {
        for (const auto i : members) {
            out.centre.x += points[i].x;
            out.centre.y += points[i].y;
            out.centre.z += points[i].z;
        }
        const auto n = static_cast<double>(members.size());
        out.centre = {out.centre.x / n, out.centre.y / n, out.centre.z / n};
    } else {
        Vec3 low = points[members.front()], high = low;
        for (const auto i : members) {
            low = {std::min(low.x, points[i].x), std::min(low.y, points[i].y), std::min(low.z, points[i].z)};
            high = {std::max(high.x, points[i].x), std::max(high.y, points[i].y), std::max(high.z, points[i].z)};
        }
        out.centre = {(low.x + high.x) / 2, (low.y + high.y) / 2, (low.z + high.z) / 2};
    }
    double reach = 0;
    for (const auto i : members) reach = std::max(reach, flat_distance(out.centre, points[i]));
    const double low = std::max(0.0, s.min_radius_cm);
    const double high = std::max(low, s.max_radius_cm);
    out.radius_cm = std::clamp(reach, low, high);
    return out;
}

}  // namespace

std::vector<MarkerCluster> cluster_markers(const std::vector<Vec3>& points, const WorldMarkerSettings& s) {
    const size_t n = points.size();
    if (!n) return {};
    // DBSCAN on x and y.
    std::vector<std::vector<size_t>> near(n);
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j)
            if (flat_distance(points[i], points[j]) <= s.epsilon_cm) {
                near[i].push_back(j);
                near[j].push_back(i);
            }
    const size_t min_points = static_cast<size_t>(std::max(1, s.min_points));
    const auto core = [&](size_t i) { return near[i].size() + 1 >= min_points; };
    std::vector<int> label(n, -1);
    int next = 0;
    for (size_t i = 0; i < n; ++i) {
        if (label[i] != -1 || !core(i)) continue;
        label[i] = next;
        std::deque<size_t> queue{i};
        while (!queue.empty()) {
            const size_t p = queue.front();
            queue.pop_front();
            if (!core(p)) continue;
            for (const auto q : near[p])
                if (label[q] == -1) {
                    label[q] = next;
                    queue.push_back(q);
                }
        }
        ++next;
    }
    for (size_t i = 0; i < n; ++i)
        if (label[i] == -1) label[i] = next++;  // a point alone: a circle of its own
    std::vector<std::vector<size_t>> groups(static_cast<size_t>(next));
    for (size_t i = 0; i < n; ++i) groups[static_cast<size_t>(label[i])].push_back(i);

    // Centres closer than merge_cm join, until none are.
    for (bool merged = true; merged;) {
        merged = false;
        std::vector<MarkerCluster> circles;
        for (const auto& g : groups) circles.push_back(circle_of(points, g, s));
        for (size_t a = 0; a < groups.size() && !merged; ++a)
            for (size_t b = a + 1; b < groups.size() && !merged; ++b)
                if (flat_distance(circles[a].centre, circles[b].centre) < s.merge_cm) {
                    groups[a].insert(groups[a].end(), groups[b].begin(), groups[b].end());
                    groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(b));
                    merged = true;
                }
    }
    std::vector<MarkerCluster> out;
    for (const auto& g : groups) out.push_back(circle_of(points, g, s));
    std::sort(out.begin(), out.end(), [](const MarkerCluster& a, const MarkerCluster& b) {
        if (a.points != b.points) return a.points > b.points;
        if (a.centre.x != b.centre.x) return a.centre.x < b.centre.x;
        return a.centre.y < b.centre.y;
    });
    if (s.max_clusters > 0 && out.size() > static_cast<size_t>(s.max_clusters))
        out.resize(static_cast<size_t>(s.max_clusters));
    return out;
}

}  // namespace aoc::dynamic_events
