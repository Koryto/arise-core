#pragma once
// Every placed piece of collision on Verra that blocks a pawn -- rocks,
// cliffs, ruins, walls, floors, bridges, invisible walls -- as
// `tools/pak --collision` reads it out of the game's World Partition cells
// (docs/structure-collision.md). The landscape is not in it: that is
// world/terrain_heights.h, and world/world_ground.h puts the two together.
//
// What it holds is what the engine's own navigation export holds: each
// mesh's cooked NavCollision (its convex hulls, and for a complex-as-simple
// rock or cliff the triangle mesh the physics uses), placed by every static
// mesh component, instance and spline mesh that blocks a pawn, with the
// BlockingVolume brushes. Read that way, the floor the user's client stood
// on in Kraken's Belly -- a cave 30 m under the landscape -- is 61 of 61
// positions within 30 cm, none of the 1,499 positions it stood on foot is
// inside a solid, and 2,097 of 2,177 retail creature sightings stand on a
// floor within 30 cm where the heights file alone explains 1,837
// (docs/structure-collision.md, "Validation").
//
// The file is a library of meshes, each held once, and their placements in
// 256 m tiles. Nothing is read until it is asked for: a tile's placements
// the first time a query reaches it, a mesh's triangles the first time a
// query reaches a placement of it. So a server holds only the world its
// creatures have touched. A missing or foreign file is an empty one, which
// answers nothing: no structure anywhere, the landscape alone as before.
//
// Every triangle faces out of its solid (the extractor turns them), which is
// how a query tells a floor from a ceiling and the inside of a rock from the
// outside. Safe from any thread: the lazy loading is behind a lock.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

class StructureCollision {
public:
    static constexpr char kMagic[9] = "AOCCOLL2";
    static constexpr uint32_t kVersion = 1;

    /// What a placement is, as the extractor saw it.
    enum Flag : uint32_t {
        /// bCanEverAffectNavigation: retail's navmesh sees it. 1,370 blocking
        /// cave rocks, stalagmites and lanterns are without it, so retail's
        /// creatures walk through them.
        kNavRelevant = 1u << 0,
        /// bFillCollisionUnderneathForNavmesh: solid all the way down, where
        /// the placement touches the navmesh at all (`kNavRelevant`).
        kFillUnderneath = 1u << 1,
        /// A harvestable tree or rock (IntrepidGatherableFISMC): gone while
        /// harvested, which this file does not know.
        kGatherable = 1u << 2,
        /// A BlockingVolume: an invisible wall.
        kBlockingVolume = 1u << 3,
        /// A spline mesh, bent into world triangles.
        kSpline = 1u << 4,
        /// A NavModifierVolume with no area class: NavArea_Null, where
        /// retail's navmesh has no floor. Never solid.
        kNullArea = 1u << 5,
        /// A foliage instance.
        kFoliage = 1u << 6,
    };

    /// Which placements a query counts: those with every flag of `require`
    /// and none of `skip`. By default every solid one; each query without a
    /// filter takes that default.
    struct Filter {
        uint32_t require = 0;
        uint32_t skip = kNullArea;
        // Recast's bFillCollisionUnderneathForNavmesh (`kFillUnderneath`) is a navmesh
        // voxel-fill hint, not a physical solid volume: applying it down to -infinity in
        // WorldGround buried playable lower floors under stacked SM_Aela_Floor_02 slabs
        // (#544, #1297), cave ceilings (#508), sheds (#573), and bandit tents (#1066).
        // Off by default for physical collision queries; pass true to request the fill.
        bool fill_underneath = false;
        // Single-sheet cave shells and floors only face one side; segment() defaults to
        // front-face hits so movement queries never trap a pawn exiting a solid, while
        // sight traces opt into two_sided so cave floors/walls block from both sides (#1398).
        bool two_sided = false;
        bool passes(uint32_t flags) const { return (flags & require) == require && (flags & skip) == 0; }
    };

    /// A stretch of a vertical line inside one placement's solid, world cm.
    /// `top_normal_z` is the z of the outward normal of the surface it
    /// leaves by at the top: 1 for a flat floor, under cos 44 deg (0.719)
    /// for a slope retail's navmesh does not walk, 0 where the solid has no
    /// top of its own (open above). `bottom` is -infinity for a placement
    /// filled underneath.
    struct Solid {
        double bottom = 0, top = 0;
        float top_normal_z = 0;
        uint32_t mesh = 0, flags = 0;
    };

    /// Where a segment first enters a solid: the fraction along it, the
    /// point, the surface's outward normal (unit), what it is.
    struct Hit {
        double fraction = 0;
        double x = 0, y = 0, z = 0;
        float nx = 0, ny = 0, nz = 0;
        uint32_t mesh = 0, flags = 0;
    };

    /// One surface a vertical line crosses: its z, its outward normal's z,
    /// and the placement's own bounds in z, mesh and flags. `up`: it looks
    /// up, so the line leaves a solid there going up.
    struct Crossing {
        double z = 0;
        float normal_z = 0;
        bool up = false;
        double placement_bottom = 0, placement_top = 0;
        uint32_t mesh = 0, flags = 0;
    };

    /// What has been read so far.
    struct Stats {
        size_t tiles_loaded = 0, meshes_loaded = 0, placements_loaded = 0, triangles_loaded = 0;
    };

    StructureCollision();
    ~StructureCollision();
    StructureCollision(StructureCollision&&) noexcept;
    StructureCollision& operator=(StructureCollision&&) noexcept;

    /// The header and the two tables; `problem()` says why a file that
    /// exists was not read. Placements and triangles come later.
    static StructureCollision load(const std::filesystem::path& file);

    bool empty() const;
    const std::string& problem() const { return problem_; }
    size_t mesh_count() const;
    size_t tile_count() const;
    double tile_size() const;
    /// A region cut (`tools/pak --collision <file> x0 y0 x1 y1`): nothing is
    /// known outside [x0, x1] x [y0, y1].
    bool region(double box[4]) const;
    /// The mesh's asset path ("/Game/.../Rock.Rock"), or what a spline mesh
    /// or a volume was ("spline:/Game/...", "BlockingVolume:...").
    std::string mesh_name(uint32_t mesh) const;

    /// Every stretch of the vertical line at (x, y) inside a structure,
    /// lowest bottom first. A placement's stretches come from the surfaces
    /// the line crosses, in by a face looking down and out by one looking
    /// up; one left by a face looking up that it never came in by is open
    /// underneath -- a rock with no bottom, sunk into the ground -- and is
    /// solid down to the bottom of that placement.
    std::vector<Solid> column(double x, double y) const;
    std::vector<Solid> column(double x, double y, Filter filter) const;

    /// The first solid the segment from `a` to `b` enters, through a face
    /// looking against it: a segment leaving a solid it started in is not
    /// stopped by it.
    std::optional<Hit> segment(const double a[3], const double b[3]) const;
    std::optional<Hit> segment(const double a[3], const double b[3], Filter filter) const;
    /// Whether any placement passing `filter` has bounds overlapping the box [lo, hi]: no segment inside the box
    /// can hit anything when this is false, so a caller casting several segments through one box asks it first.
    bool touches(const double lo[3], const double hi[3], Filter filter) const;

    /// Every surface the vertical line at (x, y) crosses, each placement's
    /// lowest first, placement after placement: what `column` makes its
    /// stretches of, for a tool to show (collision_probe).
    std::vector<Crossing> crossings(double x, double y) const;
    std::vector<Crossing> crossings(double x, double y, Filter filter) const;

    /// Whether (x, y, z) is inside a solid that passes `filter`; with
    /// `{kNullArea, 0}`, whether it is in a null navigation area.
    bool inside(double x, double y, double z) const;
    bool inside(double x, double y, double z, Filter filter) const;

    Stats stats() const;

    /// Reads every tile reaching into [x0, x1] x [y0, y1] and every mesh placed in them that is not read yet, building
    /// each OUTSIDE the lock every query takes (with a file handle of its own), and only then takes them in under it.
    /// A query there afterwards finds them read. Without it the first query of a part of the world reads and builds
    /// that part's tiles and meshes holding the lock -- tens to a couple of hundred milliseconds a tile -- and every
    /// other query, the combat pass's among them, waits: the stall when a player first comes into an area
    /// (2026-11-10). Safe from any thread. How many tiles and meshes it read.
    struct Prefetched {
        size_t tiles = 0, meshes = 0;
    };
    Prefetched prefetch(double x0, double y0, double x1, double y1) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string problem_;
};

}  // namespace aoc::world
