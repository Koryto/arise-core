#pragma once
// Per-town navmesh overlays at every stage and plot building state
// (`terrain/verra-nav/towns/index.json`, format "aoc-nav-towns/1"; docs/navmesh.md "Towns at every stage").
//
// Each town has a base file (every tile any stage changes from the world pack),
// per-stage files (only tiles differing from base), and optional per-plot-state
// patch files (only tiles differing from the stage default). `choose()` picks
// the ordered file list for a node's current level and `NodeLayoutItem` list,
// ready to hand directly to `NavMesh::overlay()`.
#include "features/nodes/wire/node_layout_codec.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace aoc::world {

/// Canonical per-plot asset-set key computed from a node's `NodeLayoutItem` list:
/// maps `plot_guid -> "guid1,guid2,..."` (sorted ascending asset_set GUIDs owned by
/// that plot; node-owned props where `owner == node_guid` are ignored).
std::map<int64_t, std::string> nav_town_plot_keys(
    int64_t node_guid, const std::vector<protocol::emit::NodeLayoutItem>& items);

class NavTowns {
public:
    static constexpr const char* kFormat = "aoc-nav-towns/1";

    struct Choice {
        std::string town_name;
        std::vector<std::filesystem::path> files;
        size_t plot_patches = 0;
        std::vector<std::string> missing_plot_states;
    };

    /// Reads `<dir>/index.json`. Missing folder returns empty with empty `problem()`;
    /// malformed or unknown format returns empty with `problem()` explaining why.
    static NavTowns load(const std::filesystem::path& dir);

    bool empty() const { return towns_.empty(); }
    size_t size() const { return towns_.size(); }
    const std::string& problem() const { return problem_; }
    const std::filesystem::path& directory() const { return dir_; }

    bool has(int64_t node_guid) const { return towns_.find(node_guid) != towns_.end(); }

    /// Ordered overlay files for `node_guid` at `level` with `items`.
    /// Empty `files` when this town is unknown or has no tiles at `level`.
    Choice choose(int64_t node_guid, uint8_t level,
                  const std::vector<protocol::emit::NodeLayoutItem>& items) const;

private:
    struct Stage {
        std::vector<std::string> files;
        std::map<int64_t, std::string> plot_keys;   // plot_guid -> default key at this stage
    };
    struct Town {
        std::string name;
        std::map<uint8_t, Stage> stages;
        // plot_guid -> (asset_set_key -> relative patch file path, or "" if identical to stage)
        std::map<int64_t, std::map<std::string, std::string>> plot_patches;
    };

    std::filesystem::path dir_;
    std::map<int64_t, Town> towns_;
    std::string problem_;
};

}  // namespace aoc::world
