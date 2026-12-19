#undef NDEBUG
#include "features/combat/data/target_geometry.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

using namespace aoc::combat;

namespace {

TargetComponent box_component(TargetGeometryPoint centre, TargetGeometryPoint extent,
                                    TargetGeometryRotation rotation = {}) {
    TargetComponent component;
    component.primitives.push_back({TargetCollisionPrimitive::Shape::Box, centre, rotation, extent});
    component.cone_bounds = {centre, rotation, extent};
    component.impact_point = centre;
    return component;
}

}  // namespace

int main() {
    const auto sphere = server_sphere({}, 500);
    assert(sphere.radius == 510);
    assert(target_geometry_contains(sphere, capsule_target_component({550, 0, 0}, {}, 40, 90)));
    assert(!target_geometry_contains(sphere, capsule_target_component({551, 0, 0}, {}, 40, 90)));
    // Same XY coordinates on another floor must not enter the gather.
    assert(!target_geometry_contains(sphere, capsule_target_component({0, 0, 601}, {}, 40, 90)));
    assert(target_geometry_contains(sphere, capsule_target_component({0, 0, 600}, {}, 40, 90)));
    // A capsule is rounded, rather than its enclosing AABB or the cone's
    // inscribed XY box. The upper outside corner misses the actual sphere.
    const auto capsule = capsule_target_component({}, {}, 40, 90);
    assert(!sphere_overlaps({40, 0, 90}, 1, capsule.primitives.front()));
    assert(sphere_overlaps({39, 0, 0}, 0, capsule.primitives.front()));
    assert(capsule.cone_bounds.half_extents.x < 29);
    // A tilted capsule has its hemispheres along its component local Z.
    const double diagonal = std::sqrt(0.5);
    const auto tilted = capsule_target_component({}, {0, diagonal, 0, diagonal}, 10, 100);
    assert(sphere_overlaps({95, 0, 0}, 0, tilted.primitives.front()));
    assert(!sphere_overlaps({0, 0, 95}, 0, tilted.primitives.front()));

    // Bard_Music_Help is OctreeSphere (6), radius 3000. Native checks
    // actor XYZ against radius + 10, without gathering its collision body.
    assert(server_octree_sphere_contains({}, 3000, {3010, 0, 0}));
    assert(!server_octree_sphere_contains({}, 3000, {3010.01, 0, 0}));
    assert(server_octree_sphere_contains({}, 3000, {0, 0, 3010}));
    assert(!server_octree_sphere_contains({}, 3000, {0, 0, 3010.01}));
    // Native rounds radius + margin to float, then squares the rounded radius in double.
    assert(!server_octree_sphere_contains({}, 3000.0001, {3010.00005, 0, 0}));
    assert(server_octree_sphere_contains({}, 3000.0002, {3010.000244140625, 0, 0}));
    assert(server_octree_sphere_contains({100, 200, 300}, 3000, {1900, 2600, 300}));
    assert(!server_octree_sphere_contains({100, 200, 300}, 3000, {1900, 2600, 600}));
    const auto outside_octree = capsule_target_component({3011, 0, 0}, {}, 22, 96);
    assert(target_geometry_contains(server_sphere({}, 3000), outside_octree));
    assert(!server_octree_sphere_contains({}, 3000, outside_octree.impact_point));
    assert(!server_octree_sphere_contains({}, -1, {}));
    assert(!server_octree_sphere_contains({}, std::numeric_limits<double>::infinity(), {}));
    assert(!server_octree_sphere_contains({}, std::numeric_limits<double>::max(), {}));
    assert(!server_octree_sphere_contains({}, 3000, {std::numeric_limits<double>::quiet_NaN(), 0, 0}));

    auto cone = server_cone({}, {1, 0, 0}, 90, 300, 1300);
    assert(cone.min_height == 290 && cone.max_height == 1310);
    assert(target_geometry_contains(cone, capsule_target_component({500, 400, 0}, {}, 30, 90)));
    assert(!target_geometry_contains(cone, capsule_target_component({500, 600, 0}, {}, 30, 90)));
    assert(!target_geometry_contains(cone, capsule_target_component({500, 0, 700}, {}, 30, 90)));
    // Native minimum is axial. A large radial distance to a point behind
    // that cap cannot make it eligible.
    assert(!target_geometry_contains(cone, box_component({280, 280, 0}, {1, 1, 1})));
    assert(target_geometry_contains(cone, box_component({291, 200, 0}, {1, 1, 1})));
    assert(!target_geometry_contains(cone, box_component({289, 0, 0}, {1, 1, 1})));
    assert(!target_geometry_contains(cone, box_component({1311, 0, 0}, {1, 1, 1})));
    // A cone's candidate gather is still a max-radius sphere. Its far
    // diagonal is rejected even if the infinite angle/axial filter passes.
    const auto diagonal_box = box_component({1200, 900, 0}, {1, 1, 1});
    assert(cone_overlaps(cone, diagonal_box.cone_bounds));
    assert(!target_geometry_contains(cone, diagonal_box));

    // Tumok RootShearVineSpike (angle=180, min_height=700, max_height=3800): frontal spherical cap rejects
    // players standing beside the boss even when their radial distance exceeds 700 cm.
    const auto root_shear = server_cone({}, {1, 0, 0}, 180, 700, 3800);
    assert(!target_geometry_contains(root_shear, capsule_target_component({100, 1000, 0}, {}, 22, 96)));
    assert(!target_geometry_contains(root_shear, capsule_target_component({650, 1200, 0}, {}, 22, 96)));
    assert(target_geometry_contains(root_shear, capsule_target_component({800, 500, 0}, {}, 22, 96)));
    assert(target_geometry_contains(root_shear, capsule_target_component({3700, 0, 0}, {}, 22, 96)));
    assert(!target_geometry_contains(root_shear, capsule_target_component({3900, 0, 0}, {}, 22, 96)));

    // All eight corners miss, but the middle of a vertical edge enters
    // the angle. A corner-only or box-centre test loses this intersection.
    const auto thin_cone = server_cone({}, {1, 0, 0}, 90, 0, 300);
    const auto crossing = box_component({100, 70, 0}, {1, 1, 200});
    assert(target_geometry_contains(thin_cone, crossing));
    // Axial clipping creates new edges inside the frustum even when each
    // original box edge crosses one or both caps.
    TargetVolume clipped = thin_cone;
    clipped.min_height = 10;
    clipped.max_height = 12;
    assert(cone_overlaps(clipped, box_component({10, 8, 0}, {10, 1, 1}).cone_bounds));
    assert(!cone_overlaps(clipped, box_component({10, 15, 0}, {10, 1, 1}).cone_bounds));

    // Rotate both the cone and component about Y. World Z now lies along
    // the cone's axis; neither test may assume a horizontal ability.
    const auto vertical = server_cone({}, {0, 0, 1}, 90, 300, 1300);
    assert(target_geometry_contains(vertical, capsule_target_component({0, 400, 500}, {}, 30, 90)));
    assert(!target_geometry_contains(vertical, capsule_target_component({700, 0, 500}, {}, 30, 90)));
    const auto rotated_crossing = box_component({0, 70, 100}, {1, 1, 200}, {0, -diagonal, 0, diagonal});
    assert(target_geometry_contains(server_cone({}, {0, 0, 1}, 90, 0, 300), rotated_crossing));
    // Physics capsules are circular, but native cone admission uses the
    // inscribed square with the target component's actual yaw.
    const double quarter_turn = 3.14159265358979323846 / 8;
    const auto facing_boundary = capsule_target_component({500, 560, 0}, {}, 50, 96);
    const auto turned_boundary = capsule_target_component({500, 560, 0},
        {0, 0, std::sin(quarter_turn), std::cos(quarter_turn)}, 50, 96);
    assert(target_geometry_contains(cone, facing_boundary));
    assert(!target_geometry_contains(cone, turned_boundary));

    // A convex hull is not its bounding box. Exercise its interior,
    // triangle face, edge and vertex distances independently.
    TargetCollisionPrimitive convex;
    convex.shape = TargetCollisionPrimitive::Shape::Convex;
    convex.vertices = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {0, 0, 10}};
    convex.triangle_indices = {0, 1, 2, 0, 1, 3, 0, 2, 3, 1, 2, 3};
    assert(sphere_overlaps({2, 2, 2}, 0, convex));
    assert(!sphere_overlaps({8, 8, 8}, 0, convex));
    assert(sphere_overlaps({4, 4, 4}, 1.2, convex));
    assert(!sphere_overlaps({4, 4, 4}, 1.1, convex));
    assert(sphere_overlaps({-1, -1, -1}, 1.75, convex));
    assert(!sphere_overlaps({-1, -1, -1}, 1.7, convex));
    convex.centre = {20, 30, 40};
    convex.rotation = {0, 0, std::sin(quarter_turn), std::cos(quarter_turn)};
    assert(sphere_overlaps({20, 30 + 2 * std::sqrt(2.0), 42}, 0, convex));

    // Physics bodies share their owning component's cone bounds. A mesh's
    // offset eligible body can gather it even when the actor root misses.
    TargetComponent mesh = box_component({500, 0, 0}, {100, 100, 100});
    mesh.primitives = capsule_target_component({520, 0, 0}, {}, 20, 80).primitives;
    mesh.impact_point = {500, 0, -98};
    assert(target_geometry_contains(sphere, mesh));
    mesh.primitives.clear();
    assert(!target_geometry_contains(sphere, mesh));
    assert(server_cone({}, {1, 0, 0}, 90, 5, 100).min_height == 0);
    assert(!cone_overlaps(clipped, {{}, {}, {-1, 1, 1}}));

    // Tank Charge/Slam use the same physics gather with FCollisionShape
    // Box (native query probe in docs/tank-fixes.md). Capsule corners are
    // rounded; expanding a flat rectangle by its radius admits too much.
    const auto box = server_box({}, {}, {100, 100, 100});
    assert(box.half_extents.x == 110 && box.half_extents.z == 110);
    assert(target_geometry_contains(box, capsule_target_component({132, 0, 0}, {}, 22, 96)));
    assert(!target_geometry_contains(box, capsule_target_component({132.01, 0, 0}, {}, 22, 96)));
    assert(!target_geometry_contains(box, capsule_target_component({130, 130, 0}, {}, 25, 80)));
    assert(target_geometry_contains(box, capsule_target_component({127, 127, 0}, {}, 25, 80)));
    assert(target_geometry_contains(box, capsule_target_component({0, 0, 206}, {}, 22, 96)));
    assert(!target_geometry_contains(box, capsule_target_component({0, 0, 206.01}, {}, 22, 96)));
    // The closest point may be inside the segment, rather than at either
    // hemispherical end. Target/component rotation remains authoritative.
    assert(target_geometry_contains(box, capsule_target_component({120, 0, 0}, {}, 22, 400)));
    assert(target_geometry_contains(box, capsule_target_component({209.99, 0, 0}, {0, diagonal, 0, diagonal}, 10, 100)));
    assert(!target_geometry_contains(box, capsule_target_component({210.01, 0, 0}, {0, diagonal, 0, diagonal}, 10, 100)));
    assert(target_geometry_contains(box, box_component({115, 0, 0}, {5, 5, 5})));
    assert(!target_geometry_contains(box, box_component({115.01, 0, 0}, {5, 5, 5})));
    // A convex collision hull must not become its enclosing component box.
    convex.centre = {};
    convex.rotation = {};
    auto small_box = box;
    small_box.origin = {8, 8, 8};
    small_box.half_extents = {.5, .5, .5};
    assert(!box_overlaps(small_box, convex));
    small_box.origin = {2, 2, 2};
    assert(box_overlaps(small_box, convex));

    std::cout << "cleric target geometry ok\n";
}
