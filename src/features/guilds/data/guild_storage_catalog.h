#pragma once
// What a node's Guild Storage Clerk keeps for a guild, from design/guild-storage.json (design generator, from the live
// export of the client's design data, docs/guilds.md "Guild storage"): the guild's item chunk (WarehouseGuildStorageItemChunk_Default, 100 slots),
// its material tab (WarehouseGuildStorageMaterialTab_BaseStorage) and, per node, the grid of the node's guild storage def
// (WarehouseGuildStorageDef_Default 8 x 50, _StartingArea 12 x 50). No network and no database.
#include <cstdint>
#include <map>
#include <string>

namespace aoc::guilds {

/// What a guild has at one node.
struct GuildStorageLayout {
    uint64_t node = 0;
    uint64_t item_chunk = 0;       // the item chunk's record
    uint32_t chunk_slots = 0;      // MaximumItems of the 102
    uint64_t material_tab = 0;     // the material tab's record
    uint32_t tab_columns = 0, tab_rows = 0;
    uint32_t tab_slots() const { return tab_columns * tab_rows; }
};

class GuildStorageCatalog {
public:
    static GuildStorageCatalog load(const std::string& path);
    static GuildStorageCatalog from_json(const std::string& text);

    /// The layout at a city-node record; null for a node with no guild storage definition.
    const GuildStorageLayout* node(uint64_t id) const;
    size_t node_count() const { return nodes_.size(); }

private:
    std::map<uint64_t, GuildStorageLayout> nodes_;
};

}  // namespace aoc::guilds
