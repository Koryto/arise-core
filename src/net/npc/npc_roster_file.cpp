// Holds the bodies moved out of npc_roster_file.h.
#include "net/npc/npc_roster_file.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::net {

LoadedNpcRoster load_npc_roster(const std::string& configured) {
    namespace fs = std::filesystem;
    std::vector<fs::path> paths;
    if (!configured.empty()) {
        paths.emplace_back(configured);
    } else {
        paths = {"config/npcs.json",
                 util::executable_directory() / "config/npcs.json",
                 "../../config/npcs.json"};
    }
    for (const auto& path : paths) {
        std::ifstream input(path);
        if (!input) continue;
        try {
            return {fs::absolute(path).lexically_normal(),
                    world::NpcRoster::from_json(nlohmann::json::parse(input))};
        } catch (const std::exception& error) {
            throw std::runtime_error("NPC roster " + path.string() + " rejected: " + error.what());
        }
    }
    throw std::runtime_error("Cannot open NPC roster " +
        (configured.empty() ? std::string{"config/npcs.json (working directory or beside server); use --npc-config"}
                            : configured));
}

}  // namespace aoc::net
