#include "world/nav_build.h"

#include "world/creature_ground.h"
#include "world/nav_mesh.h"
#include "world/secondary_landscapes.h"
#include "world/terrain_heights.h"

#include <DetourAlloc.h>
#include <DetourCommon.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <Recast.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace aoc::world {

std::vector<NavAgentSpec> retail_nav_agents() {
    return {
        {"Default", 35.f, 144.f, 100.f, 20.f, 20.f, 52.f, 5.f},
        {"Default-Large", 200.f, 400.f, 100.f, 20.f, 20.f, 52.f, 20.f},
    };
}

void append_terrain(NavSoup& soup, const TerrainHeights& terrain, double min_x, double min_y, double max_x,
                    double max_y, double step_cm, const TerrainHoles* holes) {
    min_x = std::floor(min_x / step_cm) * step_cm, min_y = std::floor(min_y / step_cm) * step_cm;
    max_x = std::ceil(max_x / step_cm) * step_cm, max_y = std::ceil(max_y / step_cm) * step_cm;
    const int nx = static_cast<int>(std::ceil((max_x - min_x) / step_cm)) + 1;
    const int ny = static_cast<int>(std::ceil((max_y - min_y) / step_cm)) + 1;
    std::vector<int64_t> index(static_cast<size_t>(nx) * ny, -1);
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const double x = min_x + i * step_cm, y = min_y + j * step_cm;
            if (const auto z = terrain.ground(x, y)) {
                index[static_cast<size_t>(j) * nx + i] = static_cast<int64_t>(soup.verts.size() / 3);
                soup.verts.insert(soup.verts.end(), {static_cast<float>(x), static_cast<float>(y), static_cast<float>(*z)});
            }
        }
    // x right, y up: a, b, c counter-clockwise faces +z.
    for (int j = 0; j + 1 < ny; ++j)
        for (int i = 0; i + 1 < nx; ++i) {
            const int64_t a = index[static_cast<size_t>(j) * nx + i], b = index[static_cast<size_t>(j) * nx + i + 1],
                          c = index[static_cast<size_t>(j + 1) * nx + i + 1], d = index[static_cast<size_t>(j + 1) * nx + i];
            if (a < 0 || b < 0 || c < 0 || d < 0) continue;
            if (holes && !holes->empty()) {
                // The landscape's own vertices over the quad, a metre apart (its scale), most of them holes: no ground.
                const double x = min_x + i * step_cm, y = min_y + j * step_cm;
                int cut = 0;
                for (double u = 0; u <= step_cm + 1; u += step_cm / 2)
                    for (double v = 0; v <= step_cm + 1; v += step_cm / 2) cut += holes->hole(x + u, y + v);
                if (cut >= 5) continue;
            }
            soup.tris.insert(soup.tris.end(), {static_cast<uint32_t>(a), static_cast<uint32_t>(b), static_cast<uint32_t>(c),
                                               static_cast<uint32_t>(a), static_cast<uint32_t>(c), static_cast<uint32_t>(d)});
        }
}

void append_secondary_landscapes(NavSoup& soup, const SecondaryLandscapes& landscapes, double min_x, double min_y,
                                 double max_x, double max_y) {
    if (landscapes.empty()) return;
    for (const auto& c : landscapes.list()) {
        if (c.max_x < min_x || c.min_x > max_x || c.max_y < min_y || c.min_y > max_y) continue;
        const auto base = static_cast<uint32_t>(soup.verts.size() / 3);
        for (uint32_t j = 0; j < c.samples; ++j)
            for (uint32_t i = 0; i < c.samples; ++i) {
                const double lx = i * c.scale[0], ly = j * c.scale[1];
                const double wx = c.origin[0] + c.cos_yaw * lx - c.sin_yaw * ly;
                const double wy = c.origin[1] + c.sin_yaw * lx + c.cos_yaw * ly;
                const double h = c.heights[static_cast<size_t>(j) * c.samples + i];
                const double wz = c.origin[2] + (h - 32768.0) / 128.0 * c.scale[2];
                soup.verts.insert(soup.verts.end(), {static_cast<float>(wx), static_cast<float>(wy), static_cast<float>(wz)});
            }
        auto hole_at = [&](uint32_t i, uint32_t j) -> bool {
            if (c.holes.empty()) return false;
            const size_t k = static_cast<size_t>(j) * c.samples + i;
            return (k >> 3) < c.holes.size() && ((c.holes[k >> 3] >> (k & 7)) & 1) != 0;
        };
        for (uint32_t j = 0; j < c.quads; ++j)
            for (uint32_t i = 0; i < c.quads; ++i) {
                if (hole_at(i, j) && hole_at(i + 1, j) && hole_at(i, j + 1) && hole_at(i + 1, j + 1)) continue;
                const uint32_t a = base + j * c.samples + i;
                const uint32_t b = a + 1;
                const uint32_t d = a + c.samples;
                const uint32_t e = d + 1;
                soup.tris.insert(soup.tris.end(), {a, b, e, a, e, d});
            }
    }
}

void append_platform_heights(NavSoup& soup, const NodePlatforms& platforms, double min_x, double min_y, double max_x,
                             double max_y, double step_cm) {
    const auto box = platforms.overlap_box(min_x, min_y, max_x, max_y);
    if (!box) return;
    const double x0 = std::floor((*box)[0] / step_cm) * step_cm;
    const double y0 = std::floor((*box)[1] / step_cm) * step_cm;
    const double x1 = std::ceil((*box)[2] / step_cm) * step_cm;
    const double y1 = std::ceil((*box)[3] / step_cm) * step_cm;
    const int nx = static_cast<int>(std::ceil((x1 - x0) / step_cm)) + 1;
    const int ny = static_cast<int>(std::ceil((y1 - y0) / step_cm)) + 1;
    std::vector<int64_t> index(static_cast<size_t>(nx) * ny, -1);
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const double x = x0 + i * step_cm, y = y0 + j * step_cm;
            if (const auto z = platforms.landscape(x, y)) {
                index[static_cast<size_t>(j) * nx + i] = static_cast<int64_t>(soup.verts.size() / 3);
                soup.verts.insert(soup.verts.end(), {static_cast<float>(x), static_cast<float>(y), static_cast<float>(*z)});
            }
        }
    for (int j = 0; j + 1 < ny; ++j)
        for (int i = 0; i + 1 < nx; ++i) {
            const int64_t a = index[static_cast<size_t>(j) * nx + i], b = index[static_cast<size_t>(j) * nx + i + 1],
                          c = index[static_cast<size_t>(j + 1) * nx + i + 1], d = index[static_cast<size_t>(j + 1) * nx + i];
            if (a < 0 || b < 0 || c < 0 || d < 0) continue;
            soup.tris.insert(soup.tris.end(), {static_cast<uint32_t>(a), static_cast<uint32_t>(b), static_cast<uint32_t>(c),
                                               static_cast<uint32_t>(a), static_cast<uint32_t>(c), static_cast<uint32_t>(d)});
        }
}

namespace {

uint32_t next_pow2(uint32_t v) {
    uint32_t p = 1;
    while (p < v) p <<= 1;
    return p;
}

template <class T, void (*Free)(T*)>
struct Owned {
    T* p;
    explicit Owned(T* p) : p(p) {}
    ~Owned() { Free(p); }
    T* operator->() const { return p; }
    T& operator*() const { return *p; }
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
};

// (u, v, w): a game point in a water volume's own frame, in units of its extent along each axis.
std::array<double, 3> in_volume(const NavWaterVolume& v, double x, double y, double z) {
    const double d[3] = {x - v.center[0], y - v.center[1], z - v.center[2]};
    std::array<double, 3> t{};
    for (int i = 0; i < 3; ++i) {
        const double* a = v.axes[i];
        const double len2 = a[0] * a[0] + a[1] * a[1] + a[2] * a[2];
        t[i] = len2 > 0 && v.extent[i] > 0 ? (d[0] * a[0] + d[1] * a[1] + d[2] * a[2]) / len2 / v.extent[i] : 2.0;
    }
    return t;
}

// Within the box's footprint and under its top: the floor of a body that stands in it. Its bottom does not count:
// the sea's boxes stop 900 m down, a lake's 12 m, and the floor under deeper water is still under water.
bool under_volume(const NavWaterVolume& v, double x, double y, double z) {
    const auto t = in_volume(v, x, y, z);
    return std::abs(t[0]) <= 1.0 && std::abs(t[1]) <= 1.0 && t[2] <= 1.0;
}

// The height of a volume's top over (x, y) (its top face's plane).
double volume_top(const NavWaterVolume& v, double x, double y) {
    const double* a = v.axes[2];
    if (std::abs(a[2]) < 1e-9) return v.center[2];
    const double len2 = a[0] * a[0] + a[1] * a[1] + a[2] * a[2];
    return v.center[2] + (v.extent[2] * len2 - (x - v.center[0]) * a[0] - (y - v.center[1]) * a[1]) / a[2];
}

// Every walkable span whose floor stands in water gets the water area, the shallow one up to kNavWadeDepthCm under
// the highest water top over it; under the sea, deeper than the agent is tall (no body stands there with its head
// out of the water), none. An anti volume keeps a floor dry.
void mark_water(rcCompactHeightfield& chf, const std::vector<const NavWaterVolume*>& water, const NavAgentSpec& agent) {
    for (int cz = 0; cz < chf.height; ++cz)
        for (int cx = 0; cx < chf.width; ++cx) {
            const double x = chf.bmin[0] + (cx + 0.5) * chf.cs, y = chf.bmin[2] + (cz + 0.5) * chf.cs;
            const rcCompactCell& cell = chf.cells[cx + cz * chf.width];
            for (unsigned i = cell.index, end = cell.index + cell.count; i < end; ++i) {
                if (chf.areas[i] == RC_NULL_AREA) continue;
                const double z = chf.bmin[1] + chf.spans[i].y * chf.ch;
                bool wet = false, anti = false;
                double sea_top = -std::numeric_limits<double>::infinity(), top = sea_top;
                for (const auto* v : water) {
                    if (!under_volume(*v, x, y, z)) continue;
                    if (v->kind == NavWaterVolume::Kind::Anti) anti = true;
                    else wet = true, top = std::max(top, volume_top(*v, x, y));
                    if (v->kind == NavWaterVolume::Kind::Sea) sea_top = std::max(sea_top, volume_top(*v, x, y));
                }
                if (!wet || anti) continue;
                chf.areas[i] = sea_top - z > agent.height_cm ? RC_NULL_AREA
                               : top - z <= kNavWadeDepthCm  ? kNavAreaShallow
                                                             : kNavAreaWater;
            }
        }
}

// The shape surfaces over a tile, bucketed by 1 m column: the floor under a point (Recast's frame: x, y up, z).
class Surfaces {
public:
    Surfaces(const std::vector<float>& verts, const std::vector<int>& tris, const float bmin[3], const float bmax[3])
        : verts_(verts), x0_(bmin[0] - kCell), z0_(bmin[2] - kCell),
          nx_(static_cast<int>((bmax[0] - bmin[0]) / kCell) + 3), nz_(static_cast<int>((bmax[2] - bmin[2]) / kCell) + 3),
          cells_(static_cast<size_t>(nx_) * nz_) {
        for (size_t t = 0; t + 2 < tris.size(); t += 3) {
            const float *a = &verts[tris[t] * 3], *b = &verts[tris[t + 1] * 3], *c = &verts[tris[t + 2] * 3];
            // Only floors: a triangle facing up (the soup's winding, turned for Recast's frame in build_nav_mesh).
            const float ux = b[0] - a[0], uz = b[2] - a[2], vx = c[0] - a[0], vz = c[2] - a[2];
            if (uz * vx - ux * vz <= 0.01f) continue;
            const int i0 = std::max(0, cell(std::min({a[0], b[0], c[0]}), x0_)), i1 = std::min(nx_ - 1, cell(std::max({a[0], b[0], c[0]}), x0_));
            const int j0 = std::max(0, cell(std::min({a[2], b[2], c[2]}), z0_)), j1 = std::min(nz_ - 1, cell(std::max({a[2], b[2], c[2]}), z0_));
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) cells_[static_cast<size_t>(j) * nx_ + i].push_back(static_cast<int>(t));
        }
        tris_ = &tris;
    }

    /// The highest floor under (x, z) between `lo` and `hi`, or the one nearest `near` when `nearest`.
    std::optional<float> at(float x, float z, float lo, float hi, bool nearest = false, float near = 0) const {
        const int i = cell(x, x0_), j = cell(z, z0_);
        if (!tris_ || i < 0 || j < 0 || i >= nx_ || j >= nz_) return std::nullopt;
        std::optional<float> best;
        for (const int t : cells_[static_cast<size_t>(j) * nx_ + i]) {
            const float *a = &verts_[(*tris_)[t] * 3], *b = &verts_[(*tris_)[t + 1] * 3], *c = &verts_[(*tris_)[t + 2] * 3];
            const float d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2]);
            if (std::abs(d) < 1e-6f) continue;
            const float u = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / d;
            const float v = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / d;
            constexpr float kEdge = -1e-4f;
            if (u < kEdge || v < kEdge || u + v > 1 - kEdge) continue;
            const float y = u * a[1] + v * b[1] + (1 - u - v) * c[1];
            if (y < lo || y > hi) continue;
            if (!best || (nearest ? std::abs(y - near) < std::abs(*best - near) : y > *best)) best = y;
        }
        return best;
    }

private:
    static constexpr float kCell = 100.f;
    static int cell(float v, float origin) { return static_cast<int>(std::floor((v - origin) / kCell)); }
    const std::vector<float>& verts_;
    const std::vector<int>* tris_ = nullptr;
    float x0_, z0_;
    int nx_, nz_;
    std::vector<std::vector<int>> cells_;
};

// Recast keeps a floor's height in whole cells (20 cm) rounded up from the highest point of the surface in the cell's
// column, and a contour corner takes the highest of the cells round it, so its floor stood over the shapes: 31 cm at
// the median, 43 at p90 (measure_heights, regions r6_8 and r4_3), and retail's creatures walking (NavWalking, the
// captures) stood 24 cm under it at the median against their own height over the landscape
// (2026-10-08; docs/navmesh.md "Heights"). Each corner of the tile's polygons and of its detail triangles is put on the
// highest floor triangle under it from `drop` cm below to 5 cm over; one with none there (past a shape's edge, inside
// a body's radius of a wall) keeps Recast's. Only heights move, so the tile's outline, links and triangles stay; each
// bounding box of its tree is widened by the most a corner moved. Returns the corners moved and the ones left.
std::pair<size_t, size_t> settle_heights(std::vector<uint8_t>& tile, const Surfaces& floors, float drop) {
    auto* header = reinterpret_cast<dtMeshHeader*>(tile.data());
    uint8_t* at = tile.data() + dtAlign4(sizeof(dtMeshHeader));
    auto* tile_verts = reinterpret_cast<float*>(at);
    at += dtAlign4(sizeof(float) * 3 * header->vertCount);
    at += dtAlign4(sizeof(dtPoly) * header->polyCount);
    at += dtAlign4(sizeof(dtLink) * header->maxLinkCount);
    at += dtAlign4(sizeof(dtPolyDetail) * header->detailMeshCount);
    auto* detail_verts = reinterpret_cast<float*>(at);
    at += dtAlign4(sizeof(float) * 3 * header->detailVertCount);
    at += dtAlign4(4 * header->detailTriCount);
    auto* bv = reinterpret_cast<dtBVNode*>(at);
    size_t moved = 0, left = 0;
    float most = 0;
    auto settle = [&](float* v, int n) {
        for (int i = 0; i < n; ++i, v += 3) {
            const auto y = floors.at(v[0], v[2], v[1] - drop, v[1] + 5.f);
            if (!y) {
                ++left;
                continue;
            }
            most = std::max(most, std::abs(*y - v[1]));
            v[1] = *y;
            ++moved;
        }
    };
    const int ground_verts = std::max(0, header->vertCount - header->offMeshConCount * 2);
    settle(tile_verts, ground_verts);
    settle(detail_verts, header->detailVertCount);
    const auto widen = static_cast<unsigned short>(std::ceil(most * header->bvQuantFactor) + 1);
    for (int i = 0; i < header->bvNodeCount; ++i) {
        bv[i].bmin[1] = static_cast<unsigned short>(std::max(0, bv[i].bmin[1] - widen));
        bv[i].bmax[1] = static_cast<unsigned short>(std::min(0xffff, bv[i].bmax[1] + widen));
    }
    return {moved, left};
}

// How far the tile's floor lies from the shapes': at each detail triangle's middle and its edges' middles, the
// navmesh's height (the triangle's plane) against the nearest floor triangle within a metre. Into `hist` by whole cm.
void measure_heights(const std::vector<uint8_t>& tile, const Surfaces& floors, std::vector<size_t>& hist) {
    const auto* header = reinterpret_cast<const dtMeshHeader*>(tile.data());
    const uint8_t* at = tile.data() + dtAlign4(sizeof(dtMeshHeader));
    const auto* tile_verts = reinterpret_cast<const float*>(at);
    at += dtAlign4(sizeof(float) * 3 * header->vertCount);
    const auto* polys = reinterpret_cast<const dtPoly*>(at);
    at += dtAlign4(sizeof(dtPoly) * header->polyCount);
    at += dtAlign4(sizeof(dtLink) * header->maxLinkCount);
    const auto* details = reinterpret_cast<const dtPolyDetail*>(at);
    at += dtAlign4(sizeof(dtPolyDetail) * header->detailMeshCount);
    const auto* detail_verts = reinterpret_cast<const float*>(at);
    at += dtAlign4(sizeof(float) * 3 * header->detailVertCount);
    const auto* detail_tris = at;
    for (int p = 0; p < header->polyCount; ++p) {
        const dtPoly& poly = polys[p];
        if (poly.getType() != DT_POLYTYPE_GROUND) continue;
        const dtPolyDetail& d = details[p];
        for (unsigned k = 0; k < d.triCount; ++k) {
            const uint8_t* t = &detail_tris[(d.triBase + k) * 4];
            const float* c[3];
            for (int m = 0; m < 3; ++m)
                c[m] = t[m] < poly.vertCount ? &tile_verts[poly.verts[t[m]] * 3] : &detail_verts[(d.vertBase + t[m] - poly.vertCount) * 3];
            const float weights[4][3] = {{1 / 3.f, 1 / 3.f, 1 / 3.f}, {.5f, .5f, 0}, {0, .5f, .5f}, {.5f, 0, .5f}};
            for (const auto& w : weights) {
                float q[3];
                for (int a = 0; a < 3; ++a) q[a] = w[0] * c[0][a] + w[1] * c[1][a] + w[2] * c[2][a];
                const auto y = floors.at(q[0], q[2], q[1] - 100.f, q[1] + 100.f, true, q[1]);
                if (!y) continue;
                ++hist[std::min<size_t>(hist.size() - 1, static_cast<size_t>(std::abs(*y - q[1])))];
            }
        }
    }
}

// One tile of one agent: Recast's own sample (Sample_TileMesh::buildTileMesh)
// with retail's agent. Returns Detour's tile data, empty for no floor.
std::vector<uint8_t> build_tile(const std::vector<float>& verts, const std::vector<int>& tris, const NavAgentSpec& agent,
                                int tile_cells, int tx, int ty, const float origin[3], float y_min, float y_max,
                                int max_polys, const std::vector<const NavWaterVolume*>& water,
                                const std::vector<const NavOffMeshLink*>& tile_links, std::string& why,
                                int& polys, int& water_polys, NavBuildReport* heights, std::mutex* heights_mu) {
    why.clear();
    polys = 0;
    water_polys = 0;
    if (tris.empty()) return {};
    rcContext ctx(false);
    rcConfig cfg{};
    cfg.cs = agent.cell_cm;
    cfg.ch = agent.cell_height_cm;
    cfg.walkableSlopeAngle = agent.max_slope_deg;
    cfg.walkableHeight = static_cast<int>(std::ceil(agent.height_cm / cfg.ch));
    cfg.walkableClimb = static_cast<int>(std::floor(agent.climb_cm / cfg.ch));
    cfg.walkableRadius = static_cast<int>(std::ceil(agent.radius_cm / cfg.cs));
    cfg.maxEdgeLen = static_cast<int>(1200.f / cfg.cs);
    cfg.maxSimplificationError = 1.5f;   // DefaultEngine.ini MaxSimplificationError
    cfg.minRegionArea = 8 * 8;
    cfg.mergeRegionArea = 20 * 20;
    cfg.maxVertsPerPoly = 6;
    cfg.tileSize = tile_cells;
    cfg.borderSize = cfg.walkableRadius + 3;
    cfg.width = cfg.height = cfg.tileSize + cfg.borderSize * 2;
    // Recast's sample: a detail sample every 6 cells, kept where the floor is a cell off (agent.detail_error_cm). The
    // corners are then put on the shapes (settle_heights).
    cfg.detailSampleDist = cfg.cs * 6;
    cfg.detailSampleMaxError = agent.detail_error_cm;
    const float tile_world = tile_cells * cfg.cs;
    cfg.bmin[0] = origin[0] + tx * tile_world - cfg.borderSize * cfg.cs;
    cfg.bmin[1] = y_min;
    cfg.bmin[2] = origin[2] + ty * tile_world - cfg.borderSize * cfg.cs;
    cfg.bmax[0] = origin[0] + (tx + 1) * tile_world + cfg.borderSize * cfg.cs;
    cfg.bmax[1] = y_max;
    cfg.bmax[2] = origin[2] + (ty + 1) * tile_world + cfg.borderSize * cfg.cs;

    Owned<rcHeightfield, rcFreeHeightField> solid(rcAllocHeightfield());
    if (!rcCreateHeightfield(&ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) return why = "recast: heightfield", std::vector<uint8_t>{};
    const int nverts = static_cast<int>(verts.size() / 3), ntris = static_cast<int>(tris.size() / 3);
    std::vector<unsigned char> areas(ntris, 0);
    rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, verts.data(), nverts, tris.data(), ntris, areas.data());
    if (!rcRasterizeTriangles(&ctx, verts.data(), nverts, tris.data(), areas.data(), ntris, *solid, cfg.walkableClimb))
        return why = "recast: rasterize", std::vector<uint8_t>{};
    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid);
    rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid);
    rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *solid);

    Owned<rcCompactHeightfield, rcFreeCompactHeightfield> chf(rcAllocCompactHeightfield());
    if (!rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid, *chf)) return why = "recast: compact heightfield", std::vector<uint8_t>{};
    if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf)) return why = "recast: erode", std::vector<uint8_t>{};
    if (!water.empty()) mark_water(*chf, water, agent);
    if (!rcBuildDistanceField(&ctx, *chf)) return why = "recast: distance field", std::vector<uint8_t>{};
    if (!rcBuildRegions(&ctx, *chf, cfg.borderSize, cfg.minRegionArea, cfg.mergeRegionArea)) return why = "recast: regions", std::vector<uint8_t>{};
    Owned<rcContourSet, rcFreeContourSet> cset(rcAllocContourSet());
    if (!rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset)) return why = "recast: contours", std::vector<uint8_t>{};
    if (cset->nconts == 0) return {};
    Owned<rcPolyMesh, rcFreePolyMesh> pmesh(rcAllocPolyMesh());
    // More than 65535 corners in one tile is the one limit left with 64-bit references (Detour keeps them in 16 bits).
    if (!rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pmesh)) return why = "recast: polygon mesh (over 65535 corners?)", std::vector<uint8_t>{};
    Owned<rcPolyMeshDetail, rcFreePolyMeshDetail> dmesh(rcAllocPolyMeshDetail());
    if (!rcBuildPolyMeshDetail(&ctx, *pmesh, *chf, cfg.detailSampleDist, cfg.detailSampleMaxError, *dmesh))
        return why = "recast: detail mesh", std::vector<uint8_t>{};
    if (pmesh->npolys == 0) return {};
    if (pmesh->npolys + static_cast<int>(tile_links.size()) > max_polys)
        return why = std::to_string(pmesh->npolys) + " polygons, more than a reference names", std::vector<uint8_t>{};
    for (int i = 0; i < pmesh->npolys; ++i) {
        pmesh->flags[i] = nav_area_flags(pmesh->areas[i]);
        if (pmesh->flags[i] & NavMesh::kFlagWater) ++water_polys;
    }

    std::vector<float> con_verts;
    std::vector<float> con_rad;
    std::vector<unsigned char> con_dir;
    std::vector<unsigned char> con_areas;
    std::vector<unsigned short> con_flags;
    std::vector<unsigned int> con_ids;
    if (!tile_links.empty()) {
        con_verts.reserve(tile_links.size() * 6);
        con_rad.reserve(tile_links.size());
        con_dir.reserve(tile_links.size());
        con_areas.reserve(tile_links.size());
        con_flags.reserve(tile_links.size());
        con_ids.reserve(tile_links.size());
        for (const auto* l : tile_links) {
            // Game (x, y, z) -> Recast (x, z, y).
            con_verts.push_back(l->start[0]);
            con_verts.push_back(l->start[2]);
            con_verts.push_back(l->start[1]);
            con_verts.push_back(l->end[0]);
            con_verts.push_back(l->end[2]);
            con_verts.push_back(l->end[1]);
            con_rad.push_back(std::max(l->radius_cm, agent.radius_cm));
            con_dir.push_back(l->bidirectional ? DT_OFFMESH_CON_BIDIR : 0);
            con_areas.push_back(l->area);
            con_flags.push_back(l->flags);
            con_ids.push_back(l->user_id);
        }
    }

    dtNavMeshCreateParams params{};
    params.verts = pmesh->verts;
    params.vertCount = pmesh->nverts;
    params.polys = pmesh->polys;
    params.polyAreas = pmesh->areas;
    params.polyFlags = pmesh->flags;
    params.polyCount = pmesh->npolys;
    params.nvp = pmesh->nvp;
    params.detailMeshes = dmesh->meshes;
    params.detailVerts = dmesh->verts;
    params.detailVertsCount = dmesh->nverts;
    params.detailTris = dmesh->tris;
    params.detailTriCount = dmesh->ntris;
    params.offMeshConVerts = con_verts.empty() ? nullptr : con_verts.data();
    params.offMeshConRad = con_rad.empty() ? nullptr : con_rad.data();
    params.offMeshConDir = con_dir.empty() ? nullptr : con_dir.data();
    params.offMeshConAreas = con_areas.empty() ? nullptr : con_areas.data();
    params.offMeshConFlags = con_flags.empty() ? nullptr : con_flags.data();
    params.offMeshConUserID = con_ids.empty() ? nullptr : con_ids.data();
    params.offMeshConCount = static_cast<int>(con_rad.size());
    params.walkableHeight = agent.height_cm;
    params.walkableRadius = agent.radius_cm;
    params.walkableClimb = agent.climb_cm;
    params.tileX = tx;
    params.tileY = ty;
    params.tileLayer = 0;
    rcVcopy(params.bmin, pmesh->bmin);
    rcVcopy(params.bmax, pmesh->bmax);
    params.cs = cfg.cs;
    params.ch = cfg.ch;
    params.buildBvTree = true;
    unsigned char* data = nullptr;
    int size = 0;
    if (!dtCreateNavMeshData(&params, &data, &size)) return why = "detour: tile data", std::vector<uint8_t>{};
    std::vector<uint8_t> out(data, data + size);
    dtFree(data);
    if (!repair_nav_detail_boundaries(out.data(), out.size()))
        return why = "detour: invalid detail boundaries", std::vector<uint8_t>{};
    polys = pmesh->npolys;
    if (heights) {
        // Two cells (Recast rounds up, and a slope climbs within a cell's column) and the detail's own error.
        const Surfaces floors(verts, tris, pmesh->bmin, pmesh->bmax);
        const bool measure = agent.name == "Default";
        std::vector<size_t> before(heights->height_error_cm.size(), 0), after(before.size(), 0);
        if (measure) measure_heights(out, floors, before);
        const auto [moved, left] = settle_heights(out, floors, 2 * cfg.ch + cfg.cs * 2 + cfg.detailSampleMaxError);
        if (measure) measure_heights(out, floors, after);
        std::lock_guard lock(*heights_mu);
        heights->corners_settled += moved;
        heights->corners_left += left;
        for (size_t k = 0; k < after.size(); ++k) heights->height_error_cm[k] += after[k], heights->recast_height_error_cm[k] += before[k];
    }
    return out;
}

template <class T>
void put(std::vector<uint8_t>& out, const T& v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof(T));
}

}  // namespace

unsigned short nav_area_flags(unsigned char area) {
    // The server's walkers go by kFlagWalk alone (NavMesh::path, near_mesh).
    return area == RC_WALKABLE_AREA  ? NavMesh::kFlagWalk
           : area == kNavAreaShallow ? NavMesh::kFlagWalk | NavMesh::kFlagWater
           : area == kNavAreaWater   ? NavMesh::kFlagWater
                                     : 0;
}

std::vector<uint8_t> build_nav_mesh(const NavSoup& soup, double min_x, double min_y, double max_x, double max_y,
                                    const std::vector<NavAgentSpec>& agents, int tile_cells, int threads,
                                    NavBuildReport& report, const NavGrid* grid,
                                    const std::vector<NavWaterVolume>& water,
                                    const std::vector<NavOffMeshLink>& links) {
    // Detour names a polygon by tile and index in 64 bits (third_party, DT_POLYREF64): any tile Recast can make fits.
    static_assert(sizeof(dtPolyRef) == 8, "Detour must be built with DT_POLYREF64 (CMakeLists.txt, aoc_detour)");
    constexpr int max_polys = 1 << DT_POLY_BITS;
    // Recast is y up: the game's (x, y, z) goes over as (x, z, y), a mirror,
    // so each triangle's corners are taken in the other order to keep its
    // floor facing up.
    std::vector<float> verts(soup.verts.size());
    float y_min = std::numeric_limits<float>::max(), y_max = std::numeric_limits<float>::lowest();
    for (size_t i = 0; i + 2 < soup.verts.size(); i += 3) {
        verts[i] = soup.verts[i];
        verts[i + 1] = soup.verts[i + 2];
        verts[i + 2] = soup.verts[i + 1];
        y_min = std::min(y_min, verts[i + 1]);
        y_max = std::max(y_max, verts[i + 1]);
    }
    // Heights are counted in cells from the bottom of the box Recast fills: a
    // bottom on whole metres puts every region's cells on the same scale (both
    // agents' cell heights divide 100 cm), so a floor on a region's edge comes
    // out at the same height from either side.
    const float y_lo = std::floor((y_min - 100.f) / 100.f) * 100.f, y_hi = std::ceil((y_max + 100.f) / 100.f) * 100.f;
    const size_t ntris = soup.tris.size() / 3;
    std::vector<uint8_t> out(NavMesh::kMagic, NavMesh::kMagic + 8);
    put(out, NavMesh::kVersion);
    put(out, static_cast<uint32_t>(agents.size()));
    const float origin[3] = {static_cast<float>(grid ? grid->origin_x : min_x), 0.f,
                             static_cast<float>(grid ? grid->origin_y : min_y)};
    // Each water volume's footprint (min x, min y, max x, max y): a tile asks only the volumes reaching it.
    std::vector<std::array<double, 4>> water_box;
    for (const auto& v : water) {
        double rx = 0, ry = 0;
        for (int i = 0; i < 3; ++i) rx += std::abs(v.axes[i][0]) * v.extent[i], ry += std::abs(v.axes[i][1]) * v.extent[i];
        water_box.push_back({v.center[0] - rx, v.center[1] - ry, v.center[0] + rx, v.center[1] + ry});
    }
    for (const auto& agent : agents) {
        const float tile_world = tile_cells * agent.cell_cm;
        // The tiles whose low corner lies in the rectangle (on a grid, two
        // regions that share an edge never both make a tile, nor neither).
        int tx0 = 0, ty0 = 0, tiles_x = 0, tiles_y = 0;
        if (grid) {
            tx0 = static_cast<int>(std::ceil((min_x - origin[0]) / tile_world));
            ty0 = static_cast<int>(std::ceil((min_y - origin[2]) / tile_world));
            tiles_x = std::max(0, static_cast<int>(std::ceil((max_x - origin[0]) / tile_world)) - tx0);
            tiles_y = std::max(0, static_cast<int>(std::ceil((max_y - origin[2]) / tile_world)) - ty0);
        } else {
            tiles_x = static_cast<int>(std::ceil((max_x - min_x) / tile_world));
            tiles_y = static_cast<int>(std::ceil((max_y - min_y) / tile_world));
        }
        const uint32_t max_tiles = next_pow2(static_cast<uint32_t>(std::max(1, tiles_x * tiles_y)));
        // Which triangles each tile rasterizes: those whose footprint reaches
        // into the tile and its border.
        const float border = (std::ceil(agent.radius_cm / agent.cell_cm) + 3) * agent.cell_cm;
        std::vector<std::vector<int>> bucket(static_cast<size_t>(tiles_x) * tiles_y);
        for (size_t t = 0; t < ntris; ++t) {
            float lo_x = std::numeric_limits<float>::max(), hi_x = std::numeric_limits<float>::lowest(), lo_z = lo_x, hi_z = hi_x;
            for (int k = 0; k < 3; ++k) {
                const float* v = &verts[soup.tris[t * 3 + k] * 3];
                lo_x = std::min(lo_x, v[0]); hi_x = std::max(hi_x, v[0]);
                lo_z = std::min(lo_z, v[2]); hi_z = std::max(hi_z, v[2]);
            }
            const int x0 = std::max(0, static_cast<int>(std::floor((lo_x - border - origin[0]) / tile_world)) - tx0);
            const int x1 = std::min(tiles_x - 1, static_cast<int>(std::floor((hi_x + border - origin[0]) / tile_world)) - tx0);
            const int z0 = std::max(0, static_cast<int>(std::floor((lo_z - border - origin[2]) / tile_world)) - ty0);
            const int z1 = std::min(tiles_y - 1, static_cast<int>(std::floor((hi_z + border - origin[2]) / tile_world)) - ty0);
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    auto& b = bucket[static_cast<size_t>(z) * tiles_x + x];
                    b.push_back(static_cast<int>(soup.tris[t * 3]));
                    b.push_back(static_cast<int>(soup.tris[t * 3 + 2]));
                    b.push_back(static_cast<int>(soup.tris[t * 3 + 1]));
                }
        }
        std::vector<std::vector<uint8_t>> data(bucket.size());
        std::atomic<size_t> next{0}, polys{0}, water_polys{0}, empty{0}, failed{0};
        std::mutex problems_mu;
        auto work = [&] {
            for (size_t i; (i = next++) < bucket.size();) {
                std::string why;
                int n = 0;
                const int tx = tx0 + static_cast<int>(i % tiles_x), ty = ty0 + static_cast<int>(i / tiles_x);
                // In one order whatever order the soup came in: Recast's merging of spans that overlap depends a
                // little on which comes first, so a region's tile and the same tile from a build of other bounds
                // (a seam strip, the whole world) came out a few polygons apart (one tile in 120, 2026-10-07).
                {
                    auto& b = bucket[i];
                    std::vector<size_t> order(b.size() / 3);
                    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
                    auto corner = [&](size_t t, int c) { return &verts[static_cast<size_t>(b[t * 3 + c]) * 3]; };
                    std::sort(order.begin(), order.end(), [&](size_t l, size_t r) {
                        for (int c = 0; c < 3; ++c) {
                            const float *p = corner(l, c), *q = corner(r, c);
                            for (int d = 0; d < 3; ++d)
                                if (p[d] != q[d]) return p[d] < q[d];
                        }
                        return false;
                    });
                    std::vector<int> sorted(b.size());
                    for (size_t k = 0; k < order.size(); ++k)
                        for (int c = 0; c < 3; ++c) sorted[k * 3 + c] = b[order[k] * 3 + c];
                    b.swap(sorted);
                }
                // The tile's own heights, not the region's: Recast counts a span's height in 13 bits (8191 cells,
                // 1638 m of 20 cm), and everything over that piles up at the top. With 10 cm cells (819 m) six regions
                // reached further than that from their lowest shape to their highest (r3_8: -644 m to +582 m), which
                // flattened every floor over 175 m there. Whole metres keep the cells on one scale, as y_lo does.
                float lo = y_hi, hi = y_lo;
                for (const int v : bucket[i]) lo = std::min(lo, verts[static_cast<size_t>(v) * 3 + 1]), hi = std::max(hi, verts[static_cast<size_t>(v) * 3 + 1]);
                lo = std::max(y_lo, std::floor((lo - 100.f) / 100.f) * 100.f);
                hi = std::min(y_hi, std::ceil((hi + 100.f) / 100.f) * 100.f);
                const float most = std::floor(RC_SPAN_MAX_HEIGHT * agent.cell_height_cm / 100.f) * 100.f - 100.f;
                if (hi - lo > most) {
                    // Still too tall (a deep shape under a mountain): the top 1637 m are kept, where bodies walk.
                    std::lock_guard lock(problems_mu);
                    report.log += agent.name + ": tile (" + std::to_string(tx) + ", " + std::to_string(ty) + ") spans " +
                                  std::to_string(static_cast<int>((hi - lo) / 100)) + " m; shapes under " +
                                  std::to_string(static_cast<int>((hi - most) / 100)) + " m left out\n";
                    lo = hi - most;
                }
                std::vector<const NavWaterVolume*> wet;
                {
                    const double x0 = origin[0] + tx * tile_world - border, y0 = origin[2] + ty * tile_world - border;
                    const double x1 = x0 + tile_world + 2 * border, y1 = y0 + tile_world + 2 * border;
                    for (size_t k = 0; k < water.size(); ++k)
                        if (water_box[k][0] <= x1 && water_box[k][2] >= x0 && water_box[k][1] <= y1 && water_box[k][3] >= y0)
                            wet.push_back(&water[k]);
                }
                std::vector<const NavOffMeshLink*> tile_links;
                if (!links.empty()) {
                    const double lx0 = origin[0] + tx * tile_world, ly0 = origin[2] + ty * tile_world;
                    const double lx1 = lx0 + tile_world, ly1 = ly0 + tile_world;
                    for (const auto& l : links)
                        if (l.start[0] >= lx0 && l.start[0] < lx1 && l.start[1] >= ly0 && l.start[1] < ly1)
                            tile_links.push_back(&l);
                }
                int w = 0;
                data[i] = build_tile(verts, bucket[i], agent, tile_cells, tx, ty, origin, lo, hi, max_polys, wet,
                                     tile_links, why, n, w, &report, &problems_mu);
                water_polys += w;
                std::vector<int>().swap(bucket[i]);
                if (!why.empty()) {
                    ++failed;
                    std::lock_guard lock(problems_mu);
                    report.problems.push_back({agent.name, tx, ty, why});
                } else if (data[i].empty()) {
                    ++empty;
                }
                polys += n;
            }
        };
        std::vector<std::thread> pool;
        for (int i = 0; i < std::max(1, threads); ++i) pool.emplace_back(work);
        for (auto& t : pool) t.join();

        char name[16] = {};
        std::strncpy(name, agent.name.c_str(), sizeof(name) - 1);
        put(out, name);
        put(out, agent.radius_cm);
        put(out, agent.height_cm);
        put(out, agent.climb_cm);
        put(out, origin);
        put(out, tile_world);
        put(out, tile_world);
        put(out, static_cast<int>(max_tiles));
        put(out, max_polys);
        const auto count = static_cast<uint32_t>(std::count_if(data.begin(), data.end(), [](const auto& d) { return !d.empty(); }));
        put(out, count);
        for (const auto& d : data) {
            if (d.empty()) continue;
            put(out, static_cast<uint32_t>(d.size()));
            out.insert(out.end(), d.begin(), d.end());
        }
        report.tiles += count;
        report.empty_tiles += empty;
        report.failed_tiles += failed;
        report.polys += polys;
        report.water_polys += water_polys;
        report.log += agent.name + ": " + std::to_string(count) + " tiles of " + std::to_string(bucket.size()) + " (" +
                      std::to_string(empty.load()) + " empty, " + std::to_string(failed.load()) + " failed), " +
                      std::to_string(polys.load()) + " polygons, " + std::to_string(water_polys.load()) + " on water\n";
    }
    return out;
}

}  // namespace aoc::world
