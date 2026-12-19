#include "features/combat/data/target_geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace aoc::combat {
namespace {

using Point = TargetGeometryPoint;
using Rotation = TargetGeometryRotation;

// CL439850 gather protocol-ref selects 10 cm for server NetMode 1/2.
// Component bounds protocol-ref uses this float for the capsule's XY OBB.
// See docs/cleric-fixes.md; raw native probes remain local.
constexpr double kServerExpansionCm = kServerTargetExpansionCm;
constexpr float kCapsuleBoxFactor = 0.7071067690849304f;
constexpr float kDegreesToRadians = 0.01745329238474369f;

Point add(Point a, Point b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Point subtract(Point a, Point b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Point multiply(Point a, double scale) { return {a.x * scale, a.y * scale, a.z * scale}; }
double dot(Point a, Point b) { return (a.x * b.x + a.y * b.y) + a.z * b.z; }
Point cross(Point a, Point b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Point inverse_rotate(Rotation q, Point value) {
    // UE component transforms carry unit quaternions. Keep the native
    // quaternion rotation rather than reducing the component to yaw.
    const Point inverse{-q.x, -q.y, -q.z};
    const auto twice_cross = multiply(cross(inverse, value), 2);
    return add(value, add(multiply(twice_cross, q.w), cross(inverse, twice_cross)));
}
Point rotate(Rotation q, Point value) { return inverse_rotate({-q.x, -q.y, -q.z, q.w}, value); }
bool finite(Point value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); }
bool finite(Rotation value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) && std::isfinite(value.w);
}
bool valid_extents(Point value) { return finite(value) && value.x >= 0 && value.y >= 0 && value.z >= 0; }
double coordinate(Point value, size_t index) { return index == 0 ? value.x : index == 1 ? value.y : value.z; }

double segment_distance_squared(Point point, Point begin, Point end) {
    const auto direction = subtract(end, begin);
    const double length_squared = dot(direction, direction);
    const double parameter = length_squared > 0 ? std::clamp(dot(subtract(point, begin), direction) / length_squared, 0.0, 1.0) : 0;
    const auto delta = subtract(point, add(begin, multiply(direction, parameter)));
    return dot(delta, delta);
}

double point_box_distance_squared(Point point, Point extent) {
    const Point outside{std::max(0.0, std::abs(point.x) - extent.x),
                        std::max(0.0, std::abs(point.y) - extent.y),
                        std::max(0.0, std::abs(point.z) - extent.z)};
    return dot(outside, outside);
}

double segment_box_distance_squared(Point begin, Point end, Point extent) {
    const auto direction = subtract(end, begin);
    // Distance to an AABB is quadratic between successive face crossings.
    // Minimise each piece, including interior points of a capsule segment.
    std::array<double, 8> boundaries{};
    size_t count = 2;
    boundaries[1] = 1;
    for (size_t axis = 0; axis != 3; ++axis) {
        const double velocity = coordinate(direction, axis);
        if (velocity == 0) continue;
        for (const double face : {-coordinate(extent, axis), coordinate(extent, axis)}) {
            const double parameter = (face - coordinate(begin, axis)) / velocity;
            if (parameter > 0 && parameter < 1) boundaries[count++] = parameter;
        }
    }
    std::sort(boundaries.begin(), boundaries.begin() + count);
    double best = std::min(point_box_distance_squared(begin, extent), point_box_distance_squared(end, extent));
    for (size_t interval = 1; interval < count; ++interval) {
        const double low = boundaries[interval - 1], high = boundaries[interval];
        const double middle = (low + high) * .5;
        double quadratic = 0, linear = 0;
        for (size_t axis = 0; axis != 3; ++axis) {
            const double start = coordinate(begin, axis), velocity = coordinate(direction, axis);
            const double at = start + velocity * middle, limit = coordinate(extent, axis);
            if (at >= -limit && at <= limit) continue;
            const double offset = start - (at > limit ? limit : -limit);
            quadratic += velocity * velocity;
            linear += velocity * offset;
        }
        const double closest = quadratic > 0 ? std::clamp(-linear / quadratic, low, high) : low;
        best = std::min(best, point_box_distance_squared(add(begin, multiply(direction, closest)), extent));
    }
    return best;
}

bool box_meets_polyhedron(Point extent, const std::vector<Point>& vertices, const std::vector<uint32_t>& triangles) {
    if (vertices.size() < 4 || triangles.size() < 12 || triangles.size() % 3) return false;
    for (const auto point : vertices) if (!finite(point)) return false;
    for (const auto index : triangles) if (index >= vertices.size()) return false;
    const auto separates = [&](Point axis) {
        if (dot(axis, axis) == 0) return false;
        double low = dot(vertices.front(), axis), high = low;
        for (const auto point : vertices) {
            const double projected = dot(point, axis);
            low = std::min(low, projected);
            high = std::max(high, projected);
        }
        const double radius = std::abs(axis.x) * extent.x + std::abs(axis.y) * extent.y + std::abs(axis.z) * extent.z;
        return low > radius || high < -radius;
    };
    constexpr std::array<Point, 3> axes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    for (const auto axis : axes) if (separates(axis)) return false;
    for (size_t at = 0; at < triangles.size(); at += 3) {
        const auto a = vertices[triangles[at]], b = vertices[triangles[at + 1]], c = vertices[triangles[at + 2]];
        if (separates(cross(subtract(b, a), subtract(c, a)))) return false;
        for (const auto edge : {subtract(b, a), subtract(c, b), subtract(a, c)})
            for (const auto axis : axes) if (separates(cross(edge, axis))) return false;
    }
    return true;
}

double triangle_distance_squared(Point point, Point a, Point b, Point c) {
    const auto edge_b = subtract(b, a), edge_c = subtract(c, a), delta = subtract(point, a);
    const double bb = dot(edge_b, edge_b), bc = dot(edge_b, edge_c), cc = dot(edge_c, edge_c);
    const double db = dot(delta, edge_b), dc = dot(delta, edge_c);
    const double determinant = bb * cc - bc * bc;
    if (determinant > 0) {
        const double along_b = (db * cc - dc * bc) / determinant;
        const double along_c = (dc * bb - db * bc) / determinant;
        if (along_b >= 0 && along_c >= 0 && along_b + along_c <= 1) {
            const auto distance = subtract(delta, add(multiply(edge_b, along_b), multiply(edge_c, along_c)));
            return dot(distance, distance);
        }
    }
    return std::min({segment_distance_squared(point, a, b), segment_distance_squared(point, a, c),
                     segment_distance_squared(point, b, c)});
}

bool sphere_meets_convex(Point point, double radius, const TargetCollisionPrimitive& primitive) {
    const auto& vertices = primitive.vertices;
    const auto& indices = primitive.triangle_indices;
    if (vertices.size() < 4 || indices.size() < 12 || indices.size() % 3) return false;
    Point interior;
    for (const auto vertex : vertices) {
        if (!finite(vertex)) return false;
        interior = add(interior, vertex);
    }
    interior = multiply(interior, 1.0 / static_cast<double>(vertices.size()));
    bool inside = true, valid_face = false;
    for (size_t index = 0; index < indices.size(); index += 3) {
        if (indices[index] >= vertices.size() || indices[index + 1] >= vertices.size() || indices[index + 2] >= vertices.size()) return false;
        const auto a = vertices[indices[index]], b = vertices[indices[index + 1]], c = vertices[indices[index + 2]];
        if (triangle_distance_squared(point, a, b, c) <= radius * radius) return true;
        const auto normal = cross(subtract(b, a), subtract(c, a));
        if (dot(normal, normal) == 0) continue;
        valid_face = true;
        const double reference_side = dot(subtract(interior, a), normal);
        const double target_side = dot(subtract(point, a), normal);
        if ((reference_side < 0 && target_side > 0) || (reference_side > 0 && target_side < 0)) inside = false;
    }
    return valid_face && inside;
}

bool axis_meets_box(Point apex, Point axis, Point extents, double minimum, double maximum) {
    // Match the quick axis admission actually called by protocol-ref,
    // including its [0,1] parameter and 0.1 cm expanded face checks. The
    // native caller supplies unit axis as Direction to protocol-ref.
    const auto begin = add(apex, multiply(axis, minimum));
    const auto end = add(apex, multiply(axis, maximum));
    std::array<double, 3> times{};
    bool outside = false;
    for (size_t index = 0; index != 3; ++index) {
        const double origin = coordinate(begin, index), finish = coordinate(end, index);
        const double direction = coordinate(axis, index);
        const double extent = coordinate(extents, index);
        if (origin < -extent) {
            if (-extent > finish) return false;
            outside = true;
            times[index] = (-extent - origin) / direction;
        } else if (origin > extent) {
            if (extent < finish) return false;
            outside = true;
            times[index] = (extent - origin) / direction;
        }
    }
    if (!outside) return true;
    const double time = std::max({times[0], times[1], times[2]});
    if (time < 0 || time > 1) return false;
    const auto point = add(begin, multiply(axis, time));
    // protocol-ref loads this exact widened float constant as double.
    constexpr double margin = 0.10000000149011612;
    for (size_t index = 0; index != 3; ++index)
        if (coordinate(point, index) <= -coordinate(extents, index) - margin
            || coordinate(point, index) >= coordinate(extents, index) + margin) return false;
    return true;
}

struct Polygon {
    std::array<Point, 8> points{};
    size_t count = 0;
};

Polygon clip(Polygon polygon, Point axis, double height, bool keep_above) {
    Polygon result;
    if (!polygon.count) return result;
    auto previous = polygon.points[polygon.count - 1];
    double previous_distance = dot(axis, previous) - height;
    if (!keep_above) previous_distance = -previous_distance;
    for (size_t index = 0; index != polygon.count; ++index) {
        const auto current = polygon.points[index];
        double current_distance = dot(axis, current) - height;
        if (!keep_above) current_distance = -current_distance;
        if ((previous_distance >= 0) != (current_distance >= 0)) {
            // Intersection of an edge and the axial clipping plane. This
            // also creates the frustum cap edges on each clipped box face.
            const auto point = multiply(subtract(multiply(previous, current_distance),
                                                 multiply(current, previous_distance)),
                                        1 / (current_distance - previous_distance));
            result.points[result.count++] = point;
        }
        if (current_distance >= 0) result.points[result.count++] = current;
        previous = current;
        previous_distance = current_distance;
    }
    return result;
}

bool edge_inside_angle(Point begin, Point end, Point axis, float cosine) {
    const auto inside = [&](Point point) {
        // protocol-ref: double dot/length, float comparison, strict > 0.
        return static_cast<float>(dot(axis, point) - static_cast<double>(cosine) * std::sqrt(dot(point, point))) > 0;
    };
    if (inside(begin) || inside(end)) return true;
    const auto edge_cross = cross(begin, subtract(end, begin));
    const float first_derivative = static_cast<float>(dot(edge_cross, cross(begin, axis)));
    if (first_derivative <= 0) return false;
    const float last_derivative = static_cast<float>(dot(edge_cross, cross(end, axis)));
    if (last_derivative >= 0) return false;
    // The angular maximum can lie inside an edge even when all box corners
    // miss. Native protocol-ref rounds this parameter to float too.
    const float parameter = first_derivative / (first_derivative - last_derivative);
    return inside(add(begin, multiply(subtract(end, begin), parameter)));
}

}  // namespace

TargetVolume server_sphere(TargetGeometryPoint origin, double radius) {
    TargetVolume result;
    result.origin = origin;
    result.radius = radius + kServerExpansionCm;
    return result;
}

bool server_octree_sphere_contains(TargetGeometryPoint origin, double radius, TargetGeometryPoint target) {
    // protocol-ref adds the server margin; protocol-ref compares XYZ points inclusively.
    if (!finite(origin) || !finite(target) || !std::isfinite(radius) || radius < 0) return false;
    const auto delta = subtract(target, origin);
    const double unrounded = radius + kServerExpansionCm;
    if (!std::isfinite(unrounded) || unrounded > std::numeric_limits<float>::max()) return false;
    const double expanded = static_cast<float>(unrounded);
    return dot(delta, delta) <= expanded * expanded;
}

TargetVolume server_cone(TargetGeometryPoint origin, TargetGeometryPoint axis,
                                    float angle_degrees, float min_height, float max_height) {
    TargetVolume result;
    result.shape = TargetVolume::Shape::Cone;
    result.origin = origin;
    const double length = std::sqrt(dot(axis, axis));
    result.axis = length > 0 ? multiply(axis, 1 / length) : Point{};
    result.angle_degrees = angle_degrees;
    result.min_height = std::max(0.0f, min_height - static_cast<float>(kServerExpansionCm));
    result.max_height = max_height + static_cast<float>(kServerExpansionCm);
    return result;
}

TargetVolume server_box(TargetGeometryPoint origin, TargetGeometryRotation rotation,
                                   TargetGeometryPoint half_extents) {
    TargetVolume result;
    result.shape = TargetVolume::Shape::Box;
    result.origin = origin;
    result.rotation = rotation;
    // CL439850 protocol-ref: FCollisionShape Box receives each
    // world-space extent plus the server margin, rounded to float.
    // Native probe: docs/tank-fixes.md; full protocol analysis stays local.
    result.half_extents = {static_cast<float>(half_extents.x + kServerExpansionCm),
                           static_cast<float>(half_extents.y + kServerExpansionCm),
                           static_cast<float>(half_extents.z + kServerExpansionCm)};
    return result;
}

TargetComponent capsule_target_component(TargetGeometryPoint centre,
                                              TargetGeometryRotation rotation,
                                              double radius, double half_height) {
    TargetComponent result;
    result.primitives.push_back({TargetCollisionPrimitive::Shape::Capsule, centre, rotation, {}, radius, half_height});
    const double xy = static_cast<float>(radius) * kCapsuleBoxFactor;
    result.cone_bounds = {centre, rotation, {xy, xy, half_height}};
    result.impact_point = centre;
    return result;
}

bool sphere_overlaps(TargetGeometryPoint centre, double radius,
                            const TargetCollisionPrimitive& primitive) {
    if (!finite(centre) || !std::isfinite(radius) || radius < 0 || !finite(primitive.centre)
        || !finite(primitive.rotation)) return false;
    auto relative = inverse_rotate(primitive.rotation, subtract(centre, primitive.centre));
    switch (primitive.shape) {
    case TargetCollisionPrimitive::Shape::Capsule: {
        if (!std::isfinite(primitive.radius) || primitive.radius < 0
            || !std::isfinite(primitive.half_height) || primitive.half_height < primitive.radius) return false;
        const double segment_half_length = primitive.half_height - primitive.radius;
        relative.z -= std::clamp(relative.z, -segment_half_length, segment_half_length);
        const double expanded_radius = radius + primitive.radius;
        return dot(relative, relative) <= expanded_radius * expanded_radius;
    }
    case TargetCollisionPrimitive::Shape::Sphere: {
        if (!std::isfinite(primitive.radius) || primitive.radius < 0) return false;
        const double expanded_radius = radius + primitive.radius;
        return dot(relative, relative) <= expanded_radius * expanded_radius;
    }
    case TargetCollisionPrimitive::Shape::Box:
        if (!valid_extents(primitive.half_extents)) return false;
        relative.x = std::max(0.0, std::abs(relative.x) - primitive.half_extents.x);
        relative.y = std::max(0.0, std::abs(relative.y) - primitive.half_extents.y);
        relative.z = std::max(0.0, std::abs(relative.z) - primitive.half_extents.z);
        return dot(relative, relative) <= radius * radius;
    case TargetCollisionPrimitive::Shape::Convex:
        return sphere_meets_convex(relative, radius, primitive);
    }
    return false;
}

bool box_overlaps(const TargetVolume& box, const TargetCollisionPrimitive& primitive) {
    if (!finite(box.origin) || !finite(box.rotation) || !valid_extents(box.half_extents)
        || !finite(primitive.centre) || !finite(primitive.rotation)) return false;
    const auto local = [&](Point point) {
        return inverse_rotate(box.rotation, subtract(add(primitive.centre, rotate(primitive.rotation, point)), box.origin));
    };
    switch (primitive.shape) {
    case TargetCollisionPrimitive::Shape::Sphere:
        return std::isfinite(primitive.radius) && primitive.radius >= 0
            && point_box_distance_squared(local({}), box.half_extents) <= primitive.radius * primitive.radius;
    case TargetCollisionPrimitive::Shape::Capsule: {
        if (!std::isfinite(primitive.radius) || primitive.radius < 0 || !std::isfinite(primitive.half_height)
            || primitive.half_height < primitive.radius) return false;
        const double half_segment = primitive.half_height - primitive.radius;
        return segment_box_distance_squared(local({0, 0, -half_segment}), local({0, 0, half_segment}),
            box.half_extents) <= primitive.radius * primitive.radius;
    }
    case TargetCollisionPrimitive::Shape::Box: {
        if (!valid_extents(primitive.half_extents)) return false;
        std::vector<Point> vertices;
        for (size_t index = 0; index != 8; ++index)
            vertices.push_back(local({index & 1 ? primitive.half_extents.x : -primitive.half_extents.x,
                                      index & 2 ? primitive.half_extents.y : -primitive.half_extents.y,
                                      index & 4 ? primitive.half_extents.z : -primitive.half_extents.z}));
        static const std::vector<uint32_t> triangles{
            0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3, 0, 4, 5, 0, 5, 1,
            2, 3, 7, 2, 7, 6, 0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5};
        return box_meets_polyhedron(box.half_extents, vertices, triangles);
    }
    case TargetCollisionPrimitive::Shape::Convex: {
        std::vector<Point> vertices;
        vertices.reserve(primitive.vertices.size());
        for (const auto vertex : primitive.vertices) vertices.push_back(local(vertex));
        return box_meets_polyhedron(box.half_extents, vertices, primitive.triangle_indices);
    }
    }
    return false;
}

bool cone_overlaps(const TargetVolume& cone, const TargetGeometryBox& box) {
    if (!finite(cone.origin) || !finite(cone.axis) || !finite(box.centre) || !finite(box.rotation)
        || !valid_extents(box.half_extents) || !(cone.angle_degrees > 0 && cone.angle_degrees <= 180)
        || !(cone.min_height >= 0 && cone.max_height > cone.min_height)) return false;
    const auto apex = inverse_rotate(box.rotation, subtract(cone.origin, box.centre));
    const auto axis = inverse_rotate(box.rotation, cone.axis);
    if (!(dot(axis, axis) > 0)) return false;
    const auto extent = box.half_extents;
    // protocol-ref rounds the projected centre and radius separately
    // to float, then rejects an interval merely touching either axial cap.
    const float middle = static_cast<float>(-dot(apex, axis));
    const float projected_radius = static_cast<float>(std::abs(axis.x) * extent.x
        + std::abs(axis.y) * extent.y + std::abs(axis.z) * extent.z);
    if (middle + projected_radius <= cone.min_height || middle - projected_radius >= cone.max_height) return false;
    if (axis_meets_box(apex, axis, extent, cone.min_height, cone.max_height)) return true;

    const float half_radians = (cone.angle_degrees * 0.5f) * kDegreesToRadians;
    const float cosine = std::cos(half_radians);
    std::array<Point, 8> corners;
    for (size_t index = 0; index != corners.size(); ++index)
        corners[index] = subtract({index & 1 ? extent.x : -extent.x,
                                   index & 2 ? extent.y : -extent.y,
                                   index & 4 ? extent.z : -extent.z}, apex);
    constexpr std::array<std::array<size_t, 4>, 6> faces{{
        {{0, 2, 6, 4}}, {{1, 5, 7, 3}}, {{0, 4, 5, 1}},
        {{2, 3, 7, 6}}, {{0, 1, 3, 2}}, {{4, 6, 7, 5}}
    }};
    // Native protocol-ref clips the box edge graph to the axial slab, then
    // protocol-ref tests edge angular maxima. Clipping each face gives the
    // same original and newly created cap edges without a mutable graph.
    for (const auto& face : faces) {
        Polygon polygon;
        polygon.count = face.size();
        for (size_t index = 0; index != face.size(); ++index) polygon.points[index] = corners[face[index]];
        polygon = clip(polygon, axis, cone.min_height, true);
        polygon = clip(polygon, axis, cone.max_height, false);
        if (!polygon.count) continue;
        for (size_t index = 0; index != polygon.count; ++index)
            if (edge_inside_angle(polygon.points[index], polygon.points[(index + 1) % polygon.count], axis, cosine)) return true;
    }
    return false;
}

bool target_geometry_contains(const TargetVolume& volume, const TargetComponent& component) {
    if (volume.shape == TargetVolume::Shape::Box)
        return std::any_of(component.primitives.begin(), component.primitives.end(),
            [&](const auto& primitive) { return box_overlaps(volume, primitive); });
    const double radius = volume.shape == TargetVolume::Shape::Sphere ? volume.radius : volume.max_height;
    const bool gathered = std::any_of(component.primitives.begin(), component.primitives.end(),
        [&](const auto& primitive) { return sphere_overlaps(volume.origin, radius, primitive); });
    if (!gathered) return false;
    if (volume.shape == TargetVolume::Shape::Sphere) return true;
    // protocol-ref performs a second sphere-vs-component-OBB rejection before
    // the angle/slab test, in addition to the actual physics gather above.
    TargetCollisionPrimitive bounds;
    bounds.shape = TargetCollisionPrimitive::Shape::Box;
    bounds.centre = component.cone_bounds.centre;
    bounds.rotation = component.cone_bounds.rotation;
    bounds.half_extents = component.cone_bounds.half_extents;
    return sphere_overlaps(volume.origin, radius, bounds)
        && cone_overlaps(volume, component.cone_bounds);
}

}  // namespace aoc::combat
