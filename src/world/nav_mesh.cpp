#include "world/nav_mesh.h"

#include <DetourAlloc.h>
#include <DetourCommon.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>

namespace aoc::world {

// Detour works with y up; the game with z up. A point goes over as (x, z, y)
// and comes back the same way.
namespace {
void to_detour(const NavMesh::Point& p, float out[3]) {
    out[0] = static_cast<float>(p.x);
    out[1] = static_cast<float>(p.z);
    out[2] = static_cast<float>(p.y);
}
NavMesh::Point from_detour(const float p[3]) { return {p[0], p[2], p[1]}; }

// How far from a point its floor is looked for: 3 m sideways, 4 m up or down
// (a capsule's middle is about 1 m over its floor; a step down off a ledge).
constexpr float kExtents[3] = {300.f, 400.f, 300.f};
constexpr int kMaxPolys = 4096;

// One agent's header in a navmesh file (tools/navbuild, world/nav_build.cpp).
struct AgentHeader {
    char name[16] = {};
    float radius = 0, height = 0, climb = 0;
    dtNavMeshParams params{};
    uint32_t count = 0;
};

template <class T>
bool get(std::istream& in, T& value) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&value), sizeof(T)));
}

bool get_agent(std::istream& in, AgentHeader& h) {
    return get(in, h.name) && get(in, h.radius) && get(in, h.height) && get(in, h.climb) && get(in, h.params.orig) &&
           get(in, h.params.tileWidth) && get(in, h.params.tileHeight) && get(in, h.params.maxTiles) &&
           get(in, h.params.maxPolys) && get(in, h.count);
}

struct TileSections {
    dtMeshHeader header{};
    size_t verts = 0, polys = 0, links = 0, details = 0, detail_verts = 0, tris = 0, off_mesh = 0;
};

// dtCreateNavMeshData's aligned array layout, checked before interpreting
// either native tiles or old 12-byte-link tiles. Counts never size an
// allocation or participate in signed arithmetic before the buffer fits.
bool tile_sections(const unsigned char* data, size_t size, size_t link_width, TileSections& out) {
    if (!data || size < sizeof(dtMeshHeader) || size > static_cast<size_t>(std::numeric_limits<int>::max())) return false;
    std::memcpy(&out.header, data, sizeof out.header);
    const auto& h = out.header;
    if (h.magic != DT_NAVMESH_MAGIC || h.version != DT_NAVMESH_VERSION || h.polyCount <= 0 || h.vertCount <= 0 ||
        h.maxLinkCount <= 0 || h.detailMeshCount < 0 || h.detailVertCount < 0 || h.detailTriCount < 0 ||
        h.bvNodeCount < 0 || h.offMeshConCount < 0 || h.offMeshBase < 0 || h.offMeshBase > h.polyCount ||
        h.detailMeshCount != h.offMeshBase || h.offMeshConCount != h.polyCount - h.offMeshBase) return false;
    size_t offset = (sizeof(dtMeshHeader) + 3u) & ~size_t{3};
    const auto take = [&](size_t count, size_t width, size_t& start) {
        if (offset > size || count > (size - offset) / width) return false;
        const size_t bytes = count * width;
        const size_t padded = (bytes + 3u) & ~size_t{3};
        if (padded > size - offset) return false;
        start = offset;
        offset += padded;
        return true;
    };
    size_t ignored = 0;
    return take(static_cast<size_t>(h.vertCount), sizeof(float) * 3, out.verts) &&
           take(static_cast<size_t>(h.polyCount), sizeof(dtPoly), out.polys) &&
           take(static_cast<size_t>(h.maxLinkCount), link_width, out.links) &&
           take(static_cast<size_t>(h.detailMeshCount), sizeof(dtPolyDetail), out.details) &&
           take(static_cast<size_t>(h.detailVertCount), sizeof(float) * 3, out.detail_verts) &&
           take(static_cast<size_t>(h.detailTriCount), 4, out.tris) &&
           take(static_cast<size_t>(h.bvNodeCount), sizeof(dtBVNode), ignored) &&
           take(static_cast<size_t>(h.offMeshConCount), sizeof(dtOffMeshConnection), out.off_mesh) && offset == size;
}

// The file's magic, version and agent count; why not, when it is not a navmesh file this reads.
std::string get_start(std::istream& in, uint32_t& version, uint32_t& agents) {
    char magic[8] = {};
    if (!get(in, magic) || std::memcmp(magic, NavMesh::kMagic, 8) != 0) return "not a navmesh file (no AOCNAV01 at its start)";
    if (!get(in, version) || (version != 1 && version != NavMesh::kVersion) || !get(in, agents) || agents == 0 || agents > 2)
        return "version " + std::to_string(version) + " or " + std::to_string(agents) + " agents, not read";
    return {};
}

// A version 1 tile was made by a Detour with 32-bit references: its links
// take 12 bytes where this Detour's take 16. addTile fills the links in
// itself, so their space is only made bigger; what lies around it is copied.
unsigned char* widen_v1_tile(const unsigned char* data, uint32_t& size) {
    TileSections sections;
    if (!tile_sections(data, size, 12, sections)) return nullptr;
    const size_t links = static_cast<size_t>(sections.header.maxLinkCount);
    if (links > (static_cast<size_t>(std::numeric_limits<int>::max()) - size) / (sizeof(dtLink) - 12)) return nullptr;
    const size_t head = sections.links;
    const size_t old_links = 12 * links, new_links = sizeof(dtLink) * links;
    const size_t rest = size - head - old_links;
    auto* out = static_cast<unsigned char*>(dtAlloc(static_cast<int>(head + new_links + rest), DT_ALLOC_PERM));
    if (!out) return nullptr;
    std::memcpy(out, data, head);
    std::memset(out + head, 0, new_links);
    std::memcpy(out + head + new_links, data + head + old_links, rest);
    size = static_cast<uint32_t>(head + new_links + rest);
    return out;
}

// The next tile of the file in Detour's own memory (a version 1 tile widened); nothing when it is cut short.
unsigned char* get_tile(std::istream& in, uint32_t version, uint32_t& size, std::streamoff file_end) {
    if (!get(in, size) || size < sizeof(dtMeshHeader) || size > (1u << 30)) return nullptr;
    const std::streamoff payload = in.tellg();
    if (payload < 0) return nullptr;
    // SandalCore a321daa5, server/worldd/nav/nav_file.cpp:296-305 checks remaining bytes before allocating.
    // Our format has inline tile sizes: a truncated file must not allocate a claimed 1 GB payload first.
    if (file_end < payload || static_cast<uint64_t>(size) > static_cast<uint64_t>(file_end - payload)) return nullptr;
    auto* data = static_cast<unsigned char*>(dtAlloc(static_cast<int>(size), DT_ALLOC_PERM));
    if (!data) return nullptr;
    if (!in.read(reinterpret_cast<char*>(data), size)) {
        dtFree(data);
        return nullptr;
    }
    if (version == 1) {
        auto* wide = widen_v1_tile(data, size);
        dtFree(data);
        data = wide;
    }
    if (!repair_nav_detail_boundaries(data, size)) {
        dtFree(data);
        return nullptr;
    }
    return data;
}

uint32_t next_pow2(uint64_t v) {
    uint32_t p = 1;
    while (p < v && p < (1u << 30)) p <<= 1;
    return p;
}

// One tile of a navmesh file, in Detour's own memory: the caller hands it to a navmesh or frees it.
struct FileTile {
    size_t agent = 0;
    int tx = 0, ty = 0;
    unsigned char* data = nullptr;
    uint32_t size = 0;
};

void free_tiles(std::vector<FileTile>& tiles) {
    for (auto& t : tiles) dtFree(t.data);
    tiles.clear();
}

// Every tile of a navmesh file built on the grid `orig` / `tile_width` (a set's); why not, when it is not.
std::string read_file_tiles(const std::filesystem::path& file, const float orig[3], const float tile_width[2],
                            size_t agents_held, std::vector<FileTile>& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return "not there";
    in.seekg(0, std::ios::end);
    const std::streamoff file_end = in.tellg();
    in.seekg(0);
    if (file_end < 0 || !in) return "file size is unavailable";
    uint32_t version = 0, agents = 0;
    if (auto why = get_start(in, version, agents); !why.empty()) return why;
    for (uint32_t a = 0; a < agents && a < agents_held; ++a) {
        AgentHeader h;
        if (!get_agent(in, h)) return "agent " + std::to_string(a) + "'s header is cut short";
        if (std::abs(h.params.orig[0] - orig[0]) > 0.5f || std::abs(h.params.orig[2] - orig[2]) > 0.5f ||
            h.params.tileWidth != tile_width[a])
            return "built on another grid than the set's";
        for (uint32_t t = 0; t < h.count; ++t) {
            FileTile tile;
            tile.agent = a;
            tile.data = get_tile(in, version, tile.size, file_end);
            if (!tile.data) return "tile " + std::to_string(t) + " is cut short";
            dtMeshHeader mh;
            std::memcpy(&mh, tile.data, sizeof mh);
            tile.tx = mh.x;
            tile.ty = mh.y;
            out.push_back(tile);
        }
    }
    return {};
}

}  // namespace

bool repair_nav_detail_boundaries(unsigned char* data, size_t size) {
    TileSections sections;
    if (!tile_sections(data, size, sizeof(dtLink), sections) ||
        reinterpret_cast<uintptr_t>(data) % alignof(float) ||
        reinterpret_cast<uintptr_t>(data) % alignof(dtPoly) ||
        reinterpret_cast<uintptr_t>(data) % alignof(dtPolyDetail) ||
        reinterpret_cast<uintptr_t>(data) % alignof(dtOffMeshConnection)) return false;
    const auto& h = sections.header;
    const auto* verts = reinterpret_cast<const float*>(data + sections.verts);
    const auto* polys = reinterpret_cast<const dtPoly*>(data + sections.polys);
    const auto* details = reinterpret_cast<const dtPolyDetail*>(data + sections.details);
    const auto* detail_verts = reinterpret_cast<const float*>(data + sections.detail_verts);
    const auto* tris = data + sections.tris;
    const auto* connections = reinterpret_cast<const dtOffMeshConnection*>(data + sections.off_mesh);
    for (int i = 0; i < h.offMeshConCount; ++i) {
        const auto& connection = connections[i];
        // baseOffMeshLinks indexes this polygon before any query filter.
        if (connection.poly < h.offMeshBase || connection.poly >= h.polyCount ||
            polys[connection.poly].getType() != DT_POLYTYPE_OFFMESH_CONNECTION ||
            !std::isfinite(connection.rad) || connection.rad < 0) return false;
        for (const float coordinate : connection.pos)
            if (!std::isfinite(coordinate)) return false;
    }
    for (size_t i = 0; i < static_cast<size_t>(h.vertCount) * 3; ++i)
        if (!std::isfinite(verts[i])) return false;
    for (size_t i = 0; i < static_cast<size_t>(h.detailVertCount) * 3; ++i)
        if (!std::isfinite(detail_verts[i])) return false;

    // SandalCore 18841d6, nav/tile_repair.cpp: compare in double precision.
    // Recast's 0.001 cm float test loses edges at large world coordinates;
    // 0.1 cm is its tolerance (float spacing is 0.03125 cm at 300,000 cm
    // and 0.0625 cm at 1,000,000 cm), without moving any vertex.
    constexpr double kBoundaryToleranceCm = 0.1;
    constexpr double kToleranceSquared = kBoundaryToleranceCm * kBoundaryToleranceCm;
    std::vector<std::pair<size_t, unsigned char>> changes;
    std::vector<const float*> points;
    std::vector<unsigned char> on_edge;
    for (int pi = 0; pi < h.polyCount; ++pi) {
        const auto& poly = polys[pi];
        const bool ground = pi < h.offMeshBase;
        if (poly.getType() != (ground ? DT_POLYTYPE_GROUND : DT_POLYTYPE_OFFMESH_CONNECTION) ||
            poly.vertCount < (ground ? 3 : 2) || poly.vertCount > (ground ? DT_VERTS_PER_POLYGON : 2)) return false;
        for (int v = 0; v < poly.vertCount; ++v) {
            if (poly.verts[v] >= h.vertCount) return false;
            const unsigned nei = poly.neis[v];
            if (!(nei & DT_EXT_LINK) && nei > static_cast<unsigned>(h.polyCount)) return false;
        }
        if (!ground) continue;
        const auto& detail = details[pi];
        if (!detail.triCount || detail.triBase > static_cast<unsigned>(h.detailTriCount) ||
            detail.triCount > static_cast<unsigned>(h.detailTriCount) - detail.triBase ||
            detail.vertBase > static_cast<unsigned>(h.detailVertCount) ||
            detail.vertCount > static_cast<unsigned>(h.detailVertCount) - detail.vertBase) return false;
        points.clear();
        for (int v = 0; v < poly.vertCount; ++v) points.push_back(verts + poly.verts[v] * 3);
        for (unsigned v = 0; v < detail.vertCount; ++v) points.push_back(detail_verts + (detail.vertBase + v) * 3);
        on_edge.assign(points.size(), 0);
        for (int e = 0; e < poly.vertCount; ++e) {
            const auto* a = points[e];
            const auto* b = points[(e + 1) % poly.vertCount];
            const double dx = static_cast<double>(b[0]) - a[0], dz = static_cast<double>(b[2]) - a[2];
            const double length = dx * dx + dz * dz;
            for (size_t v = 0; v < points.size(); ++v) {
                const double px = static_cast<double>(points[v][0]) - a[0], pz = static_cast<double>(points[v][2]) - a[2];
                const double along = length > 0 ? std::clamp((px * dx + pz * dz) / length, 0.0, 1.0) : 0;
                const double ex = px - along * dx, ez = pz - along * dz;
                if (ex * ex + ez * ez <= kToleranceSquared) on_edge[v] |= static_cast<unsigned char>(1u << e);
            }
        }
        bool boundary = false;
        for (unsigned t = 0; t < detail.triCount; ++t) {
            const size_t at = (static_cast<size_t>(detail.triBase) + t) * 4;
            const auto* tri = tris + at;
            if (tri[0] >= points.size() || tri[1] >= points.size() || tri[2] >= points.size()) return false;
            unsigned char flags = tri[3];
            for (int e = 0; e < 3; ++e) {
                const auto bit = static_cast<unsigned char>(DT_DETAIL_EDGE_BOUNDARY << (e * 2));
                if (on_edge[tri[e]] & on_edge[tri[(e + 1) % 3]]) flags |= bit;
                if (flags & bit) boundary = true;
            }
            if (flags != tri[3]) changes.emplace_back(sections.tris + at + 3, flags);
        }
        // No boundary still means Detour would dereference a null endpoint.
        // Reject this tile rather than passing unsafe geometry to its queries.
        if (!boundary) return false;
    }
    for (const auto& [offset, flags] : changes) data[offset] = flags;
    return true;
}

// The large exported file stays unchanged. Chunks share this small offset index, built once on the reader
// thread without reading tile payloads. After ready is published, the game thread can price a chunk without IO
// or waiting for the index builder's call_once.
struct NavMesh::RegionIndex {
    struct Tile {
        size_t agent = 0;
        int tx = 0, ty = 0;
        std::streamoff offset = 0;   // the tile's size word, for get_tile
        uint32_t bytes = 0;         // Detour bytes after widening a version 1 tile
    };
    std::filesystem::path file;
    std::once_flag once;
    std::atomic<bool> ready{false};
    uint64_t retry_batch = 0;   // game-thread only; the reader never accesses retry state
    uint32_t version = 0;
    std::vector<AgentHeader> agents;
    std::vector<Tile> tiles;
    std::vector<size_t> spatial[2];   // tile indexes sorted by x then y; layers at the same place stay in file order
    std::string why;
};

namespace {
std::string build_region_index(NavMesh::RegionIndex& index) {
    std::ifstream in(index.file, std::ios::binary | std::ios::ate);
    if (!in) return "not there";
    const std::streamoff end = in.tellg();
    if (end < 0) return "file size is unavailable";
    in.seekg(0);
    uint32_t agents = 0;
    if (auto why = get_start(in, index.version, agents); !why.empty()) return why;
    for (uint32_t a = 0; a < agents; ++a) {
        AgentHeader h;
        if (!get_agent(in, h)) return "agent " + std::to_string(a) + "'s header is cut short";
        if (!std::isfinite(h.params.orig[0]) || !std::isfinite(h.params.orig[2]) ||
            !std::isfinite(h.params.tileWidth) || !std::isfinite(h.params.tileHeight) ||
            h.params.tileWidth <= 0 || h.params.tileHeight <= 0)
            return "agent " + std::to_string(a) + "'s grid is invalid";
        index.agents.push_back(h);
        const std::streamoff remaining = end - static_cast<std::streamoff>(in.tellg());
        if (remaining < 0 || h.count > static_cast<uint64_t>(remaining) / (sizeof(uint32_t) + sizeof(dtMeshHeader)))
            return "agent " + std::to_string(a) + "'s tile list is cut short";
        for (uint32_t t = 0; t < h.count; ++t) {
            NavMesh::RegionIndex::Tile tile;
            tile.agent = a;
            tile.offset = in.tellg();
            uint32_t size = 0;
            if (!get(in, size) || size < sizeof(dtMeshHeader) || size > (1u << 30) ||
                static_cast<std::streamoff>(size) > end - static_cast<std::streamoff>(in.tellg()))
                return "tile " + std::to_string(t) + " is cut short";
            dtMeshHeader mh;
            if (!get(in, mh)) return "tile " + std::to_string(t) + "'s header is cut short";
            if (mh.magic != DT_NAVMESH_MAGIC || mh.version != DT_NAVMESH_VERSION || mh.vertCount < 0 ||
                mh.polyCount < 0 || mh.maxLinkCount < 0)
                return "tile " + std::to_string(t) + "'s header is invalid";
            // The old link table is 12 bytes per link. These bounds are the same layout widen_v1_tile copies,
            // checked in wide arithmetic before the index promises a widened byte cost.
            const uint64_t head = sizeof(dtMeshHeader) + uint64_t{12} * static_cast<uint32_t>(mh.vertCount) +
                                  uint64_t{sizeof(dtPoly)} * static_cast<uint32_t>(mh.polyCount);
            const uint64_t links = static_cast<uint32_t>(mh.maxLinkCount);
            const uint64_t stored_links = (index.version == 1 ? 12 : sizeof(dtLink)) * links;
            if (head + stored_links > size) return "tile " + std::to_string(t) + "'s link table is cut short";
            const uint64_t widened = uint64_t{size} + (index.version == 1 ? (sizeof(dtLink) - 12) * links : 0);
            if (widened > static_cast<uint64_t>(std::numeric_limits<int>::max()))
                return "tile " + std::to_string(t) + " is too large";
            tile.tx = mh.x;
            tile.ty = mh.y;
            tile.bytes = static_cast<uint32_t>(widened);
            index.tiles.push_back(tile);
            in.seekg(tile.offset + static_cast<std::streamoff>(sizeof(uint32_t)) + size);
            if (!in) return "tile " + std::to_string(t) + " is cut short";
        }
    }
    for (size_t i = 0; i < index.tiles.size(); ++i) index.spatial[index.tiles[i].agent].push_back(i);
    for (auto& spatial : index.spatial)
        std::sort(spatial.begin(), spatial.end(), [&index](size_t a, size_t b) {
            const auto& left = index.tiles[a];
            const auto& right = index.tiles[b];
            return std::tuple{left.tx, left.ty, a} < std::tuple{right.tx, right.ty, b};
        });
    return {};
}

bool indexed_grid_matches(const NavMesh::RegionFile& file, const NavMesh::RegionIndex& index) {
    if (!index.why.empty() || !std::isfinite(file.orig[0]) || !std::isfinite(file.orig[2]) ||
        !std::isfinite(file.rect[0]) || !std::isfinite(file.rect[1]) ||
        !std::isfinite(file.rect[2]) || !std::isfinite(file.rect[3]) ||
        file.rect[0] >= file.rect[2] || file.rect[1] >= file.rect[3]) return false;
    for (size_t a = 0; a < index.agents.size() && a < file.agents; ++a) {
        const auto& params = index.agents[a].params;
        if (std::abs(params.orig[0] - file.orig[0]) > 0.5f || std::abs(params.orig[2] - file.orig[2]) > 0.5f ||
            params.tileWidth != file.tile_width[a] || params.tileHeight != file.tile_width[a]) return false;
    }
    return true;
}

bool indexed_tile_matches(const NavMesh::RegionFile& file, const NavMesh::RegionIndex::Tile& tile) {
    if (tile.agent >= file.agents || tile.agent >= 2) return false;
    const double x = file.orig[0] + static_cast<double>(tile.tx) * file.tile_width[tile.agent];
    const double y = file.orig[2] + static_cast<double>(tile.ty) * file.tile_width[tile.agent];
    return x >= file.rect[0] && x < file.rect[2] && y >= file.rect[1] && y < file.rect[3];
}

template <class Visit>
void visit_indexed_tiles(const NavMesh::RegionFile& file, const NavMesh::RegionIndex& index, Visit visit) {
    for (size_t a = 0; a < file.agents && a < index.agents.size() && a < 2; ++a) {
        const auto& spatial = index.spatial[a];
        const auto low_x = [&](size_t i) {
            return file.orig[0] + static_cast<double>(index.tiles[i].tx) * file.tile_width[a];
        };
        const auto low_y = [&](size_t i) {
            return file.orig[2] + static_cast<double>(index.tiles[i].ty) * file.tile_width[a];
        };
        auto column = std::lower_bound(spatial.begin(), spatial.end(), file.rect[0],
                                       [&](size_t i, double x) { return low_x(i) < x; });
        while (column != spatial.end() && low_x(*column) < file.rect[2]) {
            const int tx = index.tiles[*column].tx;
            const auto next = std::upper_bound(column, spatial.end(), tx,
                                               [&](int x, size_t i) { return x < index.tiles[i].tx; });
            auto row = std::lower_bound(column, next, file.rect[1],
                                        [&](size_t i, double y) { return low_y(i) < y; });
            for (; row != next && low_y(*row) < file.rect[3]; ++row) {
                const auto& tile = index.tiles[*row];
                if (indexed_tile_matches(file, tile)) visit(tile);
            }
            column = next;
        }
    }
}

std::string read_indexed_tiles(const NavMesh::RegionFile& file, std::vector<FileTile>& out) {
    auto& index = *file.index;
    std::call_once(index.once, [&index] {
        index.why = build_region_index(index);
        index.ready.store(true, std::memory_order_release);
    });
    if (!index.why.empty()) return index.why;
    if (!indexed_grid_matches(file, index)) return "built on another grid than the chunk's";
    std::vector<const NavMesh::RegionIndex::Tile*> selected;
    visit_indexed_tiles(file, index, [&selected](const auto& tile) { selected.push_back(&tile); });
    if (selected.empty()) return {};
    std::sort(selected.begin(), selected.end(), [](const auto* a, const auto* b) { return a->offset < b->offset; });
    std::ifstream in(index.file, std::ios::binary);
    if (!in) return "not there";
    for (const auto* chosen : selected) {
        const auto& entry = *chosen;
        in.seekg(entry.offset);
        FileTile tile;
        tile.agent = entry.agent;
        tile.tx = entry.tx;
        tile.ty = entry.ty;
        tile.data = get_tile(in, index.version, tile.size,
                             entry.offset + static_cast<std::streamoff>(sizeof(uint32_t)) + entry.bytes);
        if (!tile.data) return "indexed tile at " + std::to_string(entry.offset) + " is cut short";
        dtMeshHeader mh;
        std::memcpy(&mh, tile.data, sizeof mh);
        if (tile.size != entry.bytes || mh.x != entry.tx || mh.y != entry.ty ||
            mh.magic != DT_NAVMESH_MAGIC || mh.version != DT_NAVMESH_VERSION) {
            dtFree(tile.data);
            return "indexed tile changed";
        }
        out.push_back(tile);
    }
    return {};
}

std::string read_streamed_tiles(const NavMesh::RegionFile& file, std::vector<FileTile>& out,
                                std::shared_ptr<NavMesh::RegionIndex>& failed) {
    if (auto why = read_indexed_tiles(file, out); !why.empty()) { failed = file.index; return why; }
    std::map<std::tuple<size_t, int, int>, size_t> places;
    for (size_t i = 0; i < out.size(); ++i) places[{out[i].agent, out[i].tx, out[i].ty}] = i;
    for (const auto& overlay : file.overlays) {
        NavMesh::RegionFile part = file;
        part.index = overlay;
        std::vector<FileTile> tiles;
        if (auto why = read_indexed_tiles(part, tiles); !why.empty()) {
            failed = overlay;
            free_tiles(tiles);
            free_tiles(out);
            return "overlay: " + why;
        }
        // The snapshot follows map-key and file order, just as lay_overlays does offline. A later tile wins.
        for (auto& tile : tiles) {
            const auto place = std::make_tuple(tile.agent, tile.tx, tile.ty);
            if (const auto before = places.find(place); before != places.end()) {
                dtFree(out[before->second].data);
                out[before->second] = tile;
            } else {
                places[place] = out.size();
                out.push_back(tile);
            }
            tile.data = nullptr;
        }
        free_tiles(tiles);
    }
    return {};
}
}  // namespace

std::shared_ptr<NavMesh::RegionIndex> NavMesh::index_region(const std::filesystem::path& file) {
    auto index = std::make_shared<RegionIndex>();
    index->file = file;
    return index;
}

bool NavMesh::indexed_region_cost(const RegionFile& file, size_t& bytes, size_t tiles[2]) {
    if (!file.index) return false;
    std::map<std::tuple<size_t, int, int>, uint32_t> places;
    const auto include = [&](const std::shared_ptr<RegionIndex>& index) {
        if (!index || !index->ready.load(std::memory_order_acquire) || !indexed_grid_matches(file, *index)) return false;
        visit_indexed_tiles(file, *index, [&places](const auto& tile) {
            places[{tile.agent, tile.tx, tile.ty}] = tile.bytes;
        });
        return true;
    };
    if (!include(file.index)) return false;
    for (const auto& overlay : file.overlays) if (!include(overlay)) return false;
    size_t cost = 0, counts[2] = {};
    for (const auto& [place, size] : places) {
        if (size > std::numeric_limits<size_t>::max() - cost) return false;
        cost += size;
        ++counts[std::get<0>(place)];
    }
    bytes = cost;
    std::copy(counts, counts + 2, tiles);
    return true;
}

struct NavMesh::Mesh {
    dtNavMesh* nav = nullptr;
    dtNavMeshQuery* query = nullptr;
    size_t tiles = 0;
    ~Mesh() {
        dtFreeNavMeshQuery(query);
        dtFreeNavMesh(nav);
    }
};

struct NavMesh::Set {
    struct Region {
        std::string id;
        std::filesystem::path file;
        double rect[4] = {};
        size_t source_region = 0;
        bool loaded = false;
        bool unloading = false;
        RegionReadPtr retired;
        size_t retired_next = 0, retired_bytes = 0;
        uint64_t retry_batch = 0;
        uint64_t used = 0;
        uint64_t touch_batch = std::numeric_limits<uint64_t>::max();   // the Set::touch_batch touch_held last marked it in; never, by default
        uint64_t required_batch = std::numeric_limits<uint64_t>::max();   // a player's own region, ahead of 500 m prefetch
        uint64_t query_batch = std::numeric_limits<uint64_t>::max();
        double demand_distance_sq = std::numeric_limits<double>::infinity();
        size_t bytes = 0;   // the tiles' own stored size while held (`held_bytes` below sums every region's)
        // Reserved before IO, so queued, completed and partially installed reads share the same budget.
        bool reserved = false;
        size_t cost_bytes = 0;
        size_t cost_tiles[2] = {};
        size_t file_bytes = 0, file_tiles[2] = {};
        bool cost_known = false;
        bool accounted = false;
        bool accounted_unloading = false;
        size_t accounted_bytes = 0, accounted_tiles[2] = {};
        std::optional<std::tuple<uint8_t, double, uint64_t, size_t>> victim_key;
        std::optional<std::pair<uint64_t, size_t>> loaded_key;
        std::shared_ptr<RegionIndex> index;
        std::vector<dtTileRef> refs[2];
    };
    std::vector<Region> regions;
    std::vector<RegionInfo> source_regions;
    // NavMesh::overlay: per key, its files and, for each place one of them holds a tile, the last file holding it.
    struct Overlay {
        std::vector<std::filesystem::path> files;
        std::map<std::tuple<size_t, int, int>, size_t> places;   // (agent, tile x, tile y) -> index into files
        std::vector<std::shared_ptr<RegionIndex>> indexes;
        std::map<size_t, std::vector<std::shared_ptr<RegionIndex>>> region_indexes;
        size_t bytes = 0;
        size_t tiles[2] = {};
    };
    std::map<std::string, Overlay> overlays;
    std::map<std::filesystem::path, std::shared_ptr<RegionIndex>> file_indexes;
    uint64_t overlay_version = 0;
    // Regions read ahead on another thread (`NavMesh::hand_in`), held when first asked about.
    std::map<size_t, RegionReadPtr> read_ahead;
    uint64_t clock = 0;
    uint64_t touch_batch = 0;   // bumped by begin_touch_batch; a region's own touch_batch matching this is protected
    size_t loaded = 0;
    size_t held_bytes = 0;                                       // every loaded region's `bytes`, summed
    size_t byte_budget = NavMesh::kDefaultRegionByteBudget;
    uint64_t listed_tiles = 0;
    std::set<size_t> occupied;   // loaded or reserved chunks; room checks never scan the whole map
    size_t committed_bytes = 0, committed_tiles[2] = {};
    std::deque<size_t> unloading;
    size_t unloading_bytes = 0, unloading_tiles[2] = {};
    // One key per eligible region. A second bounded order preserves the unrestricted oldest_held API;
    // normal admission finds its victim directly without walking past equally important demand.
    // Unprotected, optional margin, required band; farther chunks yield first within a demand tier.
    std::set<std::tuple<uint8_t, double, uint64_t, size_t>> victims;
    std::set<std::pair<uint64_t, size_t>> loaded_order;
    std::set<size_t> query_regions;
    double cell_width = 0;
    double bounds[4] = {};
    std::map<std::pair<int, int>, std::vector<size_t>> cells;
    float orig[3] = {};
    float tile_width[2] = {};
};

NavMesh::NavMesh() = default;
NavMesh::NavMesh(NavMesh&&) noexcept = default;
NavMesh& NavMesh::operator=(NavMesh&&) noexcept = default;
NavMesh::~NavMesh() = default;

NavMesh NavMesh::load(const std::filesystem::path& file, size_t region_tiles_per_side) {
    std::error_code error;
    if (!std::filesystem::is_directory(file, error)) {
        std::ifstream in(file, std::ios::binary);
        if (!in) return {};
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return from_bytes(bytes);
    }
    // A set (docs/navmesh.md, "Regions"): index.json names the regions; none is read until asked about.
    NavMesh result;
    std::ifstream index_file(file / "index.json");
    if (!index_file) {
        result.problem_ = "a folder without index.json";
        return result;
    }
    const auto index = nlohmann::json::parse(index_file, nullptr, false);
    if (index.is_discarded() || !index.contains("regions") || !index["regions"].is_array()) {
        result.problem_ = "index.json lists no regions";
        return result;
    }
    const auto format = index.value("format", std::string());
    if (format != kSetFormat) {
        result.problem_ = "index.json's format is " + (format.empty() ? std::string("unstamped") : format) +
                           ", not " + std::string(kSetFormat) + ": the pack is skipped";
        return result;
    }
    result.pack_name_ = index.value("pack_name", std::string());
    result.pack_client_version_ = index.value("client_version", std::string());
    auto set = std::make_unique<Set>();
    uint64_t listed_tiles = 0;
    for (const auto& r : index["regions"]) {
        Set::Region region;
        region.id = r.value("id", std::string());
        region.file = file / r.value("file", std::string());
        const auto rect = r.value("rect", std::vector<double>{});
        if (rect.size() != 4 || !std::all_of(rect.begin(), rect.end(), [](double v) { return std::isfinite(v); }) ||
            rect[0] >= rect[2] || rect[1] >= rect[3] || !std::filesystem::is_regular_file(region.file, error)) continue;
        std::copy(rect.begin(), rect.end(), region.rect);
        const auto count = r.value("tiles", uint64_t{0});
        listed_tiles += count;
        // The index counts both agents together: an upper bound for either one until the first read gives
        // exact counts. Old indexes omit it; account_read checks those before adding any tile.
        region.cost_tiles[0] = region.cost_tiles[1] = static_cast<size_t>(count);
        const auto file_bytes = std::filesystem::file_size(region.file, error);
        if (error || file_bytes > std::numeric_limits<size_t>::max() / 4) continue;
        region.cost_bytes = static_cast<size_t>(file_bytes);
        // Version 1 expands each 12-byte link to 16 bytes. Reserve that upper bound before reading its tiles.
        std::ifstream header(region.file, std::ios::binary);
        uint32_t region_version = 0, region_agents = 0;
        if (get_start(header, region_version, region_agents).empty() && region_version == 1)
            region.cost_bytes += (region.cost_bytes + 2) / 3;
        region.file_bytes = region.cost_bytes;
        std::copy(region.cost_tiles, region.cost_tiles + 2, region.file_tiles);
        set->regions.push_back(std::move(region));
    }
    if (set->regions.empty()) {
        result.problem_ = "index.json names no region file that is there";
        return result;
    }
    // The grid and the agents come from the first region's file: every region of a set is built on one grid.
    std::ifstream first(set->regions.front().file, std::ios::binary);
    uint32_t version = 0, agents = 0;
    if (auto why = get_start(first, version, agents); !why.empty()) {
        result.problem_ = set->regions.front().file.filename().string() + ": " + why;
        return result;
    }
    // Streaming needs slots for the active chunks, not every tile on the map. This table held ~40 whole forest
    // regions before; small tile chunks use it across the whole map. DT_TILE_BITS is Detour's reference limit.
    constexpr uint64_t kMostStreamingTiles = 1u << 18;
    set->listed_tiles = listed_tiles;
    const uint64_t pool_limit = region_tiles_per_side ? kMostStreamingTiles : 1ull << DT_TILE_BITS;
    const uint32_t pool = std::max<uint32_t>(1024, next_pow2(std::min(listed_tiles, pool_limit)));
    for (uint32_t a = 0; a < agents; ++a) {
        AgentHeader h;
        if (!get_agent(first, h)) {
            result.problem_ = "agent " + std::to_string(a) + "'s header is cut short";
            result.meshes_.clear();
            return result;
        }
        if (!std::isfinite(h.params.orig[0]) || !std::isfinite(h.params.orig[2]) ||
            !std::isfinite(h.params.tileWidth) || !std::isfinite(h.params.tileHeight) ||
            h.params.tileWidth <= 0 || h.params.tileHeight != h.params.tileWidth) {
            result.problem_ = "agent " + std::to_string(a) + "'s grid is invalid";
            result.meshes_.clear();
            return result;
        }
        for (uint32_t t = 0; t < h.count; ++t) {   // past this agent's tiles to the next agent's header
            uint32_t size = 0;
            if (!get(first, size)) break;
            first.seekg(size, std::ios::cur);
        }
        if (a == 0) std::copy(h.params.orig, h.params.orig + 3, set->orig);
        set->tile_width[a] = h.params.tileWidth;
        h.params.maxTiles = static_cast<int>(pool);
        h.params.maxPolys = 1 << DT_POLY_BITS;
        auto mesh = std::make_unique<Mesh>();
        mesh->nav = dtAllocNavMesh();
        mesh->query = dtAllocNavMeshQuery();
        if (!mesh->nav || dtStatusFailed(mesh->nav->init(&h.params)) || !mesh->query ||
            dtStatusFailed(mesh->query->init(mesh->nav, kMaxPolys))) {
            result.problem_ = "agent " + std::to_string(a) + "'s parameters are refused by Detour";
            result.meshes_.clear();
            return result;
        }
        result.meshes_.push_back(std::move(mesh));
    }
    for (size_t i = 0; i < set->regions.size(); ++i) {
        auto& region = set->regions[i];
        region.source_region = i;
        RegionInfo source;
        source.id = region.id;
        std::copy(std::begin(region.rect), std::end(region.rect), source.rect);
        set->source_regions.push_back(std::move(source));
    }
    if (region_tiles_per_side) {
        set->cell_width = set->tile_width[0] * static_cast<double>(region_tiles_per_side);
        std::vector<Set::Region> chunks;
        for (const auto& source : set->regions) {
            const auto shared_index = index_region(source.file);
            const double area = (source.rect[2] - source.rect[0]) * (source.rect[3] - source.rect[1]);
            if (!(area > 0) || !(set->cell_width > 0)) continue;
            const double grid_rect[4] = {std::floor((source.rect[0] - set->orig[0]) / set->cell_width),
                                         std::floor((source.rect[1] - set->orig[2]) / set->cell_width),
                                         std::ceil((source.rect[2] - set->orig[0]) / set->cell_width),
                                         std::ceil((source.rect[3] - set->orig[2]) / set->cell_width)};
            // Loader safety bound, not a runtime cache cap: a corrupt rectangle must not allocate millions of
            // virtual chunks or overflow their integer grid coordinates before the worker validates tile data.
            constexpr size_t kMostStreamChunks = 1u << 20;
            const double count = (grid_rect[2] - grid_rect[0]) * (grid_rect[3] - grid_rect[1]);
            if (!std::all_of(std::begin(grid_rect), std::end(grid_rect), [](double v) {
                    return std::isfinite(v) && v > std::numeric_limits<int>::min() && v < std::numeric_limits<int>::max();
                }) || !std::isfinite(count) || count < 1 || count > kMostStreamChunks - chunks.size()) {
                result.problem_ = "region " + source.id + " has an invalid streaming grid";
                result.meshes_.clear();
                return result;
            }
            const int x0 = static_cast<int>(grid_rect[0]), y0 = static_cast<int>(grid_rect[1]);
            const int x1 = static_cast<int>(grid_rect[2]), y1 = static_cast<int>(grid_rect[3]);
            for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
                Set::Region chunk;
                chunk.id = source.id + "/" + std::to_string(x) + "_" + std::to_string(y);
                chunk.file = source.file;
                chunk.source_region = source.source_region;
                chunk.index = shared_index;
                chunk.rect[0] = std::max(source.rect[0], set->orig[0] + x * set->cell_width);
                chunk.rect[1] = std::max(source.rect[1], set->orig[2] + y * set->cell_width);
                chunk.rect[2] = std::min(source.rect[2], set->orig[0] + (x + 1) * set->cell_width);
                chunk.rect[3] = std::min(source.rect[3], set->orig[2] + (y + 1) * set->cell_width);
                // Before indexing, the entire source is a safe upper bound even for a very dense chunk.
                // Once the worker publishes offsets, unread prices each requested chunk exactly without IO.
                chunk.cost_bytes = source.cost_bytes;
                chunk.file_bytes = source.file_bytes;
                std::copy(source.file_tiles, source.file_tiles + 2, chunk.file_tiles);
                for (size_t a = 0; a < result.meshes_.size(); ++a)
                    chunk.cost_tiles[a] = source.cost_tiles[a];
                set->cells[{x, y}].push_back(chunks.size());
                chunks.push_back(std::move(chunk));
            }
        }
        set->regions = std::move(chunks);
        if (set->regions.empty()) {
            result.problem_ = "no streamable region rectangles";
            result.meshes_.clear();
            return result;
        }
        std::copy(std::begin(set->regions.front().rect), std::end(set->regions.front().rect), set->bounds);
        for (const auto& chunk : set->regions) {
            set->bounds[0] = std::min(set->bounds[0], chunk.rect[0]);
            set->bounds[1] = std::min(set->bounds[1], chunk.rect[1]);
            set->bounds[2] = std::max(set->bounds[2], chunk.rect[2]);
            set->bounds[3] = std::max(set->bounds[3], chunk.rect[3]);
        }
    }
    result.set_ = std::move(set);
    return result;
}

NavMesh NavMesh::from_bytes(const std::vector<uint8_t>& bytes) {
    NavMesh result;
    std::istringstream in(std::string(bytes.begin(), bytes.end()), std::ios::binary);
    uint32_t version = 0, agents = 0;
    if (auto why = get_start(in, version, agents); !why.empty()) {
        result.problem_ = why;
        return result;
    }
    for (uint32_t a = 0; a < agents; ++a) {
        AgentHeader h;
        if (!get_agent(in, h)) {
            result.problem_ = "agent " + std::to_string(a) + "'s header is cut short";
            result.meshes_.clear();
            return result;
        }
        // Adapted from SandalCore a321daa5, server/worldd/nav/nav_build.cpp:66-73: encoded counts cannot size
        // allocations until the file has room for at least that many records. Here h.count sizes Detour's table.
        const std::streamoff at = in.tellg();
        if (at < 0 || static_cast<uint64_t>(at) > bytes.size() ||
            h.count > (bytes.size() - static_cast<size_t>(at)) / (sizeof(uint32_t) + sizeof(dtMeshHeader))) {
            result.problem_ = "agent " + std::to_string(a) + "'s tile list is cut short (header count)";
            result.meshes_.clear();
            return result;
        }
        // Detour names polygons in 64 bits whatever the file was built with; its tile count sizes the table.
        h.params.maxTiles = static_cast<int>(next_pow2(std::max<uint32_t>(h.count, 1)));
        h.params.maxPolys = 1 << DT_POLY_BITS;
        auto mesh = std::make_unique<Mesh>();
        mesh->nav = dtAllocNavMesh();
        if (!mesh->nav || dtStatusFailed(mesh->nav->init(&h.params))) {
            result.problem_ = "agent " + std::to_string(a) + "'s parameters are refused by Detour";
            result.meshes_.clear();
            return result;
        }
        for (uint32_t t = 0; t < h.count; ++t) {
            uint32_t size = 0;
            auto* data = get_tile(in, version, size, static_cast<std::streamoff>(bytes.size()));
            if (!data) {
                result.problem_ = "tile " + std::to_string(t) + " of agent " + std::to_string(a) + " is cut short";
                result.meshes_.clear();
                return result;
            }
            // DT_TILE_FREE_DATA: the navmesh owns the copy from here on.
            if (dtStatusFailed(mesh->nav->addTile(data, static_cast<int>(size), DT_TILE_FREE_DATA, 0, nullptr)))
                dtFree(data);
            else
                ++mesh->tiles;
        }
        mesh->query = dtAllocNavMeshQuery();
        if (!mesh->query || dtStatusFailed(mesh->query->init(mesh->nav, kMaxPolys))) {
            result.problem_ = "Detour cannot query agent " + std::to_string(a);
            result.meshes_.clear();
            return result;
        }
        result.meshes_.push_back(std::move(mesh));
    }
    return result;
}

// A region's tiles off its file, in Detour's own memory, not yet in any navmesh (`NavMesh::read_region`).
struct NavMesh::RegionRead {
    size_t region = 0;
    uint64_t overlay_version = 0;
    std::shared_ptr<RegionIndex> index, failed_index;
    std::vector<FileTile> tiles;
    size_t payload_bytes = 0;   // allocated tile payloads still owned by this read, after transfers to Detour
    std::string why;
    double read_ms = 0;
    // How far `add_tiles` got, a slice a tick for a region read ahead (`hold_ahead`).
    size_t next = 0, added = 0, dropped = 0;
    double add_ms = 0;
    bool ahead = false;
    ~RegionRead() { free_tiles(tiles); }
};
void NavMesh::RegionReadFree::operator()(RegionRead* read) const { delete read; }

struct NavMesh::PumpBudget {
    size_t left = 0;
    std::chrono::steady_clock::time_point deadline;
    bool started = false;

    bool exhausted() const {
        return !left || (started && std::chrono::steady_clock::now() >= deadline);
    }
    void spent() {
        --left;
        started = true;
    }
};

std::vector<size_t> NavMesh::regions_in(double min_x, double min_y, double max_x, double max_y) const {
    std::vector<size_t> out;
    if (!set_ || !std::isfinite(min_x) || !std::isfinite(min_y) || !std::isfinite(max_x) ||
        !std::isfinite(max_y) || min_x > max_x || min_y > max_y) return out;
    const auto intersects = [&](size_t i) {
        const auto& r = set_->regions[i].rect;
        if (max_x >= r[0] && min_x < r[2] && max_y >= r[1] && min_y < r[3]) out.push_back(i);
    };
    if (!set_->cell_width) {
        for (size_t i = 0; i < set_->regions.size(); ++i) intersects(i);
        return out;
    }
    const auto& set = *set_;
    min_x = std::max(min_x, set.bounds[0]);
    min_y = std::max(min_y, set.bounds[1]);
    max_x = std::min(max_x, set.bounds[2]);
    max_y = std::min(max_y, set.bounds[3]);
    if (min_x > max_x || min_y > max_y) return out;
    const int x0 = static_cast<int>(std::floor((min_x - set.orig[0]) / set.cell_width));
    const int y0 = static_cast<int>(std::floor((min_y - set.orig[2]) / set.cell_width));
    const int x1 = static_cast<int>(std::floor((max_x - set.orig[0]) / set.cell_width));
    const int y1 = static_cast<int>(std::floor((max_y - set.orig[2]) / set.cell_width));
    for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x)
        if (const auto cell = set.cells.find({x, y}); cell != set.cells.end())
            for (const size_t i : cell->second) intersects(i);
    return out;
}

std::vector<NavMesh::RegionFile> NavMesh::unread(double min_x, double min_y, double max_x, double max_y) const {
    std::vector<RegionFile> out;
    if (!set_) return out;
    Set& set = *set_;
    const auto usable_index = [&set](std::shared_ptr<RegionIndex>& index, bool& changed) {
        const auto before = index;
        auto [it, inserted] = set.file_indexes.try_emplace(index->file, index);
        index = it->second;
        if (index->retry_batch) {
            if (set.touch_batch < index->retry_batch) return false;
            it->second = index_region(index->file);
            index = it->second;
        }
        changed = changed || index != before;
        return true;
    };
    for (const size_t i : regions_in(min_x, min_y, max_x, max_y)) {
        auto& region = set_->regions[i];
        const auto& r = region.rect;
        if (region.loaded || region.unloading || set.read_ahead.count(i) || !(max_x >= r[0] && min_x < r[2] && max_y >= r[1] && min_y < r[3]))
            continue;
        if (region.retry_batch > set.touch_batch) continue;
        bool changed = false;
        if (region.index && !usable_index(region.index, changed)) {
            if (region.reserved) let_go(i);
            continue;
        }
        RegionFile file;
        file.region = i;
        file.id = region.id;
        file.file = region.file;
        std::copy(set.orig, set.orig + 3, file.orig);
        std::copy(set.tile_width, set.tile_width + 2, file.tile_width);
        file.agents = meshes_.size();
        file.index = region.index;
        std::copy(std::begin(region.rect), std::end(region.rect), file.rect);
        file.overlay_version = set.overlay_version;
        for (const auto& [key, overlay] : set.overlays)
            if (const auto relevant = overlay.region_indexes.find(i); relevant != overlay.region_indexes.end())
                for (const auto& index : relevant->second) file.overlays.push_back(index);
        bool usable = true;
        for (auto& index : file.overlays) if (!usable_index(index, changed)) usable = false;
        if (!usable) {
            if (region.reserved) let_go(i);
            continue;
        }
        if (changed) region.cost_known = false;
        if (file.index && !region.cost_known) {
            region.cost_known = indexed_region_cost(file, region.cost_bytes, region.cost_tiles);
            if (!region.cost_known) {
                region.cost_bytes = region.file_bytes;
                std::copy(region.file_tiles, region.file_tiles + 2, region.cost_tiles);
                for (const auto& [key, overlay] : set.overlays) if (overlay.region_indexes.count(i)) {
                    region.cost_bytes += overlay.bytes;
                    for (size_t a = 0; a < meshes_.size(); ++a) region.cost_tiles[a] += overlay.tiles[a];
                }
            }
        }
        if (!reserve_region(i, set.clock)) continue;
        out.push_back(std::move(file));
    }
    return out;
}

std::vector<NavMesh::RegionFile> NavMesh::unread_queries() const {
    std::vector<RegionFile> out;
    if (!set_) return out;
    for (const size_t i : set_->query_regions) {
        const auto& r = set_->regions[i].rect;
        auto files = unread((r[0] + r[2]) / 2, (r[1] + r[3]) / 2, (r[0] + r[2]) / 2, (r[1] + r[3]) / 2);
        for (auto& file : files) out.push_back(std::move(file));
    }
    return out;
}

NavMesh::RegionReadPtr NavMesh::read_region(const RegionFile& file) {
    RegionReadPtr read(new RegionRead);
    read->region = file.region;
    read->overlay_version = file.overlay_version;
    read->index = file.index;
    const auto started = std::chrono::steady_clock::now();
    read->why = file.index ? read_streamed_tiles(file, read->tiles, read->failed_index) :
                            read_file_tiles(file.file, file.orig, file.tile_width, file.agents, read->tiles);
    read->read_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return read;
}

size_t NavMesh::region_of(const RegionRead& read) { return read.region; }
uint64_t NavMesh::overlay_version_of(const RegionRead& read) { return read.overlay_version; }

void NavMesh::hand_in(RegionReadPtr read) const {
    if (set_ && read && read->region < set_->regions.size() && set_->regions[read->region].unloading) return;
    if (set_ && read && read->index) {
        const auto current = set_->file_indexes.find(read->index->file);
        if (current != set_->file_indexes.end() && current->second != read->index) return;
    }
    if (set_ && read && overlay_version_of(*read) != set_->overlay_version) {
        if (read->region < set_->regions.size() && set_->regions[read->region].reserved) let_go(read->region);
        return;
    }
    if (!set_ || !read || read->region >= set_->regions.size() || !set_->regions[read->region].reserved ||
        set_->regions[read->region].loaded ||
        set_->read_ahead.count(read->region))
        return;
    if (!read->why.empty()) { failed_read(*read); return; }
    if (!account_read(*read, set_->clock)) return;
    const size_t region = read->region;
    read->ahead = true;
    set_->read_ahead[region] = std::move(read);
}

void NavMesh::failed_read(const RegionRead& read) const {
    // SandalCore e3c67e90248481a8e7f7bd0c7464e8de637c25cf, area_nav.cpp:570-578 and
    // test_worldd_nav_window.cpp:517-553: a failed read stays absent and can recover after repair.
    // Arise batches run once/sec. Retry every 30 batches with a fresh shared index, rather than retaining
    // a call_once-cached error until restart. Repeated failures remain bounded to one attempt per interval.
    constexpr uint64_t kRetryBatches = 30;
    auto& region = set_->regions[read.region];
    region.retry_batch = set_->touch_batch + kRetryBatches;
    if (read.failed_index) read.failed_index->retry_batch = region.retry_batch;
    if (region.loaded || region.reserved || region.bytes) let_go(read.region);
    spdlog::warn("[Movement] Navmesh {}: {} (retry in {} s)", region.id, read.why, kRetryBatches);
}

bool NavMesh::hold_ahead(size_t most_tiles) const {
    if (!set_ || (set_->read_ahead.empty() && set_->unloading.empty())) return false;
    Set& set = *set_;
    const uint64_t now = ++set.clock;
    // SandalCore e3c67e90248481a8e7f7bd0c7464e8de637c25cf, server/worldd/nav/area_nav.cpp:593-645:
    // removal and installation share a deadline, checked after each tile. Arise chooses 2 ms for its 16 ms tick;
    // one Detour operation may overrun it. Queued removals keep their bytes and table slots charged until gone.
    constexpr auto kPumpTimeBudget = std::chrono::milliseconds(2);
    PumpBudget pump{most_tiles, std::chrono::steady_clock::now() + kPumpTimeBudget};
    while (!set.unloading.empty() && !pump.exhausted()) {
        const size_t index = set.unloading.front();
        auto& region = set.regions[index];
        size_t agent = 0;
        while (agent < meshes_.size() && region.refs[agent].empty()) ++agent;
        if (agent < meshes_.size()) {
            const auto ref = region.refs[agent].back();
            const auto* tile = meshes_[agent]->nav->getTileByRef(ref);
            const size_t bytes = tile ? static_cast<size_t>(tile->dataSize) : 0;
            if (dtStatusSucceed(meshes_[agent]->nav->removeTile(ref, nullptr, nullptr))) {
                --meshes_[agent]->tiles;
                region.bytes -= bytes;
                set.held_bytes -= bytes;
            }
            region.refs[agent].pop_back();
            pump.spent();
        } else if (region.retired && region.retired_bytes) {
            auto& read = *region.retired;
            while (region.retired_next < read.tiles.size() && !read.tiles[region.retired_next].data)
                ++region.retired_next;
            if (region.retired_next < read.tiles.size()) {
                auto& tile = read.tiles[region.retired_next++];
                dtFree(tile.data);
                tile.data = nullptr;
                region.retired_bytes -= tile.size;
                read.payload_bytes -= tile.size;
                pump.spent();
            } else {
                region.retired_bytes = 0;
            }
        }
        if (region.refs[0].empty() && region.refs[1].empty() && !region.retired_bytes) {
            region.retired.reset();
            set.held_bytes -= region.bytes;
            region.bytes = 0;
            region.unloading = false;
            set.unloading.pop_front();
            pump.started = true;
            spdlog::info("[Movement] Navmesh chunk {} let go ({:.1f} MB held)", region.id,
                         static_cast<double>(set.held_bytes) / (1024.0 * 1024.0));
        }
        refresh_region(index);
    }
    for (size_t chunks = 0; !pump.exhausted() && !set.read_ahead.empty() && chunks < most_tiles; ++chunks) {
        auto it = set.read_ahead.begin();
        for (auto candidate = set.read_ahead.begin(); candidate != set.read_ahead.end(); ++candidate)
            if (set.regions[candidate->first].required_batch == set.touch_batch) { it = candidate; break; }
        set.regions[it->first].used = now;
        refresh_region(it->first);
        const bool done = add_tiles(*it->second, now, pump.left, &pump);
        if (!done) break;
        if (set.regions[it->first].index && it->second->dropped) {
            auto rejected = std::move(it->second);
            set.read_ahead.erase(it);
            rejected->why = "Detour refused " + std::to_string(rejected->dropped) + " tiles";
            rejected->failed_index = rejected->index;
            failed_read(*rejected);
            pump.started = true;
            continue;
        }
        finish(*it->second);
        set.read_ahead.erase(it);
        pump.started = true;
    }
    return true;
}

size_t NavMesh::read_ahead() const { return set_ ? set_->read_ahead.size() : 0; }
size_t NavMesh::unloading() const { return set_ ? set_->unloading.size() : 0; }

bool NavMesh::room_for(size_t index, bool after_unloading) const {
    const auto& wanted = set_->regions[index];
    const size_t bytes = set_->committed_bytes - wanted.accounted_bytes - (after_unloading ? set_->unloading_bytes : 0);
    const size_t others = set_->occupied.size() - (wanted.accounted ? 1 : 0) - (after_unloading ? set_->unloading.size() : 0);
    // Keep the old one-region exception, but never add a second region alongside an oversized one.
    if (others && (bytes > set_->byte_budget || wanted.cost_bytes > set_->byte_budget - bytes)) return false;
    for (size_t a = 0; a < meshes_.size(); ++a) {
        const size_t capacity = static_cast<size_t>(meshes_[a]->nav->getMaxTiles());
        const size_t tiles = set_->committed_tiles[a] - wanted.accounted_tiles[a] -
                             (after_unloading ? set_->unloading_tiles[a] : 0);
        if (tiles > capacity || wanted.cost_tiles[a] > capacity - tiles) return false;
    }
    return true;
}

bool NavMesh::reserve_region(size_t index, uint64_t now) const {
    auto& region = set_->regions[index];
    if (region.loaded) return true;
    if (region.unloading) return false;
    for (size_t a = 0; a < meshes_.size(); ++a) {
        if (region.cost_tiles[a] <= static_cast<size_t>(meshes_[a]->nav->getMaxTiles())) continue;
        if (region.reserved) let_go(index);
        return false;   // no amount of eviction can make a chunk larger than the table fit
    }
    while (!room_for(index)) {
        // Queue just enough departures. Their physical bytes still count, so admission waits for the pump;
        // repeatedly using room_for alone here would schedule the whole cache for removal in one call.
        if (region.index && room_for(index, /*after_unloading=*/true)) break;
        const auto oldest = oldest_held(now, /*skip_batch_touched=*/true, index);
        if (!oldest) {
            if (region.reserved) let_go(index);
            return false;
        }
        let_go(*oldest);
    }
    if (!room_for(index)) {
        if (region.reserved) let_go(index);
        return false;
    }
    region.reserved = true;
    refresh_region(index);
    return true;
}

bool NavMesh::account_read(RegionRead& read, uint64_t now) const {
    auto& region = set_->regions[read.region];
    region.cost_bytes = 0;
    region.cost_tiles[0] = region.cost_tiles[1] = 0;
    region.cost_known = true;
    read.payload_bytes = 0;
    for (const auto& tile : read.tiles) {
        region.cost_bytes += tile.size;
        ++region.cost_tiles[tile.agent];
        if (tile.data) read.payload_bytes += tile.size;
    }
    if (reserve_region(read.region, now)) return true;
    // Old indexes and v1 files can have different estimates. Do not install a partial region or evict a player
    // if its actual tile count cannot fit. Remember the exact cost, so the next pass refuses it before IO.
    if (region.accounted || region.bytes) let_go(read.region);
    return false;
}

void NavMesh::refresh_region(size_t index) const {
    Set& set = *set_;
    auto& region = set.regions[index];
    const bool occupied = region.loaded || region.reserved || region.unloading;
    const size_t bytes = region.reserved ? region.cost_bytes : occupied ? region.bytes + region.retired_bytes : 0;
    const size_t tiles[2] = {
        region.reserved ? region.cost_tiles[0] : occupied ? region.refs[0].size() : 0,
        region.reserved ? region.cost_tiles[1] : occupied ? region.refs[1].size() : 0,
    };
    if (region.accounted_unloading) {
        set.unloading_bytes -= region.accounted_bytes;
        for (size_t a = 0; a < 2; ++a) set.unloading_tiles[a] -= region.accounted_tiles[a];
    }
    if (region.unloading) {
        set.unloading_bytes += bytes;
        for (size_t a = 0; a < 2; ++a) set.unloading_tiles[a] += tiles[a];
    }
    region.accounted_unloading = region.unloading;
    set.committed_bytes = set.committed_bytes - region.accounted_bytes + bytes;
    for (size_t a = 0; a < 2; ++a)
        set.committed_tiles[a] = set.committed_tiles[a] - region.accounted_tiles[a] + tiles[a];
    region.accounted_bytes = bytes;
    std::copy(tiles, tiles + 2, region.accounted_tiles);
    if (region.accounted != occupied) {
        if (occupied) set.occupied.insert(index);
        else set.occupied.erase(index);
        region.accounted = occupied;
    }

    std::optional<std::tuple<uint8_t, double, uint64_t, size_t>> victim;
    const bool current = region.touch_batch == set.touch_batch;
    if (!region.unloading && ((region.loaded && !current) || (current && occupied))) {
        const uint8_t tier = !current ? 0 : region.required_batch == set.touch_batch ? 2 : 1;
        victim = std::tuple{tier, current ? -region.demand_distance_sq : 0.0, region.used, index};
    }
    if (victim != region.victim_key) {
        if (region.victim_key) set.victims.erase(*region.victim_key);
        if (victim) set.victims.insert(*victim);
        region.victim_key = victim;
    }
    std::optional<std::pair<uint64_t, size_t>> loaded;
    if (region.loaded) loaded = std::pair{region.used, index};
    if (loaded != region.loaded_key) {
        if (region.loaded_key) set.loaded_order.erase(*region.loaded_key);
        if (loaded) set.loaded_order.insert(*loaded);
        region.loaded_key = loaded;
    }
}

void NavMesh::set_region_byte_budget(size_t bytes) const {
    if (!set_) return;
    set_->byte_budget = bytes;
    if (!set_->occupied.empty() || meshes_.empty()) return;
    // Runtime configuration is applied before the first tile. Scale the table with that budget too: a fixed
    // ~40-whole-region table would otherwise become a second cap even after region payloads are streamed.
    // Chosen metadata allowance: at most ~1/16 of the payload budget per agent (two agents), rounded down to
    // a power of two, and never larger than the pack needs. Detour's tile/hash tables sit outside payload bytes.
    constexpr size_t kTableBudgetShare = 16;
    const size_t per_slot = sizeof(dtMeshTile) + sizeof(dtMeshTile*);
    const uint64_t limit = std::min<uint64_t>(bytes / kTableBudgetShare / per_slot, 1ull << DT_TILE_BITS);
    uint32_t pool = 1024;
    while (pool < set_->listed_tiles && uint64_t{pool} * 2 <= limit) pool *= 2;
    if (pool <= static_cast<uint32_t>(meshes_.front()->nav->getMaxTiles())) return;
    std::vector<std::unique_ptr<Mesh>> resized;
    for (const auto& old : meshes_) {
        auto params = *old->nav->getParams();
        params.maxTiles = static_cast<int>(pool);
        auto next = std::make_unique<Mesh>();
        next->nav = dtAllocNavMesh();
        next->query = dtAllocNavMeshQuery();
        if (!next->nav || dtStatusFailed(next->nav->init(&params)) || !next->query ||
            dtStatusFailed(next->query->init(next->nav, kMaxPolys))) {
            spdlog::warn("[Movement] Navmesh tile table could not grow to {} slots; existing table retained", pool);
            return;
        }
        resized.push_back(std::move(next));
    }
    for (size_t a = 0; a < meshes_.size(); ++a) {
        std::swap(meshes_[a]->nav, resized[a]->nav);
        std::swap(meshes_[a]->query, resized[a]->query);
    }
}

size_t NavMesh::bytes_held() const { return set_ ? set_->held_bytes : 0; }

bool NavMesh::region_held(const std::string& id) const {
    if (!set_) return false;
    for (const auto& region : set_->regions)
        if (region.id == id) return region.loaded;
    return false;
}

void NavMesh::touch_held(double min_x, double min_y, double max_x, double max_y, bool required) const {
    if (!set_) return;
    Set& set = *set_;
    const uint64_t now = ++set.clock;
    const double focus_x = min_x + (max_x - min_x) / 2;
    const double focus_y = min_y + (max_y - min_y) / 2;
    for (const size_t i : regions_in(min_x, min_y, max_x, max_y)) {
        auto& region = set.regions[i];
        const auto& r = region.rect;
        if (max_x >= r[0] && min_x < r[2] && max_y >= r[1] && min_y < r[3]) {
            const double dx = std::max({r[0] - focus_x, 0.0, focus_x - r[2]});
            const double dy = std::max({r[1] - focus_y, 0.0, focus_y - r[3]});
            const double distance = dx * dx + dy * dy;
            region.demand_distance_sq = region.touch_batch == set.touch_batch ?
                std::min(region.demand_distance_sq, distance) : distance;
            region.used = now;
            region.touch_batch = set.touch_batch;
            if (required) region.required_batch = set.touch_batch;
            refresh_region(i);
        }
    }
}

void NavMesh::begin_touch_batch() const {
    if (!set_) return;
    ++set_->touch_batch;
    // The new batch makes previous protection stale. Refresh each occupied record once here, rather than
    // discovering the same stale keys repeatedly during thousands of subsequent admission checks.
    for (const size_t i : set_->occupied) refresh_region(i);
}

void NavMesh::end_touch_batch() const {
    if (!set_) return;
    for (auto it = set_->query_regions.begin(); it != set_->query_regions.end();) {
        auto& region = set_->regions[*it];
        if (region.query_batch == set_->touch_batch ||
            (set_->touch_batch && region.query_batch == set_->touch_batch - 1)) {
            region.touch_batch = region.required_batch = set_->touch_batch;
            region.demand_distance_sq = 0;
            refresh_region(*it);
            ++it;
        } else {
            it = set_->query_regions.erase(it);
        }
    }
    for (auto it = set_->occupied.begin(); it != set_->occupied.end();) {
        const size_t i = *it++;
        auto& region = set_->regions[i];
        if (!region.reserved || region.touch_batch == set_->touch_batch) continue;
        let_go(i);
    }
}

size_t NavMesh::let_go_idle(uint64_t batches) const {
    if (!set_) return 0;
    Set& set = *set_;
    size_t gone = 0;
    for (auto it = set.occupied.begin(); it != set.occupied.end();) {
        const size_t i = *it++;   // let_go may take i out of `occupied`
        const auto& region = set.regions[i];
        // A region's touch_batch is the set's at its last touch, never ahead of it; max is never touched.
        if (!region.loaded || region.touch_batch == std::numeric_limits<uint64_t>::max() ||
            set.touch_batch - region.touch_batch < batches) continue;
        let_go(i);
        ++gone;
    }
    return gone;
}

bool NavMesh::read_area(double min_x, double min_y, double max_x, double max_y) const {
    if (!std::isfinite(min_x) || !std::isfinite(min_y) || !std::isfinite(max_x) || !std::isfinite(max_y) ||
        min_x > max_x || min_y > max_y) return false;
    if (!set_) return true;
    Set& set = *set_;
    const uint64_t now = ++set.clock;
    std::vector<size_t> wanted;
    wanted = regions_in(min_x, min_y, max_x, max_y);
    // Protect the whole query before admission, just as the player pass protects the whole batch.
    for (const size_t i : wanted) {
        auto& region = set.regions[i];
        region.used = now;
        if (region.index) {
            region.query_batch = region.touch_batch = region.required_batch = set.touch_batch;
            region.demand_distance_sq = 0;
            set.query_regions.insert(i);
        }
        refresh_region(i);
    }
    for (const size_t i : wanted) {
        auto& region = set.regions[i];
        if (region.loaded) continue;
        if (region.unloading) continue;
        if (region.retry_batch > set.touch_batch) continue;
        // Runtime chunks are installed only by hold_ahead's tile slices. No file scan, worker wait or whole
        // staged-chunk installation on a combat query, including the first login or a distant teleport.
        if (region.index) continue;
        // Read ahead on another thread (`hand_in`), or read now.
        RegionReadPtr read;
        if (const auto ahead = set.read_ahead.find(i); ahead != set.read_ahead.end()) {
            read = std::move(ahead->second);
            set.read_ahead.erase(ahead);
        } else {
            // A reserved region still on the worker must not be read again on the game thread.
            if (region.reserved || !reserve_region(i, now)) continue;
            RegionFile file;
            file.region = i;
            file.file = region.file;
            std::copy(set.orig, set.orig + 3, file.orig);
            std::copy(set.tile_width, set.tile_width + 2, file.tile_width);
            file.agents = meshes_.size();
            file.index = region.index;
            std::copy(std::begin(region.rect), std::end(region.rect), file.rect);
            read = read_region(file);
        }
        if (!read->why.empty()) { failed_read(*read); continue; }
        if (!account_read(*read, now)) continue;
        // What stops whoever asked: the whole read when it was not read ahead, what is left of one that was.
        const auto started = std::chrono::steady_clock::now();
        hold(*read, now);
        ++counters_.region_reads;
        counters_.region_ns += static_cast<uint64_t>(read->ahead ? 0.0 : read->read_ms * 1e6) +
            static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - started).count());
    }
    return std::all_of(wanted.begin(), wanted.end(), [&set](size_t i) { return set.regions[i].loaded; });
}

std::optional<size_t> NavMesh::oldest_held(uint64_t now, bool skip_batch_touched,
                                        std::optional<size_t> incoming) const {
    const auto& set = *set_;
    if (!set.victims.empty()) {
        auto candidate = set.victims.begin();
        const auto tier = std::get<0>(*candidate);
        const auto used = std::get<2>(*candidate);
        const auto index = std::get<3>(*candidate);
        if (!tier && used != now) return index;
        if (!tier) candidate = set.victims.lower_bound(std::tuple{
            uint8_t{1}, -std::numeric_limits<double>::infinity(), uint64_t{0}, size_t{0}});
        if (incoming && candidate != set.victims.end()) {
            const auto& wanted = set.regions[*incoming];
            const uint8_t wanted_tier = wanted.touch_batch != set.touch_batch ? 0 :
                                       wanted.required_batch == set.touch_batch ? 2 : 1;
            const auto candidate_tier = std::get<0>(*candidate);
            const double candidate_distance = -std::get<1>(*candidate);
            // SandalCore e3c67e90248481a8e7f7bd0c7464e8de637c25cf, server/worldd/nav/area_nav.cpp:493-521:
            // a nearer newcomer may replace a farther wanted ring; equal distances never trade places.
            if (candidate_tier < wanted_tier ||
                (candidate_tier == wanted_tier && candidate_distance > wanted.demand_distance_sq))
                return std::get<3>(*candidate);
        }
    }
    if (!skip_batch_touched && !set.loaded_order.empty()) {
        const auto& [used, index] = *set.loaded_order.begin();
        if (used != now) return index;
    }
    return std::nullopt;
}

void NavMesh::let_go(size_t index) const {
    auto& region = set_->regions[index];
    if (region.unloading) return;
    if (const auto staged = set_->read_ahead.find(index); staged != set_->read_ahead.end()) {
        if (region.index) {
            region.retired = std::move(staged->second);
            region.retired_bytes = region.retired->payload_bytes;
            region.retired_next = 0;
        }
        set_->read_ahead.erase(staged);
    }
    if (region.loaded) --set_->loaded;
    region.loaded = false;
    region.reserved = false;
    if (region.index && (!region.refs[0].empty() || !region.refs[1].empty() || region.retired_bytes)) {
        region.unloading = true;
        set_->unloading.push_back(index);
        refresh_region(index);
        return;
    }
    region.retired.reset();
    for (size_t a = 0; a < meshes_.size() && a < 2; ++a) {
        for (const auto ref : region.refs[a])
            if (dtStatusSucceed(meshes_[a]->nav->removeTile(ref, nullptr, nullptr))) --meshes_[a]->tiles;
        region.refs[a].clear();
    }
    set_->held_bytes -= region.bytes;
    region.bytes = 0;
    refresh_region(index);
    spdlog::info("[Movement] Navmesh region {} let go (bytes budget: {:.1f} MB held of {:.1f} MB)", region.id,
                 static_cast<double>(set_->held_bytes) / (1024.0 * 1024.0),
                 static_cast<double>(set_->byte_budget) / (1024.0 * 1024.0));
}

bool NavMesh::add_tiles(RegionRead& read, uint64_t now, size_t most, PumpBudget* pump) const {
    auto& region = set_->regions[read.region];
    const auto started = std::chrono::steady_clock::now();
    for (size_t n = 0; read.next < read.tiles.size() && n < most;) {
        if (pump && pump->exhausted()) break;
        auto& t = read.tiles[read.next];
        if (t.agent >= meshes_.size()) { ++read.next; ++n; continue; }
        dtTileRef ref = 0;
        dtStatus status = meshes_[t.agent]->nav->addTile(t.data, static_cast<int>(t.size), DT_TILE_FREE_DATA, 0, &ref);
        if (pump) pump->spent();
        while (!region.index && dtStatusFailed(status) && dtStatusDetail(status, DT_OUT_OF_MEMORY)) {
            // The table is full: let go of the region asked about longest ago that this ask does not need.
            const auto oldest = oldest_held(now, /*skip_batch_touched=*/true);
            if (!oldest) break;
            let_go(*oldest);
            if (pump && pump->exhausted()) break;
            status = meshes_[t.agent]->nav->addTile(t.data, static_cast<int>(t.size), DT_TILE_FREE_DATA, 0, &ref);
            if (pump) pump->spent();
        }
        if (dtStatusFailed(status)) {
            ++read.dropped;   // still the read's: freed with it
        } else {
            read.payload_bytes -= t.size;
            t.data = nullptr;   // the navmesh's now (DT_TILE_FREE_DATA)
            region.refs[t.agent].push_back(ref);
            ++meshes_[t.agent]->tiles;
            ++read.added;
            region.bytes += t.size;
            set_->held_bytes += t.size;
        }
        ++read.next;
        ++n;
    }
    read.add_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return read.next >= read.tiles.size();
}

void NavMesh::finish(RegionRead& read) const {
    Set& set = *set_;
    auto& region = set.regions[read.region];
    region.reserved = false;
    region.loaded = true;   // even read in part: asked again, it would fail the same way
    ++set.loaded;
    refresh_region(read.region);
    const auto started = std::chrono::steady_clock::now();
    const size_t laid = region.index ? 0 : lay_overlays(read.region);
    const double lay_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (!read.why.empty())
        spdlog::warn("[Movement] Navmesh region {} ({}) read in part: {}", region.id, region.file.string(), read.why);
    spdlog::info("[Movement] Navmesh region {}: {} tiles read{}{}, {:.0f} ms ({:.0f} reading the file{}, {:.0f} adding "
                 "the tiles, {:.0f} laying a town's; {} of {} regions held, {:.1f} MB held)",
                 region.id, read.added,
                 read.dropped ? " (" + std::to_string(read.dropped) + " not held: the table is full)" : std::string(),
                 laid ? ", " + std::to_string(laid) + " laid over them from a town's" : std::string(),
                 read.read_ms + read.add_ms + lay_ms, read.read_ms, read.ahead ? " ahead, on its own thread" : "",
                 read.add_ms, lay_ms, set.loaded, set.regions.size(), static_cast<double>(set.held_bytes) / (1024.0 * 1024.0));
}

void NavMesh::hold(RegionRead& read, uint64_t now) const {
    add_tiles(read, now, std::numeric_limits<size_t>::max());
    finish(read);
}

std::vector<NavMesh::RegionInfo> NavMesh::region_list() const {
    std::vector<RegionInfo> out;
    if (!set_) return out;
    for (const auto& r : set_->regions) {
        RegionInfo info;
        info.id = r.id;
        std::copy(r.rect, r.rect + 4, info.rect);
        info.held = r.loaded;
        out.push_back(std::move(info));
    }
    return out;
}

std::vector<NavMesh::RegionInfo> NavMesh::source_region_list() const {
    if (!set_) return {};
    auto out = set_->source_regions;
    for (const size_t i : set_->occupied) {
        const auto& chunk = set_->regions[i];
        if (chunk.loaded) out[chunk.source_region].held = true;
    }
    return out;
}

std::vector<NavMesh::TileInfo> NavMesh::tile_list(Agent agent) const {
    std::vector<TileInfo> out;
    const auto i = static_cast<size_t>(agent);
    if (i >= meshes_.size()) return out;
    const dtNavMesh& nav = *meshes_[i]->nav;
    for (int t = 0; t < nav.getMaxTiles(); ++t) {
        const dtMeshTile* tile = nav.getTile(t);
        if (!tile || !tile->header) continue;
        const auto& h = *tile->header;
        TileInfo info;
        info.tx = h.x, info.ty = h.y, info.polys = h.polyCount, info.verts = h.vertCount;
        info.bytes = static_cast<size_t>(tile->dataSize);
        const auto lo = from_detour(h.bmin), hi = from_detour(h.bmax);
        info.min[0] = lo.x, info.min[1] = lo.y, info.min[2] = lo.z;
        info.max[0] = hi.x, info.max[1] = hi.y, info.max[2] = hi.z;
        out.push_back(info);
    }
    return out;
}

bool NavMesh::has_tile(int tx, int ty, Agent agent) const {
    const auto i = static_cast<size_t>(agent);
    if (i >= meshes_.size()) return false;
    const dtMeshTile* tiles[8];
    return meshes_[i]->nav->getTilesAt(tx, ty, tiles, 8) > 0;
}

std::vector<NavMesh::BorderEdge> NavMesh::border_edges(double min_x, double min_y, double max_x, double max_y,
                                                       Agent agent) const {
    std::vector<BorderEdge> out;
    const auto i = static_cast<size_t>(agent);
    if (i >= meshes_.size()) return out;
    const dtNavMesh& nav = *meshes_[i]->nav;
    const dtNavMeshParams* params = nav.getParams();
    for (int t = 0; t < nav.getMaxTiles(); ++t) {
        const dtMeshTile* tile = nav.getTile(t);
        if (!tile || !tile->header) continue;
        const auto& h = *tile->header;
        const double low_x = params->orig[0] + h.x * params->tileWidth, low_y = params->orig[2] + h.y * params->tileHeight;
        if (low_x < min_x || low_x >= max_x || low_y < min_y || low_y >= max_y) continue;
        for (int p = 0; p < h.polyCount; ++p) {
            const dtPoly& poly = tile->polys[p];
            if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION) continue;
            for (int e = 0; e < poly.vertCount; ++e) {
                if (!(poly.neis[e] & DT_EXT_LINK)) continue;
                BorderEdge edge;
                edge.tx = h.x, edge.ty = h.y, edge.side = poly.neis[e] & 0xff;
                edge.a = from_detour(&tile->verts[poly.verts[e] * 3]);
                edge.b = from_detour(&tile->verts[poly.verts[(e + 1) % poly.vertCount] * 3]);
                for (unsigned int l = poly.firstLink; l != DT_NULL_LINK; l = tile->links[l].next)
                    if (tile->links[l].edge == e && tile->links[l].side != 0xff) edge.linked = true;
                out.push_back(edge);
            }
        }
    }
    return out;
}

std::optional<size_t> NavMesh::region_of_tile(size_t agent, int tx, int ty) const {
    if (!set_ || agent >= 2) return std::nullopt;
    const Set& set = *set_;
    // The tile's low corner, in game coordinates (Detour's x and z): a region holds the tiles of the grid whose low
    // corner lies in its rectangle (aoc_navbuild --grid).
    const double x = set.orig[0] + tx * set.tile_width[agent] + 1, y = set.orig[2] + ty * set.tile_width[agent] + 1;
    for (const size_t i : regions_in(x, y, x, y)) {
        const auto& r = set.regions[i].rect;
        if (x >= r[0] && x < r[2] && y >= r[1] && y < r[3]) return i;
    }
    return std::nullopt;
}

size_t NavMesh::lay_tile(size_t region, size_t agent, const unsigned char* tile, uint32_t size) const {
    Set& set = *set_;
    dtNavMesh& nav = *meshes_[agent]->nav;
    dtMeshHeader h;
    std::memcpy(&h, tile, sizeof h);
    const dtMeshTile* there[8];
    const int n = nav.getTilesAt(h.x, h.y, there, 8);
    std::vector<dtTileRef> gone;
    for (int i = 0; i < n; ++i) gone.push_back(nav.getTileRef(there[i]));
    for (const auto ref : gone) {
        const auto* previous = nav.getTileByRef(ref);
        const size_t old_bytes = previous ? static_cast<size_t>(previous->dataSize) : 0;
        if (dtStatusFailed(nav.removeTile(ref, nullptr, nullptr))) continue;
        --meshes_[agent]->tiles;
        // A tile belongs to the chunk containing its low corner. Only that spatial cell can hold its ref;
        // scanning every virtual chunk for each town tile made overlay updates scale with the whole map.
        const double x = set.orig[0] + static_cast<double>(h.x) * set.tile_width[agent] + 1;
        const double y = set.orig[2] + static_cast<double>(h.y) * set.tile_width[agent] + 1;
        for (const size_t i : regions_in(x, y, x, y)) {
            auto& owner = set.regions[i];
            if (!std::erase(owner.refs[agent], ref)) continue;
            owner.bytes -= old_bytes;
            set.held_bytes -= old_bytes;
            refresh_region(i);
            break;
        }
    }
    auto* copy = static_cast<unsigned char*>(dtAlloc(static_cast<int>(size), DT_ALLOC_PERM));
    if (!copy) return 0;
    std::memcpy(copy, tile, size);
    dtTileRef ref = 0;
    if (dtStatusFailed(nav.addTile(copy, static_cast<int>(size), DT_TILE_FREE_DATA, 0, &ref))) {
        dtFree(copy);
        return 0;
    }
    set.regions[region].refs[agent].push_back(ref);
    set.regions[region].bytes += size;
    set.held_bytes += size;
    ++meshes_[agent]->tiles;
    refresh_region(region);
    return 1;
}

size_t NavMesh::put_back(size_t region, const std::vector<std::tuple<size_t, int, int>>& places) const {
    if (places.empty()) return 0;
    if (set_->regions[region].index) {
        set_->regions[region].cost_known = false;
        let_go(region);
        return places.size();   // restored by the next worker read, with no whole-file IO here
    }
    std::vector<FileTile> tiles;
    const auto& r = set_->regions[region];
    if (auto why = read_file_tiles(r.file, set_->orig, set_->tile_width, meshes_.size(), tiles); !why.empty())
        spdlog::warn("[Movement] Navmesh region {}: its own tiles not put back: {}", r.id, why);
    size_t laid = 0;
    for (const auto& t : tiles)
        if (std::find(places.begin(), places.end(), std::make_tuple(t.agent, t.tx, t.ty)) != places.end())
            laid += lay_tile(region, t.agent, t.data, t.size);
    free_tiles(tiles);
    return laid;
}

size_t NavMesh::lay_overlays(size_t region) const {
    if (set_->regions[region].index) return 0;   // the worker already merged the chunk's overlays
    size_t laid = 0;
    for (const auto& [key, overlay] : set_->overlays) {
        std::set<size_t> files;
        for (const auto& [place, file] : overlay.places)
            if (region_of_tile(std::get<0>(place), std::get<1>(place), std::get<2>(place)) == region) files.insert(file);
        for (const size_t f : files) {
            std::vector<FileTile> tiles;
            if (auto why = read_file_tiles(overlay.files[f], set_->orig, set_->tile_width, meshes_.size(), tiles);
                !why.empty())
                spdlog::warn("[Movement] Navmesh {}: {} not read: {}", key, overlay.files[f].string(), why);
            for (const auto& t : tiles) {
                const auto it = overlay.places.find({t.agent, t.tx, t.ty});
                if (it != overlay.places.end() && it->second == f && region_of_tile(t.agent, t.tx, t.ty) == region)
                    laid += lay_tile(region, t.agent, t.data, t.size);
            }
            free_tiles(tiles);
        }
    }
    return laid;
}

bool NavMesh::overlay(const std::string& key, const std::vector<std::filesystem::path>& files, size_t* laid) {
    if (laid) *laid = 0;
    if (!set_ || meshes_.empty()) return false;
    Set& set = *set_;
    std::vector<std::vector<FileTile>> read(files.size());
    std::map<std::tuple<size_t, int, int>, size_t> places;
    Set::Overlay next;
    next.files = files;
    for (size_t f = 0; f < files.size(); ++f) {
        if (auto why = read_file_tiles(files[f], set.orig, set.tile_width, meshes_.size(), read[f]); !why.empty()) {
            spdlog::warn("[Movement] Navmesh {}: {} not laid: {}", key, files[f].string(), why);
            for (auto& r : read) free_tiles(r);
            return false;
        }
        next.indexes.push_back(index_region(files[f]));
        for (const auto& t : read[f]) {
            places[{t.agent, t.tx, t.ty}] = f;
            next.bytes += t.size;
            ++next.tiles[t.agent];
        }
    }
    const auto old = set.overlays.find(key);
    const auto before = old != set.overlays.end() ? old->second.places : decltype(places){};
    const bool changed_area = !before.empty() || !places.empty();
    std::map<size_t, std::set<size_t>> region_files;
    for (const auto& [place, file] : places) {
        const auto r = region_of_tile(std::get<0>(place), std::get<1>(place), std::get<2>(place));
        if (r && set.regions[*r].index) region_files[*r].insert(file);
    }
    for (const auto& [region, wanted] : region_files)
        for (const size_t f : wanted) next.region_indexes[region].push_back(next.indexes[f]);
    size_t count = 0;
    std::set<size_t> reload;
    const auto invalidate = [&](const auto& list) {
        for (const auto& [place, file] : list) {
            const auto r = region_of_tile(std::get<0>(place), std::get<1>(place), std::get<2>(place));
            if (!r || !set.regions[*r].index) continue;
            auto& chunk = set.regions[*r];
            chunk.cost_known = false;
            if (chunk.loaded || chunk.reserved) reload.insert(*r);
        }
    };
    invalidate(before);
    invalidate(places);
    for (const size_t r : reload) {
        count += set.regions[r].refs[0].size() + set.regions[r].refs[1].size();
        let_go(r);
    }
    for (size_t f = 0; f < files.size(); ++f)
        for (const auto& t : read[f]) {
            if (places[{t.agent, t.tx, t.ty}] != f) continue;
            const auto r = region_of_tile(t.agent, t.tx, t.ty);
            if (r && set.regions[*r].loaded && !set.regions[*r].index)
                count += lay_tile(*r, t.agent, t.data, t.size);
        }
    for (auto& r : read) free_tiles(r);
    // The world's own tiles back where the old list had tiles and the new one has none, in each region held.
    std::map<size_t, std::vector<std::tuple<size_t, int, int>>> back;
    for (const auto& [place, file] : before) {
        if (places.count(place)) continue;
        const auto r = region_of_tile(std::get<0>(place), std::get<1>(place), std::get<2>(place));
        if (r && set.regions[*r].loaded && !set.regions[*r].index) back[*r].push_back(place);
    }
    for (const auto& [r, list] : back) count += put_back(r, list);
    if (files.empty())
        set.overlays.erase(key);
    else {
        next.places = std::move(places);
        set.overlays[key] = std::move(next);
    }
    ++set.overlay_version;
    // A course may still have corners from a chunk that has since been evicted. The stage change must invalidate
    // that plan even if none of this town's chunks happen to be resident at the moment.
    if (count || !reload.empty() || changed_area) ++changes_;
    if (laid) *laid = count;
    return true;
}

bool NavMesh::need_around(Point p) const {
    if (!valid_query_point(p)) return false;
    return read_area(p.x - kExtents[0], p.y - kExtents[2], p.x + kExtents[0], p.y + kExtents[2]);
}

bool NavMesh::valid_query_point(Point p) const {
    // SandalCore e3c67e90248481a8e7f7bd0c7464e8de637c25cf, area_nav.cpp:419-420 and
    // test_worldd_nav_window.cpp:349-361: invalid interests never enter grid casts or path queries.
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || meshes_.empty() ||
        std::abs(p.x) > std::numeric_limits<float>::max() / 2 ||
        std::abs(p.y) > std::numeric_limits<float>::max() / 2 ||
        std::abs(p.z) > std::numeric_limits<float>::max() / 2) return false;
    for (const auto& mesh : meshes_) {
        const auto& grid = *mesh->nav->getParams();
        const float tx = (static_cast<float>(p.x) - grid.orig[0]) / grid.tileWidth;
        const float ty = (static_cast<float>(p.y) - grid.orig[2]) / grid.tileHeight;
        // Detour converts through float before its int cast. Checking only the double can let rounding reach
        // 2^31; keep both float rounding and neighboring query cells well inside the integer range.
        constexpr float kQueryTileLimit = static_cast<float>(std::numeric_limits<int>::max() / 2);
        if (!std::isfinite(tx) || !std::isfinite(ty) || std::abs(tx) >= kQueryTileLimit ||
            std::abs(ty) >= kQueryTileLimit) return false;
    }
    return true;
}

bool NavMesh::empty() const { return set_ ? meshes_.empty() : tiles() == 0; }

size_t NavMesh::tiles() const {
    size_t n = 0;
    for (const auto& m : meshes_) n += m->tiles;
    return n;
}

size_t NavMesh::regions() const { return set_ ? set_->regions.size() : 0; }
size_t NavMesh::regions_loaded() const { return set_ ? set_->loaded : 0; }

const NavMesh::Mesh* NavMesh::mesh(Agent agent) const {
    const auto i = static_cast<size_t>(agent);
    if (i < meshes_.size() && meshes_[i]->tiles) return meshes_[i].get();
    // A file with one agent answers for both: better a path a large body
    // squeezes along than none.
    return meshes_.empty() || !meshes_[0]->tiles ? nullptr : meshes_[0].get();
}

bool NavMesh::path_ready(Point from, Point to) const {
    if (!valid_query_point(from) || !valid_query_point(to)) return false;
    if (set_) {
        // Every region between the two ends, unless they lie far apart: then only the ends' own (a way through
        // regions not held ends short, at the nearest point, as a way to a roof does).
        const double span = std::max(std::abs(to.x - from.x), std::abs(to.y - from.y));
        if (span < 400000 && !read_area(std::min(from.x, to.x) - kExtents[0], std::min(from.y, to.y) - kExtents[2],
                                       std::max(from.x, to.x) + kExtents[0], std::max(from.y, to.y) + kExtents[2])) return false;
        return need_around(from) && need_around(to);
    }
    return true;
}

std::optional<std::vector<NavMesh::Point>> NavMesh::path(Point from, Point to, Agent agent) const {
    if (!path_ready(from, to)) return std::nullopt;
    const Mesh* m = mesh(agent);
    if (!m) return std::nullopt;
    ++counters_.paths;
    const auto started = std::chrono::steady_clock::now();
    struct Timed {
        Counters& counters;
        std::chrono::steady_clock::time_point started;
        ~Timed() {
            counters.path_ns += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count());
        }
    } timed{counters_, started};
    dtQueryFilter filter;
    filter.setIncludeFlags(kFlagWalk);
    float a[3], b[3], start[3], end[3];
    to_detour(from, a);
    to_detour(to, b);
    dtPolyRef start_ref = 0, end_ref = 0;
    if (dtStatusFailed(m->query->findNearestPoly(a, kExtents, &filter, &start_ref, start)) || !start_ref) return std::nullopt;
    if (dtStatusFailed(m->query->findNearestPoly(b, kExtents, &filter, &end_ref, end)) || !end_ref) return std::nullopt;
    std::vector<dtPolyRef> polys(kMaxPolys);
    int count = 0;
    if (dtStatusFailed(m->query->findPath(start_ref, end_ref, start, end, &filter, polys.data(), &count, kMaxPolys)) ||
        count == 0)
        return std::nullopt;
    // A partial path ends on the polygon nearest the goal: walk to the point
    // of it nearest the goal, not to the goal through a wall.
    if (polys[count - 1] != end_ref) {
        bool over = false;
        if (dtStatusFailed(m->query->closestPointOnPoly(polys[count - 1], end, end, &over))) return std::nullopt;
    }
    std::vector<float> corners(kMaxPolys * 3);
    int corner_count = 0;
    if (dtStatusFailed(m->query->findStraightPath(start, end, polys.data(), count, corners.data(), nullptr, nullptr,
                                                  &corner_count, kMaxPolys)) ||
        corner_count == 0)
        return std::nullopt;
    std::vector<Point> out;
    out.reserve(corner_count);
    for (int i = 0; i < corner_count; ++i) out.push_back(from_detour(&corners[i * 3]));
    return out;
}

std::optional<bool> NavMesh::reaches(Point from, Point to, Agent agent, size_t most_polys) const {
    if (!valid_query_point(from) || !valid_query_point(to)) return std::nullopt;
    if (set_) {
        if (!read_area(std::min(from.x, to.x) - kExtents[0], std::min(from.y, to.y) - kExtents[2],
                       std::max(from.x, to.x) + kExtents[0], std::max(from.y, to.y) + kExtents[2])) return std::nullopt;
    }
    const Mesh* m = mesh(agent);
    if (!m) return std::nullopt;
    dtQueryFilter filter;
    filter.setIncludeFlags(kFlagWalk);
    float a[3], b[3], near_a[3], near_b[3];
    to_detour(from, a);
    to_detour(to, b);
    dtPolyRef start = 0, goal = 0;
    if (dtStatusFailed(m->query->findNearestPoly(a, kExtents, &filter, &start, near_a)) || !start) return std::nullopt;
    if (dtStatusFailed(m->query->findNearestPoly(b, kExtents, &filter, &goal, near_b)) || !goal) return std::nullopt;
    // Every walking polygon a link leads to from one reached, breadth first, until the goal's or `most_polys`.
    std::set<dtPolyRef> seen{start};
    std::vector<dtPolyRef> todo{start};
    for (size_t i = 0; i < todo.size(); ++i) {
        if (todo[i] == goal) return true;
        if (seen.size() >= most_polys) return std::nullopt;
        const dtMeshTile* tile = nullptr;
        const dtPoly* poly = nullptr;
        if (dtStatusFailed(m->nav->getTileAndPolyByRef(todo[i], &tile, &poly))) continue;
        for (unsigned int l = poly->firstLink; l != DT_NULL_LINK; l = tile->links[l].next) {
            const dtPolyRef next = tile->links[l].ref;
            if (!next || seen.count(next)) continue;
            const dtMeshTile* next_tile = nullptr;
            const dtPoly* next_poly = nullptr;
            if (dtStatusFailed(m->nav->getTileAndPolyByRef(next, &next_tile, &next_poly)) ||
                !(next_poly->flags & kFlagWalk))
                continue;
            seen.insert(next);
            todo.push_back(next);
        }
    }
    return false;
}

std::optional<double> NavMesh::floor(double x, double y, double near_z, Agent agent) const {
    if (!need_around({x, y, near_z})) return std::nullopt;
    const Mesh* m = mesh(agent);
    if (!m) return std::nullopt;
    dtQueryFilter filter;
    float p[3], nearest[3];
    to_detour({x, y, near_z}, p);
    // Sideways only a little: the floor *under* (x, y), not a floor beside it.
    const float extents[3] = {50.f, kExtents[1], 50.f};
    dtPolyRef ref = 0;
    if (dtStatusFailed(m->query->findNearestPoly(p, extents, &filter, &ref, nearest)) || !ref) return std::nullopt;
    float height = 0;
    if (dtStatusFailed(m->query->getPolyHeight(ref, p, &height))) return static_cast<double>(nearest[1]);
    return static_cast<double>(height);
}

std::vector<double> NavMesh::floors(double x, double y, double near_z, double span_cm, Agent agent) const {
    if (!std::isfinite(span_cm) || span_cm < 0 || span_cm > std::numeric_limits<float>::max() / 2) return {};
    if (!need_around({x, y, near_z})) return {};
    std::vector<double> out;
    const Mesh* m = mesh(agent);
    if (!m) return out;
    dtQueryFilter filter;
    float p[3];
    to_detour({x, y, near_z}, p);
    // Sideways only a little, as `floor`: a body's radius off a wall the
    // mesh stops short of it, and a point there still has that floor.
    constexpr float kSide = 50.f;
    const float extents[3] = {kSide, static_cast<float>(span_cm), kSide};
    dtPolyRef refs[128];
    int count = 0;
    if (dtStatusFailed(m->query->queryPolygons(p, extents, &filter, refs, &count, 128))) return out;
    for (int i = 0; i < count; ++i) {
        float closest[3];
        bool over = false;
        if (dtStatusFailed(m->query->closestPointOnPoly(refs[i], p, closest, &over))) continue;
        if (std::hypot(closest[0] - p[0], closest[2] - p[2]) <= kSide) out.push_back(closest[1]);
    }
    std::sort(out.begin(), out.end());
    // Neighbouring polygons share an edge: one floor, not two.
    out.erase(std::unique(out.begin(), out.end(), [](double a, double b) { return std::abs(a - b) < 20; }), out.end());
    return out;
}

bool NavMesh::covers(double x, double y, Agent agent) const {
    if (!valid_query_point({x, y, 0})) return false;
    if (!read_area(x, y, x, y)) return false;
    // A set covers its regions' rectangles whole: the deep sea in one has no tile (no floor there), and a walker asked
    // to go there finds no way rather than walking straight out to sea.
    if (set_) {
        for (const size_t i : regions_in(x, y, x, y)) {
            const auto& region = set_->regions[i];
            if (x >= region.rect[0] && x < region.rect[2] && y >= region.rect[1] && y < region.rect[3])
                return region.loaded;
        }
        return false;
    }
    const Mesh* m = mesh(agent);
    if (!m) return false;
    float p[3];
    to_detour({x, y, 0}, p);
    int tx = 0, ty = 0;
    m->nav->calcTileLoc(p, &tx, &ty);
    const dtMeshTile* tiles[8];
    return m->nav->getTilesAt(tx, ty, tiles, 8) > 0;
}

std::optional<bool> NavMesh::water_near(Point at, double radius_cm, double span_cm, Agent agent) const {
    constexpr double kLargest = std::numeric_limits<float>::max() / 2;
    if (!std::isfinite(radius_cm) || !std::isfinite(span_cm) || radius_cm < 0 || span_cm < 0 || radius_cm > kLargest ||
        span_cm > kLargest || !valid_query_point(at))
        return std::nullopt;
    if (!read_area(at.x - radius_cm, at.y - radius_cm, at.x + radius_cm, at.y + radius_cm)) return std::nullopt;
    // Outside what it `covers` it cannot say (a file: no tile there). A set covers its regions whole: no tile is dry.
    if (!covers(at.x, at.y, agent)) return std::nullopt;
    const Mesh* m = mesh(agent);
    if (!m) return std::nullopt;
    dtQueryFilter filter;
    filter.setIncludeFlags(kFlagWater);
    float p[3];
    to_detour(at, p);
    const float extents[3] = {static_cast<float>(radius_cm), static_cast<float>(span_cm), static_cast<float>(radius_cm)};
    dtPolyRef refs[128];
    int count = 0;
    if (dtStatusFailed(m->query->queryPolygons(p, extents, &filter, refs, &count, 128))) return std::nullopt;
    for (int i = 0; i < count; ++i) {
        float closest[3];
        bool over = false;
        if (dtStatusFailed(m->query->closestPointOnPoly(refs[i], p, closest, &over))) continue;
        if (std::hypot(closest[0] - p[0], closest[2] - p[2]) <= radius_cm) return true;
    }
    return false;
}

std::vector<std::vector<NavMesh::Point>> NavMesh::polygons(Agent agent, bool water) const {
    std::vector<std::vector<Point>> out;
    const Mesh* m = mesh(agent);
    if (!m) return out;
    const dtNavMesh& nav = *m->nav;
    for (int t = 0; t < nav.getMaxTiles(); ++t) {
        const dtMeshTile* tile = nav.getTile(t);
        if (!tile || !tile->header) continue;
        for (int p = 0; p < tile->header->polyCount; ++p) {
            const dtPoly& poly = tile->polys[p];
            // No flags: an island nothing walks to (aoc_navbuild --islands), which no walker's question finds either.
            if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION || !(poly.flags & (water ? kFlagWater : kFlagWalk))) continue;
            std::vector<Point> corners;
            for (int v = 0; v < poly.vertCount; ++v) corners.push_back(from_detour(&tile->verts[poly.verts[v] * 3]));
            out.push_back(std::move(corners));
        }
    }
    return out;
}

bool NavMesh::near_mesh(Point at, Agent agent) const {
    if (!need_around(at)) return false;
    const Mesh* m = mesh(agent);
    if (!m) return false;
    dtQueryFilter filter;
    filter.setIncludeFlags(kFlagWalk);
    float p[3], nearest[3];
    to_detour(at, p);
    dtPolyRef ref = 0;
    return dtStatusSucceed(m->query->findNearestPoly(p, kExtents, &filter, &ref, nearest)) && ref;
}

std::optional<NavMesh::Point> NavMesh::nearest_walk(Point at, double across_cm, Agent agent) const {
    if (!std::isfinite(across_cm) || across_cm <= 0 || across_cm > std::numeric_limits<float>::max() / 2 ||
        !valid_query_point(at) || !read_area(at.x - across_cm, at.y - across_cm, at.x + across_cm, at.y + across_cm))
        return std::nullopt;
    const Mesh* m = mesh(agent);
    if (!m) return std::nullopt;
    dtQueryFilter filter;
    filter.setIncludeFlags(kFlagWalk);
    const float extents[3] = {static_cast<float>(across_cm), kExtents[1], static_cast<float>(across_cm)};
    float p[3], nearest[3];
    to_detour(at, p);
    dtPolyRef ref = 0;
    if (dtStatusFailed(m->query->findNearestPoly(p, extents, &filter, &ref, nearest)) || !ref) return std::nullopt;
    const auto found = from_detour(nearest);
    if (std::hypot(found.x - at.x, found.y - at.y) > across_cm) return std::nullopt;   // a corner of the box
    return found;
}

std::optional<NavMesh::Ray> NavMesh::raycast(Point from, Point to, Agent agent) const {
    if (!valid_query_point(from) || !valid_query_point(to)) return std::nullopt;
    if (!read_area(std::min(from.x, to.x) - kExtents[0], std::min(from.y, to.y) - kExtents[2],
                   std::max(from.x, to.x) + kExtents[0], std::max(from.y, to.y) + kExtents[2])) return std::nullopt;
    const Mesh* m = mesh(agent);
    if (!m) return std::nullopt;
    ++counters_.raycasts;
    dtQueryFilter filter;   // every flag: a floor under water is still a floor to see across
    float a[3], b[3], start[3];
    to_detour(from, a);
    to_detour(to, b);
    dtPolyRef start_ref = 0;
    if (dtStatusFailed(m->query->findNearestPoly(a, kExtents, &filter, &start_ref, start)) || !start_ref)
        return std::nullopt;
    float t = 0, normal[3];
    dtPolyRef polys[256];
    int count = 0;
    // A path longer than the buffer only stops being recorded; the ray goes on.
    if (dtStatusFailed(m->query->raycast(start_ref, start, b, &filter, &t, normal, polys, &count, 256)))
        return std::nullopt;
    Ray ray;
    ray.share = t > 1.f ? 1.0 : static_cast<double>(t);
    ray.at = {start[0] + (b[0] - start[0]) * ray.share, start[2] + (b[2] - start[2]) * ray.share,
              static_cast<double>(start[1])};
    return ray;
}

}  // namespace aoc::world
