// Holds the bodies for structure_collision.h; its file comment explains the
// thing, and docs/structure-collision.md the file and how it was checked.
#include "world/structure_collision.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <numeric>
#include <shared_mutex>
#include <unordered_map>

namespace aoc::world {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr size_t kHeaderBytes = 96, kMeshEntryBytes = 48, kTileEntryBytes = 48, kPlacementBytes = 56;
// Two hits of one placement this close along a line, facing the same way,
// are the one surface met on the edge two of its triangles share.
constexpr double kSameSurfaceCm = 1e-3;
// How thick the solid over a face looking down that nothing closes is: a
// cave shell's ceiling (StructureCollision::Impl::vertical).
constexpr double kOpenAboveCm = 300.0;

// A bounding volume hierarchy over boxes. An inner node's two children are
// side by side, the left at `first`; a leaf holds `count` items from
// `first`, the items themselves reordered to lie that way.
struct Node {
    float lo[3], hi[3];
    uint32_t first = 0;
    uint32_t count = 0;   // 0: an inner node
};

// Builds over `n` boxes (`lo`, `hi`: 3 floats each), returning the nodes and
// the order the items are to be laid out in.
std::vector<Node> build_bvh(const std::vector<float>& lo, const std::vector<float>& hi, uint32_t leaf_size,
                            std::vector<uint32_t>& order) {
    const size_t n = lo.size() / 3;
    order.resize(n);
    std::iota(order.begin(), order.end(), 0u);
    std::vector<Node> nodes;
    if (n == 0) return nodes;
    nodes.reserve(2 * (n / leaf_size + 1));
    std::vector<float> centre(n * 3);
    for (size_t i = 0; i < n * 3; ++i) centre[i] = 0.5f * (lo[i] + hi[i]);
    struct Work { uint32_t begin, end, node; };
    std::vector<Work> stack;
    nodes.emplace_back();
    stack.push_back({0, static_cast<uint32_t>(n), 0});
    while (!stack.empty()) {
        const Work w = stack.back();
        stack.pop_back();
        Node node;
        float clo[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        float chi[3] = {-clo[0], -clo[1], -clo[2]};
        for (int a = 0; a < 3; ++a) {
            node.lo[a] = std::numeric_limits<float>::max();
            node.hi[a] = -std::numeric_limits<float>::max();
        }
        for (uint32_t k = w.begin; k < w.end; ++k) {
            const uint32_t i = order[k];
            for (int a = 0; a < 3; ++a) {
                node.lo[a] = std::min(node.lo[a], lo[3 * i + a]);
                node.hi[a] = std::max(node.hi[a], hi[3 * i + a]);
                clo[a] = std::min(clo[a], centre[3 * i + a]);
                chi[a] = std::max(chi[a], centre[3 * i + a]);
            }
        }
        const uint32_t count = w.end - w.begin;
        int axis = 0;
        for (int a = 1; a < 3; ++a)
            if (chi[a] - clo[a] > chi[axis] - clo[axis]) axis = a;
        if (count <= leaf_size || !(chi[axis] > clo[axis])) {
            node.first = w.begin;
            node.count = count;
            nodes[w.node] = node;
            continue;
        }
        const uint32_t mid = w.begin + count / 2;
        std::nth_element(order.begin() + w.begin, order.begin() + mid, order.begin() + w.end,
                         [&](uint32_t p, uint32_t q) { return centre[3 * p + axis] < centre[3 * q + axis]; });
        const auto left = static_cast<uint32_t>(nodes.size());
        nodes.emplace_back();
        nodes.emplace_back();
        node.first = left;
        node.count = 0;
        nodes[w.node] = node;
        stack.push_back({mid, w.end, left + 1});
        stack.push_back({w.begin, mid, left});
    }
    return nodes;
}

// A line o + t d with 1/d worked out once: a walk down a tree asks every box
// on its way, and the three divides were most of the asking (live profile
// 2026-11-03: slab was a quarter of the creatures' movement pass).
struct Ray {
    const double* o;
    double inv[3];
    bool flat[3];
    Ray(const double o_[3], const double d[3]) : o(o_) {
        for (int a = 0; a < 3; ++a) {
            flat[a] = std::abs(d[a]) < 1e-300;
            inv[a] = flat[a] ? 0.0 : 1.0 / d[a];
        }
    }
};

// Where along the ray the box is, within [t0, t1].
bool slab(const float lo[3], const float hi[3], const Ray& r, double& t0, double& t1) {
    const double* o = r.o;
    for (int a = 0; a < 3; ++a) {
        if (r.flat[a]) {
            if (o[a] < lo[a] || o[a] > hi[a]) return false;
            continue;
        }
        const double inv = r.inv[a];
        double ta = (lo[a] - o[a]) * inv, tb = (hi[a] - o[a]) * inv;
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return false;
    }
    return true;
}

// Moeller-Trumbore, in double, edges inclusive: a line through the edge two
// triangles share meets both, and the caller keeps one.
bool ray_triangle(const double o[3], const double d[3], const float* v0, const float* v1, const float* v2,
                  double& t, double n[3]) {
    const double e1[3] = {double(v1[0]) - v0[0], double(v1[1]) - v0[1], double(v1[2]) - v0[2]};
    const double e2[3] = {double(v2[0]) - v0[0], double(v2[1]) - v0[1], double(v2[2]) - v0[2]};
    const double p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
    const double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (std::abs(det) < 1e-12) return false;
    const double inv = 1.0 / det;
    const double s[3] = {o[0] - v0[0], o[1] - v0[1], o[2] - v0[2]};
    const double u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
    if (u < -1e-9 || u > 1 + 1e-9) return false;
    const double q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
    const double v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
    if (v < -1e-9 || u + v > 1 + 1e-9) return false;
    t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
    n[0] = e1[1] * e2[2] - e1[2] * e2[1];
    n[1] = e1[2] * e2[0] - e1[0] * e2[2];
    n[2] = e1[0] * e2[1] - e1[1] * e2[0];
    return true;
}

template <class T>
bool read(std::istream& in, T& value) {
    in.read(reinterpret_cast<char*>(&value), sizeof value);
    return static_cast<bool>(in);
}

uint64_t cell_key(int64_t cx, int64_t cy) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
}

}  // namespace

struct StructureCollision::Impl {
    struct MeshInfo {
        uint64_t offset = 0;
        uint32_t verts = 0, tris = 0, flags = 0;
        float lo[3] = {}, hi[3] = {};
    };
    struct TileInfo {
        int32_t tx = 0, ty = 0;
        uint64_t offset = 0;
        uint32_t count = 0;
        float lo[3] = {}, hi[3] = {};
    };
    struct Mesh {
        std::vector<float> v;          // 3 a vertex, decoded
        std::vector<uint16_t> tri16;   // 3 a triangle, in leaf order
        std::vector<uint32_t> tri32;   // instead, past 65,536 vertices
        std::vector<Node> nodes;
        uint32_t index(size_t k) const { return tri32.empty() ? tri16[k] : tri32[k]; }
        size_t triangles() const { return (tri32.empty() ? tri16.size() : tri32.size()) / 3; }
    };
    struct Placement {
        uint32_t mesh = 0, flags = 0;
        float m[12] = {};          // world = m * local + column 3; x, y from the tile's corner
        float lo[3] = {}, hi[3] = {};   // world bounds, x, y from the tile's corner
    };
    struct Tile {
        double ox = 0, oy = 0;
        std::vector<Placement> placements;   // in leaf order
        std::vector<Node> nodes;
    };
    // A placement's transform and its inverse, in double.
    struct Frame {
        double a[9], t[3], inv[9];
        bool ok = false;
        explicit Frame(const Placement& p) {
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) a[3 * r + c] = p.m[4 * r + c];
                t[r] = p.m[4 * r + 3];
            }
            const double c00 = a[4] * a[8] - a[5] * a[7], c01 = a[5] * a[6] - a[3] * a[8], c02 = a[3] * a[7] - a[4] * a[6];
            const double det = a[0] * c00 + a[1] * c01 + a[2] * c02;
            if (!(std::abs(det) > 1e-12)) return;
            const double k = 1.0 / det;
            inv[0] = c00 * k; inv[1] = (a[2] * a[7] - a[1] * a[8]) * k; inv[2] = (a[1] * a[5] - a[2] * a[4]) * k;
            inv[3] = c01 * k; inv[4] = (a[0] * a[8] - a[2] * a[6]) * k; inv[5] = (a[2] * a[3] - a[0] * a[5]) * k;
            inv[6] = c02 * k; inv[7] = (a[1] * a[6] - a[0] * a[7]) * k; inv[8] = (a[0] * a[4] - a[1] * a[3]) * k;
            ok = true;
        }
        void to_local(const double p[3], double out[3]) const {
            const double q[3] = {p[0] - t[0], p[1] - t[1], p[2] - t[2]};
            for (int r = 0; r < 3; ++r) out[r] = inv[3 * r] * q[0] + inv[3 * r + 1] * q[1] + inv[3 * r + 2] * q[2];
        }
        void dir_to_local(const double d[3], double out[3]) const {
            for (int r = 0; r < 3; ++r) out[r] = inv[3 * r] * d[0] + inv[3 * r + 1] * d[1] + inv[3 * r + 2] * d[2];
        }
        // A local normal's world direction: the inverse transpose, which
        // keeps a mirrored placement's faces looking out.
        void normal_to_world(const double n[3], double out[3]) const {
            for (int c = 0; c < 3; ++c) out[c] = inv[c] * n[0] + inv[3 + c] * n[1] + inv[6 + c] * n[2];
        }
    };
    struct Cross {
        double t;
        float normal_z;
        bool up;
    };

    std::filesystem::path file;
    mutable std::ifstream in;
    double tile_size = 25600.0;
    uint32_t flags = 0;
    double region[4] = {};
    std::vector<MeshInfo> meshes;
    std::vector<TileInfo> tiles;
    std::vector<uint64_t> name_at;   // offset into names
    std::string names;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cover;   // a 256 m cell -> the tiles reaching into it

    // Per-thread scratch buffers so concurrent queries under a shared read lock never share
    // mutable working vectors and steady-state queries perform zero heap allocations.
    struct QueryScratch {
        std::vector<uint32_t> tile_ids;
        std::vector<Cross> crosses;
        std::vector<double> open_downs;
    };
    static QueryScratch& thread_scratch() {
        thread_local QueryScratch scratch;
        return scratch;
    }

    // Readers take a shared lock while tiles and meshes are already cached (the 99.9%+ steady-state
    // hot path); an exclusive lock is acquired only on a cold cache miss or when `prefetch` adopts
    // newly built tiles/meshes. Cached entries are never erased or moved once inserted, so raw
    // pointers to loaded Tile/Mesh objects stay valid across a shared->unique->shared upgrade.
    mutable std::shared_mutex mu;
    mutable std::vector<std::unique_ptr<Mesh>> mesh_cache;
    mutable std::vector<std::unique_ptr<Tile>> tile_cache;
    mutable std::vector<char> mesh_bad, tile_bad;
    mutable Stats stats;

    const Mesh* mesh(uint32_t id, std::shared_lock<std::shared_mutex>& shared) const {
        if (id >= meshes.size() || mesh_bad[id]) return nullptr;
        if (mesh_cache[id]) return mesh_cache[id].get();
        shared.unlock();
        const Mesh* loaded = nullptr;
        {
            std::unique_lock<std::shared_mutex> exclusive(mu);
            if (!mesh_bad[id]) {
                if (mesh_cache[id]) {
                    loaded = mesh_cache[id].get();
                } else if (auto m = build_mesh(id, in)) {
                    loaded = adopt_mesh(id, std::move(m));
                } else {
                    mesh_bad[id] = 1;
                }
            }
        }
        shared.lock();
        return loaded;
    }
    /// Takes a mesh built elsewhere (`prefetch`) into the cache, under `mu`: the first one in stays.
    const Mesh* adopt_mesh(uint32_t id, std::unique_ptr<Mesh> m) const {
        if (mesh_cache[id]) return mesh_cache[id].get();
        ++stats.meshes_loaded;
        stats.triangles_loaded += meshes[id].tris;
        mesh_cache[id] = std::move(m);
        return mesh_cache[id].get();
    }
    /// The mesh read from `from` and built, touching nothing shared: what `mesh` caches, and what `prefetch` builds with
    /// a file handle of its own, outside `mu`. Null for one that does not read.
    std::unique_ptr<Mesh> build_mesh(uint32_t id, std::ifstream& from) const {
        auto& in = from;
        const MeshInfo& info = meshes[id];
        auto m = std::make_unique<Mesh>();
        const bool wide = (info.flags & 1u) != 0;
        std::vector<uint16_t> q(size_t{info.verts} * 3);
        in.clear();
        in.seekg(static_cast<std::streamoff>(info.offset));
        in.read(reinterpret_cast<char*>(q.data()), static_cast<std::streamsize>(q.size() * sizeof(uint16_t)));
        std::vector<uint32_t> idx(size_t{info.tris} * 3);
        if (wide) {
            in.read(reinterpret_cast<char*>(idx.data()), static_cast<std::streamsize>(idx.size() * sizeof(uint32_t)));
        } else {
            std::vector<uint16_t> narrow(idx.size());
            in.read(reinterpret_cast<char*>(narrow.data()), static_cast<std::streamsize>(narrow.size() * sizeof(uint16_t)));
            std::copy(narrow.begin(), narrow.end(), idx.begin());
        }
        if (!in || std::any_of(idx.begin(), idx.end(), [&](uint32_t i) { return i >= info.verts; })) return nullptr;
        m->v.resize(q.size());
        for (size_t i = 0; i < q.size(); ++i) {
            const int a = static_cast<int>(i % 3);
            m->v[i] = static_cast<float>(info.lo[a] + q[i] * ((double(info.hi[a]) - info.lo[a]) / 65535.0));
        }
        // Each triangle's box, the tree over them, the triangles laid out
        // the way its leaves read them.
        std::vector<float> lo(size_t{info.tris} * 3), hi(size_t{info.tris} * 3);
        for (uint32_t t = 0; t < info.tris; ++t)
            for (int a = 0; a < 3; ++a) {
                const float x = m->v[3 * idx[3 * t] + a], y = m->v[3 * idx[3 * t + 1] + a], z = m->v[3 * idx[3 * t + 2] + a];
                lo[3 * t + a] = std::min({x, y, z});
                hi[3 * t + a] = std::max({x, y, z});
            }
        std::vector<uint32_t> order;
        m->nodes = build_bvh(lo, hi, 4, order);
        if (info.verts > 65536) {
            m->tri32.resize(idx.size());
            for (size_t k = 0; k < order.size(); ++k)
                for (int e = 0; e < 3; ++e) m->tri32[3 * k + e] = idx[3 * order[k] + e];
        } else {
            m->tri16.resize(idx.size());
            for (size_t k = 0; k < order.size(); ++k)
                for (int e = 0; e < 3; ++e) m->tri16[3 * k + e] = static_cast<uint16_t>(idx[3 * order[k] + e]);
        }
        return m;
    }

    const Tile* tile(uint32_t id, std::shared_lock<std::shared_mutex>& shared) const {
        if (id >= tiles.size() || tile_bad[id]) return nullptr;
        if (tile_cache[id]) return tile_cache[id].get();
        shared.unlock();
        const Tile* loaded = nullptr;
        {
            std::unique_lock<std::shared_mutex> exclusive(mu);
            if (!tile_bad[id]) {
                if (tile_cache[id]) {
                    loaded = tile_cache[id].get();
                } else if (auto t = build_tile(id, in)) {
                    loaded = adopt_tile(id, std::move(t));
                } else {
                    tile_bad[id] = 1;
                }
            }
        }
        shared.lock();
        return loaded;
    }
    const Tile* adopt_tile(uint32_t id, std::unique_ptr<Tile> t) const {
        if (tile_cache[id]) return tile_cache[id].get();
        ++stats.tiles_loaded;
        stats.placements_loaded += t->placements.size();
        tile_cache[id] = std::move(t);
        return tile_cache[id].get();
    }
    /// The tile read from `from` and built, touching nothing shared (as `build_mesh`).
    std::unique_ptr<Tile> build_tile(uint32_t id, std::ifstream& from) const {
        auto& in = from;
        const TileInfo& info = tiles[id];
        std::vector<char> bytes(size_t{info.count} * kPlacementBytes);
        in.clear();
        in.seekg(static_cast<std::streamoff>(info.offset));
        in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!in) return nullptr;
        auto t = std::make_unique<Tile>();
        t->ox = info.tx * tile_size;
        t->oy = info.ty * tile_size;
        std::vector<Placement> loaded;
        loaded.reserve(info.count);
        std::vector<float> lo, hi;
        lo.reserve(size_t{info.count} * 3);
        hi.reserve(size_t{info.count} * 3);
        for (uint32_t k = 0; k < info.count; ++k) {
            Placement p;
            const char* at = bytes.data() + size_t{k} * kPlacementBytes;
            std::memcpy(&p.mesh, at, 4);
            std::memcpy(&p.flags, at + 4, 4);
            std::memcpy(p.m, at + 8, sizeof p.m);
            if (p.mesh >= meshes.size()) continue;
            const MeshInfo& mi = meshes[p.mesh];
            double blo[3] = {kInf, kInf, kInf}, bhi[3] = {-kInf, -kInf, -kInf};
            for (int c = 0; c < 8; ++c) {
                const double l[3] = {(c & 1) ? mi.hi[0] : mi.lo[0], (c & 2) ? mi.hi[1] : mi.lo[1], (c & 4) ? mi.hi[2] : mi.lo[2]};
                for (int r = 0; r < 3; ++r) {
                    const double w = double(p.m[4 * r]) * l[0] + double(p.m[4 * r + 1]) * l[1] + double(p.m[4 * r + 2]) * l[2] + p.m[4 * r + 3];
                    blo[r] = std::min(blo[r], w);
                    bhi[r] = std::max(bhi[r], w);
                }
            }
            bool finite = true;
            for (int r = 0; r < 3; ++r) {
                finite = finite && std::isfinite(blo[r]) && std::isfinite(bhi[r]);
                // Out a hair, so float rounding never shaves a surface off.
                p.lo[r] = static_cast<float>(blo[r] - 0.01 - std::abs(blo[r]) * 1e-6);
                p.hi[r] = static_cast<float>(bhi[r] + 0.01 + std::abs(bhi[r]) * 1e-6);
            }
            if (!finite) continue;
            lo.insert(lo.end(), p.lo, p.lo + 3);
            hi.insert(hi.end(), p.hi, p.hi + 3);
            loaded.push_back(p);
        }
        std::vector<uint32_t> order;
        t->nodes = build_bvh(lo, hi, 4, order);
        t->placements.reserve(loaded.size());
        for (const auto i : order) t->placements.push_back(loaded[i]);
        return t;
    }

    // The tiles whose placements can reach [x0, x1] x [y0, y1].
    void tiles_over(double x0, double y0, double x1, double y1, std::vector<uint32_t>& out) const {
        out.clear();
        const auto cx0 = static_cast<int64_t>(std::floor(x0 / tile_size)), cx1 = static_cast<int64_t>(std::floor(x1 / tile_size));
        const auto cy0 = static_cast<int64_t>(std::floor(y0 / tile_size)), cy1 = static_cast<int64_t>(std::floor(y1 / tile_size));
        if ((cx1 - cx0 + 1) * (cy1 - cy0 + 1) > 4096) return;   // no query is that long
        for (int64_t cx = cx0; cx <= cx1; ++cx)
            for (int64_t cy = cy0; cy <= cy1; ++cy) {
                const auto it = cover.find(cell_key(cx, cy));
                if (it == cover.end()) continue;
                for (const auto id : it->second) {
                    const TileInfo& t = tiles[id];
                    const double ox = t.tx * tile_size, oy = t.ty * tile_size;
                    if (x1 < ox + t.lo[0] || x0 > ox + t.hi[0] || y1 < oy + t.lo[1] || y0 > oy + t.hi[1]) continue;
                    if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
                }
            }
    }

    // The surfaces the vertical line through (rx, ry) in the tile's frame
    // crosses of one placement, lowest first, into `scratch.crosses`.
    void cross(const Placement& p, double rx, double ry, std::shared_lock<std::shared_mutex>& shared,
               QueryScratch& scratch) const {
        auto& crosses = scratch.crosses;
        crosses.clear();
        const Frame f(p);
        if (!f.ok) return;
        const Mesh* m = mesh(p.mesh, shared);
        if (!m || m->nodes.empty()) return;
        const double world_o[3] = {rx, ry, 0.0}, up[3] = {0.0, 0.0, 1.0};
        double o[3], d[3];
        f.to_local(world_o, o);
        f.dir_to_local(up, d);
        const Ray ray(o, d);
        double t0 = -kInf, t1 = kInf;
        if (!slab(m->nodes[0].lo, m->nodes[0].hi, ray, t0, t1)) return;
        uint32_t stack[64];
        int top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node& n = m->nodes[stack[--top]];
            double a = t0 - 1.0, b = t1 + 1.0;
            if (!slab(n.lo, n.hi, ray, a, b)) continue;
            if (n.count == 0) {
                if (top + 2 > 64) continue;
                stack[top++] = n.first + 1;
                stack[top++] = n.first;
                continue;
            }
            for (uint32_t k = n.first; k < n.first + n.count; ++k) {
                double t, nl[3];
                if (!ray_triangle(o, d, &m->v[3 * m->index(3 * k)], &m->v[3 * m->index(3 * k + 1)], &m->v[3 * m->index(3 * k + 2)], t, nl))
                    continue;
                double nw[3];
                f.normal_to_world(nl, nw);
                const double len = std::sqrt(nw[0] * nw[0] + nw[1] * nw[1] + nw[2] * nw[2]);
                if (!(len > 0)) continue;
                const bool facing_up = nl[0] * d[0] + nl[1] * d[1] + nl[2] * d[2] > 0;
                crosses.push_back({t, static_cast<float>(nw[2] / len), facing_up});
            }
        }
        std::sort(crosses.begin(), crosses.end(), [](const Cross& a, const Cross& b) { return a.t < b.t; });
        // One surface met on the edge two of its triangles share is one.
        size_t kept = 0;
        for (size_t k = 0; k < crosses.size(); ++k) {
            if (kept > 0 && crosses[k].up == crosses[kept - 1].up && crosses[k].t - crosses[kept - 1].t < kSameSurfaceCm) continue;
            crosses[kept++] = crosses[k];
        }
        crosses.resize(kept);
    }

    // The stretches inside one placement along the vertical line through
    // (rx, ry) in the tile's frame: in by a face looking down, out by one
    // looking up.
    void vertical(const Placement& p, double rx, double ry, bool fill_underneath, std::vector<Solid>& out,
                  std::shared_lock<std::shared_mutex>& shared, QueryScratch& scratch) const {
        cross(p, rx, ry, shared, scratch);
        if (scratch.crosses.empty()) return;
        const size_t first = out.size();
        auto& open_downs = scratch.open_downs;
        open_downs.clear();
        for (const auto& c : scratch.crosses) {
            if (!c.up) {
                open_downs.push_back(c.t);
            } else if (open_downs.empty()) {
                // Out without having come in: an initial open-underneath surface (a rock sunk into terrain) fills
                // down to the placement's own bottom; a later unpaired upward face extends the preceding solid in
                // this placement rather than filling back through open rooms beneath it.
                if (out.size() > first) {
                    out.back().top = c.t;
                    out.back().top_normal_z = c.normal_z;
                } else {
                    out.push_back({std::min<double>(p.lo[2], c.t), c.t, c.normal_z, p.mesh, p.flags});
                }
            } else {
                // Pair with the nearest open downward crossing below (LIFO) so an unpaired underside face on a
                // non-watertight ComplexAsSimple mesh (e.g. SM_SBCitadel_WallPetal_A) cannot swallow higher walkable
                // floors. Balanced nested hulls (D1, D2, U1, U2) still collapse to one merged solid [D1..U2].
                const double start = open_downs.back();
                open_downs.pop_back();
                while (out.size() > first && out.back().bottom >= start && out.back().top <= c.t) out.pop_back();
                out.push_back({start, c.t, c.normal_z, p.mesh, p.flags});
            }
        }
        // In by a face looking down and never out: open above -- a cave room's shell, whose ceiling is
        // the one surface it has on the line. The rock over the ceiling is the mountain's, and another
        // room of the same cave can lie over it inside this placement's bounds (a Dunir bandit stands
        // 12 m over SM_Cave_M_SmallRoom_03's ceiling, in the room of an SM_Cave_M_HexRoom_01 over it):
        // a ceiling kOpenAboveCm thick, with no top of its own, not solid to the top of the bounds.
        // If a paired solid stands within kOpenAboveCm above an unpaired downward crossing, extend that
        // solid's bottom down to it rather than burying its walkable top under a synthetic cap.
        for (auto it = open_downs.rbegin(); it != open_downs.rend(); ++it) {
            const double start = *it;
            double top = std::min(std::max<double>(p.hi[2], start), start + kOpenAboveCm);
            Solid* next = nullptr;
            for (size_t i = first; i < out.size(); ++i)
                if (out[i].bottom >= start && (!next || out[i].bottom < next->bottom)) next = &out[i];
            if (next && top >= next->bottom) {
                next->bottom = start;
            } else {
                if (next) top = std::min(top, next->bottom);
                out.push_back({start, top, 0.0f, p.mesh, p.flags});
            }
        }
        // Filled to -infinity only when explicitly requested (`Filter::fill_underneath`):
        // stacked multi-story floors (SM_Aela_Floor_02 in Halls of Judication, #544/#1297),
        // cave ceilings, sheds, and tents carry bFillCollisionUnderneathForNavmesh and must
        // not erase the playable rooms underneath them in physical ground queries.
        if (fill_underneath && (p.flags & kFillUnderneath) != 0 && (p.flags & kNavRelevant) != 0 && out.size() > first) {
            auto lowest = std::min_element(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(),
                                           [](const Solid& a, const Solid& b) { return a.bottom < b.bottom; });
            lowest->bottom = -kInf;
        }
    }

    // Each placement whose bounds the vertical line at (x, y) passes through.
    template <class Visit>
    void each_on_line(double x, double y, Filter filter, std::shared_lock<std::shared_mutex>& shared,
                      QueryScratch& scratch, Visit visit) const {
        tiles_over(x, y, x, y, scratch.tile_ids);
        for (const auto id : scratch.tile_ids) {
            const auto* t = tile(id, shared);
            if (!t || t->nodes.empty()) continue;
            const double rx = x - t->ox, ry = y - t->oy;
            uint32_t stack[64];
            int top = 0;
            stack[top++] = 0;
            while (top > 0) {
                const Node& n = t->nodes[stack[--top]];
                if (rx < n.lo[0] || rx > n.hi[0] || ry < n.lo[1] || ry > n.hi[1]) continue;
                if (n.count == 0) {
                    if (top + 2 > 64) continue;
                    stack[top++] = n.first + 1;
                    stack[top++] = n.first;
                    continue;
                }
                for (uint32_t k = n.first; k < n.first + n.count; ++k) {
                    const auto& p = t->placements[k];
                    if (!filter.passes(p.flags) || rx < p.lo[0] || rx > p.hi[0] || ry < p.lo[1] || ry > p.hi[1]) continue;
                    visit(p, rx, ry);
                }
            }
        }
    }

    // The nearest hit face of one placement along o + t d, t in [0, best].
    void first_entry(const Placement& p, const double a[3], const double dir[3], bool two_sided, double& best,
                     std::optional<Hit>& hit, std::shared_lock<std::shared_mutex>& shared) const {
        const Frame f(p);
        if (!f.ok) return;
        const Mesh* m = mesh(p.mesh, shared);
        if (!m || m->nodes.empty()) return;
        double o[3], d[3];
        f.to_local(a, o);
        f.dir_to_local(dir, d);
        const Ray ray(o, d);
        double t0 = 0, t1 = best;
        if (!slab(m->nodes[0].lo, m->nodes[0].hi, ray, t0, t1)) return;
        uint32_t stack[64];
        int top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node& n = m->nodes[stack[--top]];
            double s0 = 0, s1 = best;
            if (!slab(n.lo, n.hi, ray, s0, s1)) continue;
            if (n.count == 0) {
                if (top + 2 > 64) continue;
                stack[top++] = n.first + 1;
                stack[top++] = n.first;
                continue;
            }
            for (uint32_t k = n.first; k < n.first + n.count; ++k) {
                double t, nl[3];
                if (!ray_triangle(o, d, &m->v[3 * m->index(3 * k)], &m->v[3 * m->index(3 * k + 1)], &m->v[3 * m->index(3 * k + 2)], t, nl))
                    continue;
                if (t < 0 || t > best) continue;
                if (!two_sided && nl[0] * d[0] + nl[1] * d[1] + nl[2] * d[2] >= 0) continue;   // a back face: leaving
                double nw[3];
                f.normal_to_world(nl, nw);
                const double len = std::sqrt(nw[0] * nw[0] + nw[1] * nw[1] + nw[2] * nw[2]);
                if (!(len > 0)) continue;
                best = t;
                Hit h;
                h.fraction = t;
                h.nx = static_cast<float>(nw[0] / len);
                h.ny = static_cast<float>(nw[1] / len);
                h.nz = static_cast<float>(nw[2] / len);
                h.mesh = p.mesh;
                h.flags = p.flags;
                hit = h;
            }
        }
    }
};

StructureCollision::StructureCollision() = default;
StructureCollision::~StructureCollision() = default;
StructureCollision::StructureCollision(StructureCollision&&) noexcept = default;
StructureCollision& StructureCollision::operator=(StructureCollision&&) noexcept = default;

StructureCollision StructureCollision::load(const std::filesystem::path& file) {
    StructureCollision out;
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (error) return out;
    auto impl = std::make_unique<Impl>();
    impl->in.open(file, std::ios::binary);
    if (!impl->in) return out;
    auto& in = impl->in;
    char magic[8];
    uint32_t version = 0, mesh_count = 0, tile_count = 0;
    uint64_t mesh_table = 0, tile_table = 0, names_at = 0, names_bytes = 0;
    in.read(magic, sizeof magic);
    read(in, version);
    read(in, mesh_count);
    read(in, tile_count);
    read(in, impl->flags);
    read(in, impl->tile_size);
    for (double& v : impl->region) read(in, v);
    read(in, mesh_table);
    read(in, tile_table);
    read(in, names_at);
    read(in, names_bytes);
    if (!in || std::memcmp(magic, kMagic, sizeof magic) != 0 || version != kVersion) {
        out.problem_ = "not a version 1 collision file";
        return out;
    }
    if (!(impl->tile_size >= 100.0 && impl->tile_size <= 1e7) || mesh_count > (1u << 24) || tile_count > (1u << 22) ||
        mesh_table + uint64_t{mesh_count} * kMeshEntryBytes > size || tile_table + uint64_t{tile_count} * kTileEntryBytes > size ||
        names_at + names_bytes > size || mesh_table < kHeaderBytes || tile_table < kHeaderBytes) {
        out.problem_ = "its tables do not hold together";
        return out;
    }
    impl->meshes.resize(mesh_count);
    in.seekg(static_cast<std::streamoff>(mesh_table));
    for (auto& m : impl->meshes) {
        uint32_t reserved = 0;
        read(in, m.offset);
        read(in, m.verts);
        read(in, m.tris);
        for (float& v : m.lo) read(in, v);
        for (float& v : m.hi) read(in, v);
        read(in, m.flags);
        read(in, reserved);
        const uint64_t bytes = uint64_t{m.verts} * 6 + uint64_t{m.tris} * 3 * ((m.flags & 1u) ? 4 : 2);
        if (!in || m.offset + bytes > size || m.offset < kHeaderBytes ||
            ((m.flags & 1u) == 0 && m.verts > 65536)) {
            out.problem_ = "a mesh is cut short";
            return out;
        }
    }
    impl->tiles.resize(tile_count);
    in.seekg(static_cast<std::streamoff>(tile_table));
    for (auto& t : impl->tiles) {
        uint32_t reserved = 0;
        read(in, t.tx);
        read(in, t.ty);
        read(in, t.offset);
        read(in, t.count);
        read(in, reserved);
        for (float& v : t.lo) read(in, v);
        for (float& v : t.hi) read(in, v);
        if (!in || t.offset + uint64_t{t.count} * kPlacementBytes > size || t.offset < kHeaderBytes) {
            out.problem_ = "a tile is cut short";
            return out;
        }
    }
    impl->names.resize(static_cast<size_t>(names_bytes));
    in.seekg(static_cast<std::streamoff>(names_at));
    in.read(impl->names.data(), static_cast<std::streamsize>(names_bytes));
    for (uint64_t at = 0; at + 2 <= names_bytes && impl->name_at.size() < mesh_count;) {
        uint16_t length = 0;
        std::memcpy(&length, impl->names.data() + at, 2);
        impl->name_at.push_back(at);
        at += 2 + length;
    }
    if (!in || impl->name_at.size() != mesh_count) {
        out.problem_ = "its names are cut short";
        return out;
    }
    // Each tile under every 256 m cell its placements reach into.
    for (uint32_t id = 0; id < tile_count; ++id) {
        const auto& t = impl->tiles[id];
        const double ox = t.tx * impl->tile_size, oy = t.ty * impl->tile_size;
        if (!(t.lo[0] <= t.hi[0]) || !(t.lo[1] <= t.hi[1])) continue;
        const auto cx0 = static_cast<int64_t>(std::floor((ox + t.lo[0]) / impl->tile_size));
        const auto cx1 = static_cast<int64_t>(std::floor((ox + t.hi[0]) / impl->tile_size));
        const auto cy0 = static_cast<int64_t>(std::floor((oy + t.lo[1]) / impl->tile_size));
        const auto cy1 = static_cast<int64_t>(std::floor((oy + t.hi[1]) / impl->tile_size));
        if ((cx1 - cx0 + 1) * (cy1 - cy0 + 1) > 1 << 16) continue;
        for (int64_t cx = cx0; cx <= cx1; ++cx)
            for (int64_t cy = cy0; cy <= cy1; ++cy) impl->cover[cell_key(cx, cy)].push_back(id);
    }
    impl->mesh_cache.resize(mesh_count);
    impl->tile_cache.resize(tile_count);
    impl->mesh_bad.assign(mesh_count, 0);
    impl->tile_bad.assign(tile_count, 0);
    impl->file = file;
    out.impl_ = std::move(impl);
    return out;
}

bool StructureCollision::empty() const { return !impl_ || impl_->tiles.empty(); }
size_t StructureCollision::mesh_count() const { return impl_ ? impl_->meshes.size() : 0; }
size_t StructureCollision::tile_count() const { return impl_ ? impl_->tiles.size() : 0; }
double StructureCollision::tile_size() const { return impl_ ? impl_->tile_size : 0.0; }

bool StructureCollision::region(double box[4]) const {
    if (!impl_ || (impl_->flags & 1u) == 0) return false;
    if (box) std::copy(impl_->region, impl_->region + 4, box);
    return true;
}

std::string StructureCollision::mesh_name(uint32_t mesh) const {
    if (!impl_ || mesh >= impl_->name_at.size()) return {};
    const uint64_t at = impl_->name_at[mesh];
    uint16_t length = 0;
    std::memcpy(&length, impl_->names.data() + at, 2);
    if (at + 2 + length > impl_->names.size()) return {};
    return impl_->names.substr(static_cast<size_t>(at + 2), length);
}

std::vector<StructureCollision::Solid> StructureCollision::column(double x, double y) const {
    return column(x, y, Filter{});
}

std::vector<StructureCollision::Solid> StructureCollision::column(double x, double y, Filter filter) const {
    std::vector<Solid> out;
    if (empty() || !std::isfinite(x) || !std::isfinite(y)) return out;
    const Impl& d = *impl_;
    auto& scratch = Impl::thread_scratch();
    std::shared_lock<std::shared_mutex> lock(d.mu);
    d.each_on_line(x, y, filter, lock, scratch, [&](const Impl::Placement& p, double rx, double ry) {
        d.vertical(p, rx, ry, filter.fill_underneath, out, lock, scratch);
    });
    std::sort(out.begin(), out.end(), [](const Solid& a, const Solid& b) { return a.bottom < b.bottom; });
    return out;
}

std::vector<StructureCollision::Crossing> StructureCollision::crossings(double x, double y) const {
    return crossings(x, y, Filter{});
}

std::vector<StructureCollision::Crossing> StructureCollision::crossings(double x, double y, Filter filter) const {
    std::vector<Crossing> out;
    if (empty() || !std::isfinite(x) || !std::isfinite(y)) return out;
    const Impl& d = *impl_;
    auto& scratch = Impl::thread_scratch();
    std::shared_lock<std::shared_mutex> lock(d.mu);
    d.each_on_line(x, y, filter, lock, scratch, [&](const Impl::Placement& p, double rx, double ry) {
        d.cross(p, rx, ry, lock, scratch);
        for (const auto& c : scratch.crosses) out.push_back({c.t, c.normal_z, c.up, p.lo[2], p.hi[2], p.mesh, p.flags});
    });
    return out;
}

bool StructureCollision::touches(const double lo[3], const double hi[3], Filter filter) const {
    if (empty()) return false;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(lo[i]) || !std::isfinite(hi[i])) return true;   // the segments decide
    const Impl& d = *impl_;
    auto& scratch = Impl::thread_scratch();
    std::shared_lock<std::shared_mutex> lock(d.mu);
    d.tiles_over(lo[0], lo[1], hi[0], hi[1], scratch.tile_ids);
    for (const auto id : scratch.tile_ids) {
        const auto* t = d.tile(id, lock);
        if (!t || t->nodes.empty()) continue;
        // The tile's frame, as `segment` reads it: x and y from its corner, z as is.
        const double bl[3] = {lo[0] - t->ox, lo[1] - t->oy, lo[2]}, bh[3] = {hi[0] - t->ox, hi[1] - t->oy, hi[2]};
        const auto overlaps = [&](const float l[3], const float h[3]) {
            for (int i = 0; i < 3; ++i)
                if (bh[i] < l[i] || bl[i] > h[i]) return false;
            return true;
        };
        uint32_t stack[64];
        int top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node& n = t->nodes[stack[--top]];
            if (!overlaps(n.lo, n.hi)) continue;
            if (n.count == 0) {
                if (top + 2 > 64) return true;   // deeper than `segment` walks: let the segments decide
                stack[top++] = n.first + 1;
                stack[top++] = n.first;
                continue;
            }
            for (uint32_t k = n.first; k < n.first + n.count; ++k) {
                const auto& p = t->placements[k];
                if (filter.passes(p.flags) && overlaps(p.lo, p.hi)) return true;
            }
        }
    }
    return false;
}

std::optional<StructureCollision::Hit> StructureCollision::segment(const double a[3], const double b[3]) const {
    return segment(a, b, Filter{});
}

std::optional<StructureCollision::Hit> StructureCollision::segment(const double a[3], const double b[3], Filter filter) const {
    std::optional<Hit> hit;
    if (empty()) return hit;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(a[i]) || !std::isfinite(b[i])) return hit;
    const Impl& d = *impl_;
    auto& scratch = Impl::thread_scratch();
    std::shared_lock<std::shared_mutex> lock(d.mu);
    d.tiles_over(std::min(a[0], b[0]), std::min(a[1], b[1]), std::max(a[0], b[0]), std::max(a[1], b[1]), scratch.tile_ids);
    const double dir[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    double best = 1.0;
    for (const auto id : scratch.tile_ids) {
        const auto* t = d.tile(id, lock);
        if (!t || t->nodes.empty()) continue;
        const double ra[3] = {a[0] - t->ox, a[1] - t->oy, a[2]};
        const Ray ray(ra, dir);
        uint32_t stack[64];
        int top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node& n = t->nodes[stack[--top]];
            double s0 = 0, s1 = best;
            if (!slab(n.lo, n.hi, ray, s0, s1)) continue;
            if (n.count == 0) {
                if (top + 2 > 64) continue;
                stack[top++] = n.first + 1;
                stack[top++] = n.first;
                continue;
            }
            for (uint32_t k = n.first; k < n.first + n.count; ++k) {
                const auto& p = t->placements[k];
                if (!filter.passes(p.flags)) continue;
                double p0 = 0, p1 = best;
                if (!slab(p.lo, p.hi, ray, p0, p1)) continue;
                d.first_entry(p, ra, dir, filter.two_sided, best, hit, lock);
            }
        }
    }
    if (hit) {
        hit->x = a[0] + dir[0] * hit->fraction;
        hit->y = a[1] + dir[1] * hit->fraction;
        hit->z = a[2] + dir[2] * hit->fraction;
    }
    return hit;
}

bool StructureCollision::inside(double x, double y, double z) const {
    return inside(x, y, z, Filter{});
}

bool StructureCollision::inside(double x, double y, double z, Filter filter) const {
    for (const auto& s : column(x, y, filter))
        if (s.bottom <= z && z <= s.top) return true;
    return false;
}

StructureCollision::Prefetched StructureCollision::prefetch(double x0, double y0, double x1, double y1) const {
    Prefetched out;
    if (empty() || !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) return out;
    const Impl& d = *impl_;
    std::vector<uint32_t> ids, missing;
    {
        std::shared_lock<std::shared_mutex> lock(d.mu);
        d.tiles_over(std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1), ids);
        for (const auto id : ids)
            if (id < d.tiles.size() && !d.tile_cache[id] && !d.tile_bad[id]) missing.push_back(id);
    }
    std::ifstream own(d.file, std::ios::binary);
    if (!own) return out;
    // The tiles, built here and taken in together.
    std::vector<std::pair<uint32_t, std::unique_ptr<Impl::Tile>>> tiles;
    for (const auto id : missing) tiles.emplace_back(id, d.build_tile(id, own));
    std::vector<uint32_t> mesh_ids;
    {
        std::unique_lock<std::shared_mutex> lock(d.mu);
        for (auto& [id, tile] : tiles) {
            if (!tile) {
                d.tile_bad[id] = 1;
                continue;
            }
            if (!d.tile_cache[id]) ++out.tiles;
            d.adopt_tile(id, std::move(tile));
        }
        std::vector<char> seen(d.meshes.size(), 0);
        for (const auto id : ids) {
            const auto* tile = id < d.tile_cache.size() ? d.tile_cache[id].get() : nullptr;
            if (!tile) continue;
            for (const auto& p : tile->placements)
                if (p.mesh < d.meshes.size() && !seen[p.mesh] && !d.mesh_cache[p.mesh] && !d.mesh_bad[p.mesh]) {
                    seen[p.mesh] = 1;
                    mesh_ids.push_back(p.mesh);
                }
        }
    }
    // The meshes, a few at a time, so no take-in holds the lock long.
    constexpr size_t kBatch = 16;
    for (size_t at = 0; at < mesh_ids.size(); at += kBatch) {
        std::vector<std::pair<uint32_t, std::unique_ptr<Impl::Mesh>>> built;
        for (size_t k = at; k < std::min(mesh_ids.size(), at + kBatch); ++k)
            built.emplace_back(mesh_ids[k], d.build_mesh(mesh_ids[k], own));
        std::unique_lock<std::shared_mutex> lock(d.mu);
        for (auto& [id, mesh] : built) {
            if (!mesh) {
                d.mesh_bad[id] = 1;
                continue;
            }
            if (!d.mesh_cache[id]) ++out.meshes;
            d.adopt_mesh(id, std::move(mesh));
        }
    }
    return out;
}

StructureCollision::Stats StructureCollision::stats() const {
    if (!impl_) return {};
    std::shared_lock<std::shared_mutex> lock(impl_->mu);
    return impl_->stats;
}

}  // namespace aoc::world
