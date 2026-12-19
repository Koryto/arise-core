#pragma once
// GetNodeBiome for a harvest (docs/gathering-wire.md "Loot roll"): the Biome
// of the zone of influence the node stands in, looked up in the same area map
// a creature's loot and a fishing spot read (design/creature-zones.json,
// CreatureLootCatalog::zone_at). grant_gathering_reward
// (game_server_gathering.inl) puts it in GatheringRollContext::node_biome
// before the roll; the mining stones pick their bonus pool by it -- an Anvils
// (TabletopMountains) granite pays Tendonite and Rough Roughrime, a
// Riverlands one Zinc and Rough Ruby (Discord bug #12).
#include "items/biome.h"
#include "items/creature_loot.h"
#include "net/character/character_position.h"

#include <cstdint>
#include <optional>
#include <string>

#include <fmt/format.h>

namespace aoc::world {

/// The node's biome, and where it came from for the harvest's log line.
struct GatheringNodeBiome {
    /// The ZOI's EBiomeType; unset -- no position, no area map, or a point
    /// painted in no ZOI -- GetNodeBiome answers -1, the ungated pools only.
    std::optional<uint8_t> biome;
    /// "biome TabletopMountains (ZOI Verra_ANV_StartingArea_Dunir, no POI)".
    std::string said;
    /// The id of the zone of influence (CreatureZone::zoi_id), 0 for none: what the drop log files a harvest under.
    uint64_t zoi = 0;
};

/// `node` is the node's own position: the foliage instance's
/// (design/foliage-instances.json), the GatherableActor's or the carcass's.
/// `harvester` stands in where the caller has none (a fishing cast, a foliage
/// instance the export does not place). `loot` is the catalog the area map
/// is read into; without design/creature-loot.json it is never read, so
/// either file missing leaves it empty.
inline GatheringNodeBiome gathering_node_biome(const aoc::items::CreatureLootCatalog& loot,
                                               const std::optional<aoc::net::CharacterPosition>& node,
                                               const std::optional<aoc::net::CharacterPosition>& harvester) {
    const auto& at = node ? node : harvester;
    if (!at) return {std::nullopt, "no biome: no position for the node or the harvester"};
    if (!loot.has_zone_maps())
        return {std::nullopt,
                "no biome: the ZOI area map (design/creature-loot.json + creature-zones.json) is not loaded"};
    const auto zone = loot.zone_at((*at)[0], (*at)[1], (*at)[2]);
    const auto biome = zone.biome();
    return {biome, fmt::format("{} ({}{})",
                               biome ? fmt::format("biome {}", aoc::items::biome_name(*biome)) : std::string("no biome"),
                               zone.said(), node ? "" : ", at the harvester"),
            zone.zoi_id};
}

}
