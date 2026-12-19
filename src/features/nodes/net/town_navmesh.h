#pragma once
// Applies per-town stage and plot navmesh overlays (`world/nav_towns.h`) onto
// the server's `NavMesh` via `NavMesh::overlay()` whenever a node's layout
// changes (startup, `!nodelevel`, mayor plot build/demolish).
#include "world/nav_mesh.h"
#include "world/nav_towns.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace aoc::net {

class TownNavmesh {
public:
    /// Loads `<nav_dir>/towns/index.json` if present. Missing folder is normal
    /// (leaves empty, no warning); malformed pack logs a warning and stays empty.
    void load(const std::filesystem::path& nav_dir);

    bool empty() const { return towns_.empty(); }
    size_t size() const { return towns_.size(); }

    /// Chooses and lays overlay tiles for `node_guid` onto `nav`. Returns true
    /// when an overlay update was applied.
    bool apply(aoc::world::NavMesh& nav, int64_t node_guid, const std::string& node_name, uint8_t level,
               const std::vector<aoc::protocol::emit::NodeLayoutItem>& items) const;

private:
    aoc::world::NavTowns towns_;
};

}  // namespace aoc::net
