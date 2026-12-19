#pragma once
// Which population instances do NOT snap to the ground -- design/population-snapping.json,
// design generator (docs/open-defects.md, "A GM goblin stands
// lower than the world's own").
//
// An FPopulationInstanceRecord carries SnappingRule (+0x61) and
// SpawnLocationType (+0x60) in its base struct
// (client type layout;
// enums :8891-8896 and :8950-8955). What the values do rests on their names
// and on the captured z of a SnapToGround vendor standing on the ground
// (config/monsters/populations/trading.json:298, docs/trading.md:548-549),
// not on a protocol-analyzed reader of the field: SnapToGround is read as "stands
// on the ground", ExactLocation as "stays where authored". The rest-height
// rule (world/standing_height.h) lowers a placement onto the heights file's
// ground, which is only meant for the first kind. The file lists the other
// kind, 2,794 of 16,899, keyed by the instance guid a
// placement carries as `source.population_guid`
// (`NpcPlacement::spawn_record`).
//
// A guid the file does not list snaps, and so does 0 (a placement that came
// from no instance: a GM's, a plot's). A missing file is an empty catalog,
// so every placement snaps -- the rule the server had before the file.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace aoc::world {

class PopulationSnappingCatalog {
public:
    static PopulationSnappingCatalog load(const std::filesystem::path& path) {
        PopulationSnappingCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        // Bound to a local: `.items()` on a temporary would iterate a destroyed object.
        const auto rows = document.value("rows", nlohmann::json::object());
        for (const auto& [guid, row] : rows.items()) {
            if (row.value("snapping", std::string{"SnapToGround"}) == "SnapToGround" &&
                row.value("location", std::string{"Land"}) == "Land")
                continue;
            catalog.not_snapping_.insert(std::stoull(guid));
        }
        return catalog;
    }

    size_t size() const { return not_snapping_.size(); }

    /// Whether the instance `instance` (`NpcPlacement::spawn_record`) is put
    /// on the ground: true for one the file does not list, and for 0.
    bool snaps_to_ground(uint64_t instance) const {
        return instance == 0 || not_snapping_.find(instance) == not_snapping_.end();
    }

private:
    std::unordered_set<uint64_t> not_snapping_;
};

}  // namespace aoc::world
