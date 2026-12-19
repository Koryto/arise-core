#pragma once

#include <cstdint>
#include <vector>

namespace aoc::combat {

// CL439850 server gather protocol-ref; the broadphase must include
// the same expansion as the exact component query.
inline constexpr double kServerTargetExpansionCm = 10;

struct TargetGeometryPoint {
    double x = 0, y = 0, z = 0;
};

struct TargetGeometryRotation {
    double x = 0, y = 0, z = 0, w = 1;
};

struct TargetGeometryBox {
    TargetGeometryPoint centre;
    TargetGeometryRotation rotation;
    TargetGeometryPoint half_extents;
};

struct TargetCollisionPrimitive {
    enum class Shape { Capsule, Sphere, Box, Convex };
    Shape shape = Shape::Capsule;
    TargetGeometryPoint centre;
    TargetGeometryRotation rotation;
    TargetGeometryPoint half_extents;
    double radius = 0;
    double half_height = 0;  // capsule includes its hemispheres; axis is local Z
    std::vector<TargetGeometryPoint> vertices{};  // scaled component-local convex hull
    std::vector<uint32_t> triangle_indices{};
};

// One query-eligible component, not one actor. A skeletal component can have
// several physics bodies but has one component OBB for the cone filter.
// Callers supply only primitives whose current collision settings allow Weapon.
struct TargetComponent {
    std::vector<TargetCollisionPrimitive> primitives;
    TargetGeometryBox cone_bounds;
    TargetGeometryPoint impact_point;  // native gather uses component translation
};

struct TargetVolume {
    enum class Shape { Sphere, Cone, Box };
    Shape shape = Shape::Sphere;
    TargetGeometryPoint origin;
    TargetGeometryPoint axis{1, 0, 0};
    double radius = 0;
    float angle_degrees = 0;  // whole arc; reachable Cleric cone is Wave's 90 degrees
    float min_height = 0, max_height = 0;  // along axis, not world Z
    TargetGeometryRotation rotation;
    TargetGeometryPoint half_extents;
};

// Dimensions and transforms are already in world space, with actual current
// actor/component scale applied. These factories add the native server margin.
TargetVolume server_sphere(TargetGeometryPoint origin, double radius);
// Octree queries compare stored actor positions in XYZ, without physics-body expansion.
bool server_octree_sphere_contains(TargetGeometryPoint origin, double radius, TargetGeometryPoint target);
TargetVolume server_cone(TargetGeometryPoint origin, TargetGeometryPoint axis,
                                    float angle_degrees, float min_height, float max_height);
TargetVolume server_box(TargetGeometryPoint origin, TargetGeometryRotation rotation,
                                   TargetGeometryPoint half_extents);
TargetComponent capsule_target_component(TargetGeometryPoint centre,
                                              TargetGeometryRotation rotation,
                                              double radius, double half_height);

bool sphere_overlaps(TargetGeometryPoint centre, double radius,
                            const TargetCollisionPrimitive& primitive);
bool box_overlaps(const TargetVolume& box, const TargetCollisionPrimitive& primitive);
bool cone_overlaps(const TargetVolume& cone, const TargetGeometryBox& box);
bool target_geometry_contains(const TargetVolume& volume, const TargetComponent& component);

}  // namespace aoc::combat
