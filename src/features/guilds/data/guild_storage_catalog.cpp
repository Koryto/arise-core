#include "features/guilds/data/guild_storage_catalog.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace aoc::guilds {

namespace {
using Json = nlohmann::json;
uint64_t id(const Json& text) { return std::stoull(text.get<std::string>(), nullptr, 16); }
}  // namespace

GuildStorageCatalog GuildStorageCatalog::load(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path);
    std::stringstream text;
    text << file.rdbuf();
    return from_json(text.str());
}

GuildStorageCatalog GuildStorageCatalog::from_json(const std::string& text) {
    const auto doc = Json::parse(text);
    if (doc.at("schema").get<std::string>() != "guild-storage/1") throw std::runtime_error("guild-storage: unknown schema");
    const auto chunk = id(doc.at("item_chunk").at("id"));
    const auto chunk_slots = doc.at("item_chunk").at("slots").get<uint32_t>();
    const auto tab = id(doc.at("material_tab").at("id"));
    std::map<uint64_t, std::pair<uint32_t, uint32_t>> grids;
    for (const auto& def : doc.at("storage_defs")) grids[id(def.at("id"))] = {def.at("columns").get<uint32_t>(), def.at("rows").get<uint32_t>()};
    GuildStorageCatalog catalog;
    for (const auto& n : doc.at("nodes")) {
        const auto grid = grids.find(id(n.at("storage_def")));
        if (grid == grids.end()) throw std::runtime_error("guild-storage: a node names a storage def that is not listed");
        GuildStorageLayout layout;
        layout.node = id(n.at("id"));
        layout.item_chunk = chunk;
        layout.chunk_slots = chunk_slots;
        layout.material_tab = tab;
        layout.tab_columns = grid->second.first;
        layout.tab_rows = grid->second.second;
        catalog.nodes_[layout.node] = layout;
    }
    return catalog;
}

const GuildStorageLayout* GuildStorageCatalog::node(uint64_t id) const {
    const auto it = nodes_.find(id);
    return it == nodes_.end() ? nullptr : &it->second;
}

}  // namespace aoc::guilds
