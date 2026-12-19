#include "features/nodes/net/town_navmesh.h"

#include <spdlog/spdlog.h>

namespace aoc::net {

void TownNavmesh::load(const std::filesystem::path& nav_dir) {
    const auto towns_dir = nav_dir / "towns";
    towns_ = aoc::world::NavTowns::load(towns_dir);
    if (!towns_.empty()) {
        spdlog::info("[Movement] Navmesh: town tiles for {} towns in {}", towns_.size(), towns_dir.string());
    } else if (!towns_.problem().empty()) {
        spdlog::warn("[Movement] Navmesh town overlays at {} not read: {}", towns_dir.string(), towns_.problem());
    }
}

bool TownNavmesh::apply(aoc::world::NavMesh& nav, int64_t node_guid, const std::string& node_name, uint8_t level,
                        const std::vector<aoc::protocol::emit::NodeLayoutItem>& items) const {
    if (towns_.empty() || nav.empty() || !towns_.has(node_guid)) return false;
    const auto choice = towns_.choose(node_guid, level, items);
    const std::string key = choice.town_name.empty() ? node_name : choice.town_name;
    size_t laid = 0;
    const bool ok = nav.overlay(key, choice.files, &laid);
    if (ok) {
        spdlog::info("[Movement] Navmesh: {} -> stage {} ({} file(s), {} plot patch(es)), {} tiles changed in held regions",
                     key, static_cast<unsigned>(level), choice.files.size(), choice.plot_patches, laid);
    }
    if (!choice.missing_plot_states.empty()) {
        spdlog::info("[Movement] Navmesh: {} stage {} kept stage tiles for {} unpatched plot state(s)",
                     key, static_cast<unsigned>(level), choice.missing_plot_states.size());
    }
    return ok;
}

}  // namespace aoc::net
