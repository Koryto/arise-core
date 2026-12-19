#pragma once
// The floor under a standing body, as retail names it: the collision component the server's floor trace hits
// (docs/remote-players.md, "The floor base"). Retail opens and updates of another player carry it as
// ReplicatedBasedMovement.MovementBase (h28) with a BaseID counter (h23); without one the client puts the pawn in
// MOVE_Falling and it hovers.
//
// The table is design/landscape-floor.json, which `tools/pak --landscape-floor` cuts out of the game's World Partition
// cells: for each of the 534 proxies of the main landscape, its 2 x 2 collision components with their section bases and
// export names. (x, y) in world cm -> quad ((x - origin) / 100) -> component (510 quads each) -> the chain
// "<component> <- <proxy> <- PersistentLevel <- Verra_World_Master <- <cell package>" of retail's own sample (walking_running
// pkt 354, docs/remote-players.md R3). O(1), no allocation: every chain is built once at load.
//
// NOT every floor is a landscape component: a body on a bridge or a building stands on other geometry, and a node town's
// ground is a Landscape_Platforms level instance in the hole the town leaves in the main landscape. The caller gates the
// landscape by height (RemotePlayers); node towns come only from explicit retail samples (`add_interim_node`).
#include "world/city_node_catalog.h"
#include "world/object_chain.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <string>
#include <vector>

namespace aoc::players {

class LandscapeFloor {
public:
    struct Entry {
        aoc::world::ObjectChain chain;
        std::string label;   // the component's export name, for the log
        bool node_town = false;   // an interim node-town floor, not a cell of the main landscape
    };

    /// The checksums retail exports the links of a landscape chain under: in every capture, component links
    /// 0xb876932f, actor links (Landscape, LandscapeStreamingProxy) 0xac6f1251, levels, worlds and packages 0
    /// (Revive Home pkt 499 and 667, the same in 534/575/701/741/809/870: docs/game/re/other-player-opens.json export
    /// lists; docs/mounts.md:1386 for the component's, docs/plot-actors.md:537 for the actor class's).
    static constexpr uint32_t kComponentChecksum = 0xb876932f, kActorChecksum = 0xac6f1251;
    /// The component size and the proxy size in quads (design/landscape-floor.json `landscape`, docs/open-defects.md
    /// "A proxy covers 1020 x 1020 quads").
    static constexpr int kComponentQuads = 510;

    /// Reads the table; throws std::runtime_error when the file is missing or is not one. A mesh-collision component
    /// (one of 2,136: proxy 1_12_25 at section base (12240, 26010)) is not named: its class checksum is in no capture.
    static LandscapeFloor load(const std::filesystem::path& file);

    /// Kal Torhum's floor, for the whole of its circle (the record's location and radius), from retail's own export of it
    /// (Revive Home opens 499/667): component _151 under Landscape_1 in the Landscape_Platforms level instance. Any other
    /// record is ignored (returns false): a node town's level-instance suffix is not derivable, so no other town has one.
    // ponytail: INTERIM. The Landscape_Platforms instance has more components than _151 (retail pkt 278 names _136 under
    // the same Landscape_1), and the radius is the node's zone of influence, not the platform's extent: exact only for a
    // body standing on _151. Replace by a second table when one exists; evidence for _151 alone.
    bool add_interim_node(const aoc::world::CityNodeRecord& record);

    /// The floor at (x, y), or nullptr: off the grid, or in a proxy with no component there. An interim node circle wins
    /// over the grid underneath it.
    const Entry* floor_at(double x_cm, double y_cm) const;

    size_t size() const { return entries_.size(); }
    /// Components left out because they are mesh collision.
    size_t mesh_skipped() const { return mesh_skipped_; }
    /// Every entry of the grid, for a test of the table as a whole.
    const std::deque<Entry>& entries() const { return entries_; }

    /// Kal Torhum's record guid (design/city-nodes.json "Verra_ANV_KalTorhum").
    static constexpr int64_t kKalTorhumGuid = 0x5429e82cbafb002bLL;

private:
    struct Circle {
        double x = 0, y = 0, radius = 0;
        const Entry* entry = nullptr;
    };

    std::deque<Entry> entries_;   // stable addresses: the grid and the circles point into it
    double origin_x_ = 0, origin_y_ = 0, scale_x_ = 100, scale_y_ = 100;
    int width_ = 0, height_ = 0;                  // the component grid, in components
    std::vector<const Entry*> grid_;              // width_ * height_, row by row (y), nullptr where there is none
    std::vector<Circle> circles_;
    size_t mesh_skipped_ = 0;
};

}  // namespace aoc::players
