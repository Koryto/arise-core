// Holds the bodies for world/gathering/gatherable_ground.h; its file comment explains the thing.
#include "world/gathering/gatherable_ground.h"

#include "world/gathering/gathering.h"

#include <spdlog/spdlog.h>

#include <fstream>

namespace aoc::world {

uint64_t gatherable_replacement_def(const GatheringCatalog& gathering, uint64_t foliage_data_id,
                                    const std::function<bool(uint64_t)>& has_pid) {
    auto usable = [&](const GatherableActorDef& def) {
        return def.interaction_id != 0 && has_pid(def.id) && !def.name.starts_with("Test");
    };
    // By id, the lowest first, so the choice does not hang on the export's order.
    for (const auto& [id, def] : gathering.gatherable_actor_defs())
        if (def.foliage_data_id == foliage_data_id && usable(def)) return id;
    uint64_t best = 0;
    if (const auto* species = gathering.foliage_data(foliage_data_id))
        for (const auto* def : gathering.gatherable_actor_defs_by_name(species->name))
            if (usable(*def) && (best == 0 || def->id < best)) best = def->id;
    return best;
}

GatherableOffGround load_gatherable_off_ground(const std::filesystem::path& path) {
    GatherableOffGround out;
    std::ifstream input(path);
    nlohmann::json document;
    try {
        input >> document;
        for (const auto& cell : document.at("cells"))
            for (const auto& comp : cell.at("components")) {
                auto& entries = out[{cell.at("foliage_name").get<std::string>(), cell.at("foliage_name_number").get<int32_t>(),
                                     comp.value("uuid_name", std::string{"IntrepidGatherableFISMC"}),
                                     comp.at("uuid_number").get<int32_t>()}];
                // [key, "0x<def>", z]
                for (const auto& e : comp.at("held"))
                    entries.push_back({e.at(0).get<int32_t>(),
                                       GatheringCatalog::parse_id(e.at(1).get<std::string>()).value_or(0),
                                       e.at(2).get<double>()});
            }
    } catch (const std::exception& ex) {
        spdlog::warn("[Gathering] {} not read, no painted resource is held off the ground: {}", path.string(), ex.what());
        return {};
    }
    return out;
}

}  // namespace aoc::world
