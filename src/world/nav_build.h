#pragma once
// Builds the navmesh file `NavMesh` reads (world/nav_mesh.h), with Recast,
// from a triangle soup: what tools/pak --collision writes (walls, rocks,
// buildings) plus the landscape from the heights file. Offline only:
// tools/navbuild runs it once per area; the server never builds.
#include "world/terrain_holes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aoc::world {

class NodePlatforms;
class SecondaryLandscapes;
class TerrainHeights;

struct NavAgentSpec {
    std::string name;   // at most 15 characters: the file keeps 16 bytes
    float radius_cm = 0, height_cm = 0, climb_cm = 0;
    float cell_cm = 0, cell_height_cm = 0, max_slope_deg = 0;
    // Ours, not retail's: how far Recast's detail triangles may stray from its cells before it adds a corner, which
    // settle_heights then puts on the shapes. A quarter cell for the Default agent (where bodies walk: its floor within
    // 10 cm of the shapes at p90, a third bigger), a cell for the Large one (2026-10-08, docs/navmesh.md "Heights").
    float detail_error_cm = 0;
};

/// Retail's two agents, from the main map's RecastNavMesh actors
/// (RecastNavMesh_UAID_3C7C3F20FDBF777C01-Default and -Default-Large):
/// radius 35 / height 144 (step 100 in its NavDataConfig) and radius 200 /
/// height 400 (cell 20 cm in its saved resolution params). What the actors
/// leave unsaved is the project's class default, AOC/Config/DefaultEngine.ini
/// [/Script/NavigationSystem.RecastNavMesh], not the engine's: the Default
/// resolution's cell 20 cm, cell height 20 cm and step 100 cm, slope 52
/// degrees (docs/navmesh.md, "Retail's settings"; 19 cm, 10 cm, 35 cm and
/// 44 degrees, the engine's, were used until 2026-10-07).
std::vector<NavAgentSpec> retail_nav_agents();

/// Triangles in the game's coordinates (x, y on the ground, z up, cm), each
/// wound so that its right-hand normal points out of its shape: up for a
/// floor.
struct NavSoup {
    std::vector<float> verts;      // x, y, z per vertex
    std::vector<uint32_t> tris;    // three vertex indices per triangle
};

/// Adds the landscape's surface over the rectangle, a quad each `step_cm`
/// (the heights file holds a sample each 2 m); nothing where it has none,
/// nor where `holes` cuts it away (a quad most of whose landscape vertices,
/// a metre apart, are holes: 5 of the 9 of a 2 m quad).
/// The quads sit on the world's `step_cm` grid, not on the rectangle's
/// corner: two neighbouring regions lay the same quads where they overlap.
void append_terrain(NavSoup& soup, const TerrainHeights& terrain, double min_x, double min_y, double max_x,
                    double max_y, double step_cm = 200.0, const TerrainHoles* holes = nullptr);

/// Adds every secondary landscape component overlapping [min_x, max_x] x [min_y, max_y]
/// (e.g. Ursine Caves' 63-quad floor) to Recast's NavSoup, skipping any visibility holes.
void append_secondary_landscapes(NavSoup& soup, const SecondaryLandscapes& landscapes, double min_x, double min_y,
                                 double max_x, double max_y);

/// Adds typed node towns' own platforms (terrain/node-platform-heights.bin) overlapping [min_x, max_x] x [min_y, max_y]
/// on the same world `step_cm` grid as `append_terrain` so seams match across region borders.
void append_platform_heights(NavSoup& soup, const NodePlatforms& platforms, double min_x, double min_y, double max_x,
                             double max_y, double step_cm = 200.0);

/// The world's tile grid. A region build makes the tiles whose corner nearest
/// the grid's origin lies in its rectangle, numbered from that origin, and
/// rasterizes heights on one world-wide scale: its tiles are the ones a build
/// of the whole world would make, so they meet their neighbours' tiles from
/// another region's file exactly (docs/navmesh.md, "Regions").
struct NavGrid {
    double origin_x = 0, origin_y = 0;
};

/// A box a body swims in, or one that takes swimming out (tools/pak --water: AoC's WaterPPV_C SwimmingVolume and
/// AntiWaterVolume AntiSwimmingVolume, docs/navmesh.md "Water"). A floor whose point lies within the box's footprint
/// and under its top is water; under the sea (the volumes whose top is the sea's surface) a floor deeper than the
/// agent is tall gets no navmesh at all.
struct NavWaterVolume {
    enum class Kind : uint8_t { Swim, Sea, Anti };
    Kind kind = Kind::Swim;
    double center[3] = {};
    double axes[3][3] = {};    // the box's own x, y, z in the world, scale included
    double extent[3] = {};     // half its size along each axis, in its own units
};

/// The area Recast gives a water floor (RecastDemo's SAMPLE_POLYAREA_WATER), beside RC_WALKABLE_AREA (63) for ground.
inline constexpr unsigned char kNavAreaWater = 1;
/// A floor under water no deeper than kNavWadeDepthCm: water, and walked through (a ford, a beach's shallows).
inline constexpr unsigned char kNavAreaShallow = 2;
/// How deep water a walker wades through. The deepest a retail creature was seen walking on its navmesh (NavWalking,
/// movement mode 10) in the captures (pcaps/, read 2026-10-08 with the ReplicatedMovement readers of
/// design generator; the reading script itself is not in this repository): 90 cm, in a lake at
/// (-999810, 564758), and 81 cm by another class elsewhere. One lake: a hypothesis until a second capture shows a
/// creature wade or swim (docs/navmesh.md, "Water").
inline constexpr double kNavWadeDepthCm = 90.0;
/// A polygon's flags from its area: NavMesh::kFlagWalk for a floor a walker plans over (ground, shallow water),
/// kFlagWater for water (shallow too). Detour's filters pass a polygon only with a flag they include.
unsigned short nav_area_flags(unsigned char area);

/// One tile left out, and why: what the coverage report lists.
struct NavTileProblem {
    std::string agent;
    int tx = 0, ty = 0;
    std::string why;
};

struct NavBuildReport {
    size_t tiles = 0;          // tiles with a floor, over every agent
    size_t empty_tiles = 0;    // tiles with nothing to walk on
    size_t failed_tiles = 0;   // Recast or Detour refused it
    size_t polys = 0;
    size_t water_polys = 0;    // of `polys`, those on water
    // The floor against the shapes' (the Default agent's tiles): each detail triangle's middle and the middles of its
    // edges, how far the navmesh's height there is from the nearest shape surface, by whole cm (the last bin: 100 cm
    // or more). Corners put on a shape and those left at Recast's height (none under them within reach).
    std::vector<size_t> height_error_cm = std::vector<size_t>(101, 0);
    std::vector<size_t> recast_height_error_cm = std::vector<size_t>(101, 0);   // the same at Recast's own heights
    size_t corners_settled = 0, corners_left = 0;
    std::vector<NavTileProblem> problems;   // every failed tile
    std::string log;
};

/// One off-mesh connection (e.g. a ladder climb link between ground and loft),
/// in world cm (x, y ground, z up). Attached to the tile owning `start`.
struct NavOffMeshLink {
    float start[3] = {};
    float end[3] = {};
    float radius_cm = 50.f;
    bool bidirectional = true;
    unsigned char area = 63;    // RC_WALKABLE_AREA
    unsigned short flags = 1;   // NavMesh::kFlagWalk
    uint32_t user_id = 0;
};

/// The file's bytes for the rectangle, tile by tile (`tile_cells` cells on a
/// side), each agent in turn, `threads` tiles at once. Without a grid the
/// tiles start at the rectangle's corner (a file on its own); with one, they
/// are the grid's (a region of a set). Floors in `water` become water polygons (area kNavAreaWater, flag
/// NavMesh::kFlagWater; up to kNavWadeDepthCm deep kNavAreaShallow, walked too), the deep sea none.
std::vector<uint8_t> build_nav_mesh(const NavSoup& soup, double min_x, double min_y, double max_x, double max_y,
                                    const std::vector<NavAgentSpec>& agents, int tile_cells, int threads,
                                    NavBuildReport& report, const NavGrid* grid = nullptr,
                                    const std::vector<NavWaterVolume>& water = {},
                                    const std::vector<NavOffMeshLink>& links = {});

}  // namespace aoc::world
