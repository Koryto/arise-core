#pragma once
// Where a body can walk: a navmesh built offline (tools/navbuild) from the
// shapes the client collides with (tools/pak --collision) and the landscape
// heights, the way retail's server builds one at run time. The client ships
// no navmesh at all -- no Recast tile in any of its containers -- so this is
// our own, with retail's two agents (RecastNavMesh-Default: radius 35 cm,
// height 144 cm; -Default-Large: 200 cm, 400 cm; the main map's actors).
//
// The file is the game's data cut down, beside the runtime like the heights
// file, never in this repository. A missing or foreign file is an empty
// navmesh, which answers nothing: whoever asks keeps walking the way it did
// before (straight lines, footsteps).
//
// Coordinates are the game's: x, y on the ground, z up, centimetres. A path's
// points are on the navmesh's floor, not at a capsule's middle.
//
// Not safe from two threads at once (one Detour query object): the server
// asks only under `client_mu_`, as it does the terrain.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

class dtNavMesh;
class dtNavMeshQuery;

namespace aoc::world {

// Repairs missing Detour detail-triangle boundary marks before queries can
// visit a tile (docs/navmesh.md, "Detail boundaries"). False for malformed or
// unrepairable data; then no bytes change. The buffer uses native link width
// and Detour's aligned allocation (misaligned buffers are refused).
bool repair_nav_detail_boundaries(unsigned char* data, size_t size);

class NavMesh {
public:
    static constexpr char kMagic[9] = "AOCNAV01";
    /// 2: Detour tiles with 64-bit polygon references (third_party Detour,
    /// DT_POLYREF64). A version 1 file (32-bit) is still read: its tiles are
    /// widened as they load.
    static constexpr uint32_t kVersion = 2;
    /// `index.json`'s own `"format"` (docs/navmesh.md, "Regions"): the only
    /// set shape this loader reads. A different one is a pack this server
    /// cannot read yet, not a partial one -- the whole pack is skipped.
    static constexpr char kSetFormat[] = "aoc-nav-set/1";

    enum class Agent : uint8_t { Default = 0, Large = 1 };
    /// A polygon's flags (docs/navmesh.md, "Water"): a floor a body walks on, or a floor under water (a swim
    /// volume's, tools/pak --water). Neither: an island nothing walks to (aoc_navbuild --islands). `path` and
    /// `near_mesh` go by walking floors only, so a walker never plans across a lake or the sea; `floor` and
    /// `floors` answer for both (a body wading in a river still stands on its bed).
    static constexpr unsigned short kFlagWalk = 1;
    static constexpr unsigned short kFlagWater = 2;
    struct Point {
        double x = 0, y = 0, z = 0;
    };

    NavMesh();
    NavMesh(NavMesh&&) noexcept;
    NavMesh& operator=(NavMesh&&) noexcept;
    ~NavMesh();

    /// A navmesh file, or a set: a folder holding `index.json` and one file
    /// per region of the world (docs/navmesh.md, "Regions"), each region read
    /// the first time something asks about a point in it, and the regions
    /// asked about longest ago let go again when too many tiles are held.
    /// With region_tiles_per_side, streams small squares of tiles from the existing region files instead of
    /// loading each 2 km region whole. Zero preserves the offline loader. Four tiles is about 102 m in Verra;
    /// chosen so hundreds of occupied locations fit the live cache without loading their whole regions.
    static constexpr size_t kStreamTilesPerSide = 4;
    static NavMesh load(const std::filesystem::path& file_or_folder, size_t region_tiles_per_side = 0);
    /// The same from the file's bytes (what tools/navbuild writes).
    static NavMesh from_bytes(const std::vector<uint8_t>& bytes);

    bool empty() const;
    const std::string& problem() const { return problem_; }
    /// A set's own name and the client version it was built from
    /// (`index.json` `pack_name` / `client_version`, docs/navmesh.md): empty
    /// for a single `.bin` file or a set built before these were written.
    const std::string& pack_name() const { return pack_name_; }
    const std::string& pack_client_version() const { return pack_client_version_; }
    /// Tiles held now, over every agent: what the server says it loaded.
    size_t tiles() const;
    /// A set's regions, and how many of them are held now (0 and 0 for a file).
    size_t regions() const;
    size_t regions_loaded() const;

    /// A walkable way from `from` to `to`: its corners, the first at the floor
    /// under `from`, the last at the floor under `to` or, when `to` cannot be
    /// reached, the reachable point nearest it. Nothing when either end is
    /// off the navmesh (no tile there, or no floor within reach of it).
    std::optional<std::vector<Point>> path(Point from, Point to, Agent agent = Agent::Default) const;
    /// Prepares the regions a path needs; false while capacity or a pending read leaves any unavailable.
    /// A missing region is a fallback, not evidence that a target is unreachable.
    bool path_ready(Point from, Point to) const;

    /// Whether the walking floors join `from`'s polygon to `to`'s, link by link: what `path` answers without its
    /// search's limit (a way across a town of 100,000 polygons can run out of search nodes and end short though the
    /// floors join). Nothing when either end is off the navmesh, or after `most_polys` polygons without an answer.
    /// The regions between the ends are read first. An offline check's question (tools/navbuild/town_plan.cpp), not a
    /// walker's: it may visit every polygon of the regions.
    std::optional<bool> reaches(Point from, Point to, Agent agent = Agent::Default, size_t most_polys = 2000000) const;

    /// The navmesh floor under (x, y) nearest `near_z` (within 4 m above or
    /// below it): what a body standing there stands on -- a town's floor, a
    /// ruin's slab, the ground. Nothing where no tile or no floor is near.
    std::optional<double> floor(double x, double y, double near_z, Agent agent = Agent::Default) const;

    /// Every navmesh floor over (x, y) within `span_cm` above or below
    /// `near_z`, lowest first: a town's floor, the ground under it, a flat
    /// roof. What a click on a map that knows no height picks from.
    std::vector<double> floors(double x, double y, double near_z, double span_cm = 10000,
                               Agent agent = Agent::Default) const;

    /// Whether the file holds a tile over (x, y): inside the area it was
    /// built for. Outside it nobody asks it anything (the old walk). A set
    /// covers every point of its regions, tile or not (the deep sea has none).
    bool covers(double x, double y, Agent agent = Agent::Default) const;

    /// Whether a water floor (a polygon flagged kFlagWater: the floor under a swim volume, shallows included) lies
    /// within `radius_cm` of (x, y), seen from above, and within `span_cm` above or below `at.z`: what AFK fishing
    /// asks of the line ahead of a cast (world/fishing/fishing_water.h, docs/fishing.md "Where you can fish").
    /// Nothing when the navmesh cannot say: none loaded, the point's tiles not held yet, or a point it does not
    /// `covers` (a file: no tile there). A set covers its regions whole, so there a point with no tile -- the deep sea,
    /// which has no floor at all (docs/navmesh.md "Water") -- answers false.
    std::optional<bool> water_near(Point at, double radius_cm, double span_cm, Agent agent = Agent::Default) const;

    /// Whether a walkable polygon lies within `path`'s reach of `p` (3 m
    /// sideways, 4 m up or down): where `path` can start from.
    bool near_mesh(Point p, Agent agent = Agent::Default) const;

    /// The nearest point on a walking floor within `across_cm` of `p` sideways (4 m up or down): the bank a body
    /// standing in water deeper than a wade, where `near_mesh`'s 3 m finds none, walks out to (world/nav_chase.h
    /// `nav_wade_out`). Nothing when there is none that near, or the navmesh cannot say yet.
    std::optional<Point> nearest_walk(Point p, double across_cm, Agent agent = Agent::Default) const;

    /// How far the floor runs unbroken from the floor under `from` toward
    /// `to`, seen from above (Detour's `raycast`, along the polygons, walking
    /// and water floors both): `share` of the way, 1 when it runs the whole
    /// way, less where it stops at a wall, a rock, a building or a cliff's
    /// edge, and `at` the floor there (`at`'s z is `from`'s floor's).
    /// Nothing when `from` has no floor near.
    struct Ray {
        double share = 1;
        Point at;
    };
    std::optional<Ray> raycast(Point from, Point to, Agent agent = Agent::Default) const;

    /// What the server has asked of it, for whoever measures what it costs: path searches and the time they took, rays, and regions held when first asked about and the time that took. Only ever
    /// goes up.
    struct Counters {
        uint64_t paths = 0, path_ns = 0, raycasts = 0, region_reads = 0;
        // The time region reads stopped whoever asked: a whole read, or what was left of one read ahead.
        uint64_t region_ns = 0;
    };
    const Counters& counters() const { return counters_; }

    /// Every walkable polygon, its corners in order: what a map draws as
    /// floor (`aoc_navbuild --export`). With `water`, the water polygons instead.
    std::vector<std::vector<Point>> polygons(Agent agent = Agent::Default, bool water = false) const;

    /// A set's memory budget, including reservations for queued and staged reads. There is no region-count cap:
    /// twelve regions could churn even when the configured byte budget had room for every player's regions.
    /// Unused regions go first; when all remaining regions are active, new reads wait and queries use the usual
    /// missing-navmesh fallback. One oversized region may be held alone. See docs/navmesh.md, "Regions".
    /// What a file with no `config/creature-ai.json` navmesh.region_byte_budget_mb picks (GameServer::nav_mesh,
    /// net/game_server/npc_navmesh.inl); `set_region_byte_budget` overrides it.
    static constexpr size_t kDefaultRegionByteBudget = 512ull * 1024 * 1024;
    /// A set: overrides `kDefaultRegionByteBudget`. No-op for a file.
    void set_region_byte_budget(size_t bytes) const;
    /// A set's regions' own bytes held now (summed), what the byte budget above is measured against. 0 for a
    /// file, or a set with nothing held yet.
    size_t bytes_held() const;
    /// Whether a set holds the region `id` now: what the byte budget's eviction let go of, or
    /// kept, and what a region read ahead but not yet asked about has not reached either.
    bool region_held(const std::string& id) const;
    /// Marks every region intersecting the rectangle as current demand, including regions not loaded yet.
    /// Refreshes held regions without reading anything. Call for every player before end_touch_batch/unread,
    /// so admission never evicts somebody reached later in the same player pass.
    /// Required demand protects the actor close band; false marks an optional prefetch margin that may yield.
    void touch_held(double min_x, double min_y, double max_x, double max_y, bool required = true) const;
    /// Starts a new once-a-second player-demand batch. No-op for a file.
    void begin_touch_batch() const;
    /// Drops stale reservations and staged/partially installed reads after the full demand pass.
    void end_touch_batch() const;
    /// Lets go of every held region no touch has asked about in the last `batches` touch batches. The byte budget
    /// evicts only when it is full, so until then a set keeps everything anyone ever came near, long after they
    /// left. Unloads like any eviction (hold_ahead's slices for runtime chunks). A region held but never touched is
    /// left to the budget. Returns how many went; 0 for a file.
    size_t let_go_idle(uint64_t batches) const;
    /// True when all intersecting regions are ready. Offline sets read here; runtime chunks only record demand.
    bool read_area(double min_x, double min_y, double max_x, double max_y) const;
    /// A set's regions: id and rectangle (min x, min y, max x, max y).
    struct RegionInfo {
        std::string id;
        double rect[4] = {};
        bool held = false;
    };
    std::vector<RegionInfo> region_list() const;
    /// Original pack rectangles/IDs for the world map; held means at least one chunk is ready. Never reads tiles.
    std::vector<RegionInfo> source_region_list() const;

    /// A set's region read ahead of need (world/nav_read_ahead.h; docs/navmesh.md, "Read ahead"): the file read on a
    /// thread of its own (`read_region`, which touches no navmesh), handed in on the navmesh's own thread
    /// (`hand_in`), then installed in tick slices (`hold_ahead`). Queries on runtime chunks never finish a read
    /// or install a whole chunk synchronously. A region's first read used to stop whoever asked for the whole file.
    struct RegionRead;
    struct RegionIndex;
    struct RegionReadFree {
        void operator()(RegionRead* read) const;
    };
    using RegionReadPtr = std::unique_ptr<RegionRead, RegionReadFree>;
    /// What reading one region needs, copied out so another thread may read it.
    struct RegionFile {
        size_t region = 0;
        std::string id;
        std::filesystem::path file;
        float orig[3] = {};
        float tile_width[2] = {};
        size_t agents = 0;
        std::shared_ptr<RegionIndex> index;
        std::vector<std::shared_ptr<RegionIndex>> overlays;
        uint64_t overlay_version = 0;
        double rect[4] = {};
    };
    /// Shared file-offset index for streamed chunks. Built on the reader thread, once per original file.
    static std::shared_ptr<RegionIndex> index_region(const std::filesystem::path& file);
    /// Exact payload requirements when the index is already ready; never waits or starts IO.
    static bool indexed_region_cost(const RegionFile& file, size_t& bytes, size_t tiles[2]);
    /// Reserves space for unread demand before disk IO, including reads the worker has not accepted yet.
    /// Returns pending reservations too, so the worker receives a full snapshot each pass.
    std::vector<RegionFile> unread(double min_x, double min_y, double max_x, double max_y) const;
    /// Missing chunks used by actual navigation queries, ahead of the optional player prefetch margin.
    std::vector<RegionFile> unread_queries() const;
    /// Reads one region's file; any thread.
    static RegionReadPtr read_region(const RegionFile& file);
    /// Which region a read is of.
    static size_t region_of(const RegionRead& read);
    static uint64_t overlay_version_of(const RegionRead& read);
    /// Stages an admitted read for tick slices; stale generations and cancelled reservations are dropped.
    void hand_in(RegionReadPtr read) const;
    /// Regions read ahead and not held yet.
    size_t read_ahead() const;
    /// Chunks made unavailable whose Detour tiles or staged payloads still wait to be released. Memory and
    /// occupied table slots remain charged until each is freed.
    size_t unloading() const;
    /// Removes and installs at most `most_tiles` tiles across queued chunks under a shared 2 ms tick budget,
    /// checked after each Detour operation. Completed reads become held; larger work continues next tick.
    /// False when there was no work. Offline region eviction remains immediate.
    bool hold_ahead(size_t most_tiles) const;

    /// Every tile held, for the coverage report (aoc_navbuild --tiles).
    struct TileInfo {
        int tx = 0, ty = 0, polys = 0, verts = 0;
        size_t bytes = 0;
        double min[3] = {}, max[3] = {};   // game coordinates
    };
    std::vector<TileInfo> tile_list(Agent agent = Agent::Default) const;

    /// Every polygon edge lying on a tile's side (Detour links those to the
    /// next tile's) in tiles whose low corner is in the rectangle: where it
    /// is, which side (0 +x, 2 +y, 4 -x, 6 -y, Detour's), and whether it found
    /// a polygon across to link to. What the seam check compares.
    struct BorderEdge {
        Point a, b;
        int tx = 0, ty = 0, side = 0;
        bool linked = false;
    };
    std::vector<BorderEdge> border_edges(double min_x, double min_y, double max_x, double max_y,
                                         Agent agent = Agent::Default) const;
    /// Whether a tile is held at tile (tx, ty) of the grid.
    bool has_tile(int tx, int ty, Agent agent = Agent::Default) const;

    /// A set: lays the tiles of `files` (navmesh files built on the set's own grid, aoc_navbuild --grid; at one place
    /// a later file's tile wins over an earlier one's) over the world's own, under `key`: now in every region held, and
    /// in any region read later. A new list for the same key puts the world's own tiles back where the old list had
    /// tiles and the new one has none; an empty list takes the key's tiles away altogether. A town's tiles at its
    /// stage (world/nav_towns.h; docs/navmesh.md, "Towns at every stage"). False for a single file, which has no
    /// world's own tiles to put back, and when a file is not on the set's grid; how many tiles changed in `laid`.
    bool overlay(const std::string& key, const std::vector<std::filesystem::path>& files, size_t* laid = nullptr);
    /// Goes up when `overlay` changes an area, even if its chunks were evicted: a walker's cached plan from
    /// before is planned again (world/nav_course.h).
    uint64_t changes() const { return changes_; }

private:
    struct Mesh;
    struct Set;
    struct PumpBudget;
    const Mesh* mesh(Agent agent) const;
    bool valid_query_point(Point p) const;
    bool need_around(Point p) const;
    // A set's overlays: lays `tile` (Detour's own bytes, a copy taken) at its place in region `region`, after taking
    // away whatever tile is there now; and the world's own tiles of `region` at `places` put back.
    size_t lay_tile(size_t region, size_t agent, const unsigned char* tile, uint32_t size) const;
    size_t put_back(size_t region, const std::vector<std::tuple<size_t, int, int>>& places) const;
    size_t lay_overlays(size_t region) const;
    std::optional<size_t> region_of_tile(size_t agent, int tx, int ty) const;
    // A set's region: its tiles added (a read's, read now or ahead; `add_tiles` a slice at a time, true when all are
    // in), then held (`finish`: its towns' tiles laid over them); or let go again.
    bool add_tiles(RegionRead& read, uint64_t now, size_t most, PumpBudget* pump = nullptr) const;
    void finish(RegionRead& read) const;
    void hold(RegionRead& read, uint64_t now) const;
    bool reserve_region(size_t region, uint64_t now) const;
    bool room_for(size_t region, bool after_unloading = false) const;
    bool account_read(RegionRead& read, uint64_t now) const;
    void failed_read(const RegionRead& read) const;
    void refresh_region(size_t region) const;
    std::vector<size_t> regions_in(double min_x, double min_y, double max_x, double max_y) const;
    void let_go(size_t region) const;
    // Unused regions go first. With `incoming`, lower-priority demand or a strictly farther chunk of the same
    // priority may yield; equal-distance demand never swaps just because of player iteration order.
    std::optional<size_t> oldest_held(uint64_t now, bool skip_batch_touched = false,
                                     std::optional<size_t> incoming = std::nullopt) const;

    std::vector<std::unique_ptr<Mesh>> meshes_;   // by Agent
    std::unique_ptr<Set> set_;                    // a set's regions; none for a file
    std::string problem_;
    std::string pack_name_;
    std::string pack_client_version_;
    mutable Counters counters_;
    uint64_t changes_ = 0;
};

}  // namespace aoc::world
