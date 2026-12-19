#pragma once
// The world's city/metropolis/node placements: `CityNodeRecord`, read out of
// the live `AoCDesignDataManager` record map into design/city-nodes.json
// (protocol notes, "Design records"). What this server needs from it
// is which node guids belong to which map, in file order -- the order
// `NodeTableCodec`'s Wilderness defaults hand out `ReplicationID`s in -- plus
// looking a node up by name and its idx-28/29 wire alias
// (protocol notes, "AAoCGameStateBase.NodePercentLevelCompleteFastMap
// / NodeNumberOfCitizensFastMap").
#include "world/name_match.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

struct CityNodeRecord {
    int64_t guid = 0;
    std::string map_name;
    std::string name;      // e.g. "Verra_RVR_Joeva" -- the record's own design name.
    std::string node_name; // e.g. "Joeva" -- the shorter display name.
    // FAoCNodeSummary.Layout (protocol notes, "The node summary
    // round trip"): `layout_id.guid`, 0 when the record's own `layout_id`
    // is null (design/city-nodes.json, e.g. Start_Russ at :27). Joeva's is not
    // null: it names Layout_Flat_D, 0x5429e7362f260000, at :3310-3314, with a
    // `name` of "None".
    int64_t layout = 0;
    // FCityNodeRecordBase's own placement fields, xyz (design/city-nodes.json
    // "location"/"rotation"; docs/node-layout-wire.md, "Placement" -- retail's
    // NLR actor sits within a few metres of this in every open captured).
    std::array<double, 3> location{0.0, 0.0, 0.0};
    std::array<double, 3> rotation{0.0, 0.0, 0.0};
    // design/city-nodes.json "radius" (cm): the node's zone of influence (10000 for most, 20000 and 30000 for a few);
    // 0 when the record has none. Not the extent of the hole the town leaves in the main landscape: that is its layout's
    // platform level, a 1008 m square at `location` turned by `rotation[1]` (config/world/node-platforms.json,
    // world/creature_ground.h NodePlatforms).
    double radius = 0.0;
    // ENodeType (client type layout: Default=0,
    // Scientific=1, Divine=2, Martial=3, Economic=4), matched by the JSON
    // record's own `node_type` name. Absent, not defaulted to `Default`, when
    // the string names none of the five -- a value this server cannot read is
    // absent, not zero (docs/code-conventions.md, "Data").
    std::optional<uint8_t> node_type;
    // design/city-nodes.json "level_details" (FCityNodeRecordBase +0x4F0, one NodeLevelDetailsRecord slot per
    // ENodeLevel 0-6; protocol notes "Record ids are the wire ids"): bit L set when slot L names a record. On
    // Verra_World_Master the 26 typed nodes fill slot 3 (Village) only, the nine harbours and the Turquoise Sea Trading
    // Post slot 0 (Wilderness) only -- their layout is drawn for Wilderness -- and the other ten none.
    uint8_t level_details = 0;

    // Whether design data details `level` for this node (`level_details`, bit `level`).
    bool details_level(uint8_t level) const { return level < 7 && ((level_details >> level) & 1) != 0; }

    // Whether the node is a settlement: one of ENodeType's four typed kinds. A Default node is none. On
    // Verra_World_Master those are the ten harbours, whose layout is drawn for Wilderness only, and the ten
    // protocol notes calls "Never a settlement" (Lionhold, Hammerrest, Mt. Dun, the Open Ocean and six more).
    bool settlement() const { return node_type && *node_type != 0; }

    // The name the game shows for the node: `node_name`, or the record's own when it has none.
    const std::string& label() const { return node_name.empty() ? name : node_name; }
};

class CityNodeCatalog {
public:
    static CityNodeCatalog load(const std::filesystem::path& path);

    size_t size() const { return records_.size(); }

    // The node guids placed on `map_name`, in the order the file lists them.
    std::vector<int64_t> keys_on_map(const std::string& map_name) const;

    // The settlements placed on `map_name` (CityNodeRecord::settlement), in the order the file lists them: 26 of
    // Verra_World_Master's 46 nodes.
    std::vector<int64_t> settlements_on_map(const std::string& map_name) const;

    // The node a game master means by `typed`, among the records on
    // `map_name`: either of its names exactly -- the record's,
    // `Verra_RVR_Joeva`, or the one the game shows, `Joeva` -- in any case
    // and with underscores read as spaces, or else a fragment only one node
    // holds. A fragment several nodes hold gives them all as candidates, for
    // the caller to offer rather than guess between (world/name_match.h, the
    // rule `!goto` names a shrine by).
    NameMatch<CityNodeRecord> matching(const std::string& map_name, const std::string& typed) const;

    // The idx-28/idx-29 wire alias for `guid`: its 0-based position in the
    // ascending sort of every committed record's guid (not scoped to a map --
    // the fit was found and verified across all 81). This is an empirical
    // fit against the replay (26/26 idx-28 aliases, 14/14 idx-29 aliases,
    // protocol notes), not a value read from any SDK struct or wire-spec
    // dump; there is no source for the sort-and-index rule itself. Returns -1
    // if `guid` is not one of the loaded records.
    int64_t alias(int64_t guid) const;

    // `guid`'s own design-data `layout_id.guid`, or 0 when that record's
    // `layout_id` is null or `guid` names no loaded record at all. This is
    // a plain design-data lookup, not the wire rule: a retail
    // FAoCNodeSummary.Layout is 0 for a node outside the map's node table
    // even when this lookup would return nonzero for it (e.g.
    // Verra_Lawless_Jungle, `0x5429e7fd47430c94`, has a real `layout_id` but
    // retail always answers it with Layout 0) -- see
    // `NodeLevels::summary()`, protocol notes "The node summary
    // round trip", which is the one place that distinction belongs.
    int64_t layout(int64_t guid) const;

    // The node on `map_name` whose radius holds (x, y), the smallest such radius when several do (an
    // artisan POI's 20000 inside a town's zone), the nearer centre on a tie; 0 when none does. Where a
    // starting area's Storage Clerk belongs (warehouse.inl): the four stand 1.7-5.2 m from their
    // ArtisanPOI node's centre (Verra_RVR_ArtisanPOI_BriarmoorWorkshops, _AvensEnd, Verra_ANV_ArtisanPOI_*).
    int64_t containing(const std::string& map_name, double x, double y) const;

    // The node on `map_name` whose centre is nearest (x, y), within `within_cm`; 0 when none is. Not `containing`:
    // a GM standing in a town's streets is often outside its 100 m radius (Duunhold's square is 158 m from its centre).
    int64_t nearest(const std::string& map_name, double x, double y, double within_cm) const;

    // The whole record for `guid`, or `nullptr` when it names none of the
    // loaded records -- the general lookup `layout()` above is one field of.
    const CityNodeRecord* record(int64_t guid) const;

    // `guid`'s display name (CityNodeRecord::label), empty for a node the catalog lacks.
    std::string label(int64_t guid) const {
        const auto* found = record(guid);
        return found ? found->label() : std::string{};
    }

    // ENodeType by name (client type layout); nullopt
    // when `name` matches none of the five, rather than guessing `Default`.
    // Also PlotPopulationCatalog's, for a gate's node types.
    static std::optional<uint8_t> node_type_by_name(const std::string& name);

private:
    std::vector<CityNodeRecord> records_;
};
}
