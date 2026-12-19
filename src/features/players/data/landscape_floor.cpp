#include "features/players/data/landscape_floor.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <fstream>
#include <stdexcept>

namespace aoc::players {

namespace {

// The cell chain of retail's own sample, walking_running pkt 354 (docs/remote-players.md, "The floor base"):
//   LandscapeHeightfieldCollisionComponent_10338 <- LandscapeStreamingProxy_F031I1MYMUUQ78ZGOAN3J2L1U_1_9_24_0
//     <- PersistentLevel <- Verra_World_Master <- /Game/Levels/Verra_World_Master/Verra_World_Master/_Generated_/9V8R...
// The proxy is named by its OBJECT name (the table's `proxy`), the world is Verra_World_Master for every cell, and the
// package is the cell's own.
constexpr const char* kWorld = "Verra_World_Master";

aoc::world::ObjectChain cell_chain(const std::string& component, const std::string& proxy, const std::string& package) {
    return {{{component, LandscapeFloor::kComponentChecksum}, {proxy, LandscapeFloor::kActorChecksum},
             {"PersistentLevel", 0}, {kWorld, 0}, {package, 0}}};
}

}  // namespace

LandscapeFloor LandscapeFloor::load(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) throw std::runtime_error("landscape floor table not found: " + file.string());
    const auto document = nlohmann::json::parse(in, nullptr, /*allow_exceptions=*/false);
    if (document.is_discarded() || !document.contains("landscape") || !document.contains("proxies"))
        throw std::runtime_error("not a landscape floor table: " + file.string());
    const auto& landscape = document["landscape"];
    LandscapeFloor floor;
    floor.origin_x_ = landscape.at("origin").at(0).get<double>();
    floor.origin_y_ = landscape.at("origin").at(1).get<double>();
    floor.scale_x_ = landscape.at("scale").at(0).get<double>();
    floor.scale_y_ = landscape.at("scale").at(1).get<double>();
    if (landscape.at("component_quads").get<int>() != kComponentQuads || !(floor.scale_x_ > 0) || !(floor.scale_y_ > 0))
        throw std::runtime_error("landscape floor table: not a 510-quad landscape");

    struct Placed { int cx, cy; const Entry* entry; };
    std::vector<Placed> placed;
    int max_x = 0, max_y = 0;
    for (const auto& proxy : document["proxies"]) {
        const auto& name = proxy.at("proxy").get_ref<const std::string&>();
        const auto& package = proxy.at("package").get_ref<const std::string&>();
        for (const auto& component : proxy.at("components")) {
            if (component.at("kind").get<std::string>() != "heightfield") { ++floor.mesh_skipped_; continue; }
            const int base_x = component.at("base").at(0).get<int>(), base_y = component.at("base").at(1).get<int>();
            if (base_x < 0 || base_y < 0 || base_x % kComponentQuads || base_y % kComponentQuads)
                throw std::runtime_error("landscape floor table: a section base is not on the component grid");
            const auto& label = component.at("collision").get_ref<const std::string&>();
            floor.entries_.push_back({cell_chain(label, name, package), label, false});
            placed.push_back({base_x / kComponentQuads, base_y / kComponentQuads, &floor.entries_.back()});
            max_x = std::max(max_x, placed.back().cx);
            max_y = std::max(max_y, placed.back().cy);
        }
    }
    floor.width_ = max_x + 1;
    floor.height_ = max_y + 1;
    floor.grid_.assign(static_cast<size_t>(floor.width_) * floor.height_, nullptr);
    for (const auto& one : placed) floor.grid_[static_cast<size_t>(one.cy) * floor.width_ + one.cx] = one.entry;
    return floor;
}

bool LandscapeFloor::add_interim_node(const aoc::world::CityNodeRecord& record) {
    if (record.guid != kKalTorhumGuid || !(record.radius > 0)) return false;
    // Revive Home pkt 499 and 667 (docs/game/re/other-player-opens.json): every link exported with flags 7, checksums as
    // the pattern above.
    entries_.push_back({{{{"LandscapeHeightfieldCollisionComponent_151", kComponentChecksum},
                          {"Landscape_1", kActorChecksum},
                          {"PersistentLevel", 0},
                          {"NA_Landscape_Coastal_Flat_A_Anvils", 0},
                          {"/Game/ENV/Nodes/Nodes_Master/Node_Sublevels/Landscape_Platforms/Layout_Coastal_Flat_A/"
                           "NA_Landscape_Coastal_Flat_A_Anvils_-4463308899691471767_0_9_-4464432362455897067_2_0", 0}}},
                        "LandscapeHeightfieldCollisionComponent_151", true});
    circles_.push_back({record.location[0], record.location[1], record.radius, &entries_.back()});
    return true;
}

const LandscapeFloor::Entry* LandscapeFloor::floor_at(double x_cm, double y_cm) const {
    for (const auto& circle : circles_) {
        const double dx = x_cm - circle.x, dy = y_cm - circle.y;
        if (dx * dx + dy * dy <= circle.radius * circle.radius) return circle.entry;
    }
    // A quad is scale cm; a component 510 of them. Floor, not truncation: a point west or south of the origin is a
    // negative component, off the grid.
    const double qx = std::floor((x_cm - origin_x_) / scale_x_), qy = std::floor((y_cm - origin_y_) / scale_y_);
    if (!std::isfinite(qx) || !std::isfinite(qy) || qx < 0 || qy < 0) return nullptr;
    const auto cx = static_cast<long long>(qx / kComponentQuads), cy = static_cast<long long>(qy / kComponentQuads);
    if (cx >= width_ || cy >= height_) return nullptr;
    return grid_[static_cast<size_t>(cy) * width_ + cx];
}

}  // namespace aoc::players
