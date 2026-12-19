#pragma once
// The roads a mount is judged on for retail's road buff (docs/mounts.md "Roads"): the world's and the node towns',
// what each gives at its node's level, and where a point is on one. Pure: the files, the geometry and the rule;
// GameServer::update_mount_road (features/roads/net/game_server_roads.cpp) holds the effect and sends the speed.
//
// What retail does (SEEN unless said):
//  * "Road Swiftness I-IV" ("Trail Swiftness" for T0) is Road_Tn_Speed_Mount on the MOUNT's own StatsComponent: an
//    infinite, visible Buff adding +0.10/+0.15/+0.20/+0.25/+0.30 to its MoveSpeedMult. Nothing on foot, nothing for
//    the rider's own components (the enterRoad/leaveRoad captures change the mount's StatsComponent only).
//  * Which tier: the road actor's RoadPreset (t258), read at the level of the node that owns the road --
//    appearances[min(level, count - 1)], null = the road is off -- and that appearance's RoadBuffs entry for the
//    Mount classification (t256). A world road's owner is its OwnerZOI's city node (none: retail turns it off); a
//    node town's road, standing on the Landscape_Platforms level its node spawns, is that node's (INFERRED:
//    ARoadBase::InitializeFromNodeSpawning).
//  * Whose mount: every RoadBuffs entry (50 in CL439850) has bRequireOrgAffiliation and bRequireAllAlignments true, no
//    alignments, rank Peasant. What bRequireOrgAffiliation asks of a rider is UNKNOWN; this server gates on nothing
//    (`RoadBuff::require_org_affiliation` is carried, not read). Not the reading MayorNodeBoons gives the same struct's
//    flag (a citizen of the node): the enterRoad rider held Vexhelm's T1, so Vexhelm stood at level 0 or 1, where no
//    node has citizens yet (its Citizenship Manager stands from Village on, docs/citizenship.md) -- INFERRED. Whether
//    it asks for some other affiliation (a citizen anywhere, a guild) no capture shows.
//  * Where: server side, from the mount's position -- the client sends nothing but its moves. Retail lays overlap
//    boxes along each road's spline and each intersection connection (ARoadBase::GenerateRoadBuffVolumes); five
//    crossings over two captures switch at 624-664 cm from the centre line of a 1000 cm road. This server measures
//    the horizontal distance to the centre line instead and calls it on at width / 2 + `margin_cm` (144: 644 cm on a
//    1000 cm road, the middle of that bracket). The boxes' height is UNKNOWN: a band of `below_cm`/`above_cm` about the
//    centre line's z stands in (a mount's capsule centre is 90-100 cm over it in every capture).
//  * Two roads at once: the listener holds one appearance and which wins is UNKNOWN; here the highest bonus does,
//    the nearer on a tie (`best_road`).
//
// The data: design/roads.json (tools/pak blueprint_export --roads: control points and tangents, each road's spline
// component transform) and design/road-presets.json (design generator: presets, appearances, and the
// Landscape_Platforms level each node-platform definition names). A spline is sampled as UE's FInterpCurve evaluates
// it -- CubicInterp on the stored tangents, CIM_Linear straight, CIM_Constant held -- about every metre. An
// intersection connection is a straight line from the intersection's centre to its SplinePoint: INFERRED, a stand-in.
// Retail's transient FRoadIntersectionSplineData holds an IntersectionSpline with a preset at its start and its end
// (client type layout), most plausibly a curve between two connections, so its coverage at a junction's
// inside corners and spoke tips, and which preset a point there takes, can differ from this; roads.json carries each
// connection's tangents for such a model. The world's shapes
// are indexed once; each node's platform is placed at node o prop when it is known and again whenever it changes
// (`place_platform`).
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "features/live_rates/data/live_rates.h"

namespace aoc::abilities { class EffectRecordCatalog; }
namespace aoc::world { class StructureCollision; }

namespace aoc::world {

/// ECharacterClassification (client type layout): who a RoadBuffs entry is for.
enum class RoadClassification : uint8_t { Character = 0, Mount = 1, Npc = 2, SiegeVehicle = 3, Caravan = 4 };

/// config/roads.json. A missing file is these defaults; `enabled` false is the server as it was before roads: no
/// effect is held and every MoveSpeedMult is the Dash's alone.
struct RoadSettings {
    bool enabled = true;
    double margin_cm = 144.0;  // on at width / 2 + this from the centre line (fitted on 1000 cm roads, above)
    double below_cm = 300.0;   // the band about the centre line's z a mount is on the road in (UNKNOWN in retail)
    double above_cm = 500.0;
    /// This server's own rule (#1778, docs/mounts.md "Bridges"): a world road that ends at a bridge's abutment is joined
    /// across the deck to the road that starts at the other (`RoadNetwork::join_bridges`). Off: the export as it is,
    /// where no road crosses a bridge and the buff goes off for the crossing.
    bool join_bridges = true;

    static RoadSettings from_json(const nlohmann::json& d, std::vector<std::string>* warnings = nullptr);
    static RoadSettings load(const std::filesystem::path& path, std::vector<std::string>* warnings = nullptr,
                             bool* missing = nullptr);
};

/// One RoadBuffs entry of an appearance (t256): an effect record and the classifications it is for.
struct RoadBuff {
    uint64_t effect = 0;
    std::string effect_name;  // design/effect-records.json's, for the log
    uint8_t classifications = 0;  // bit per RoadClassification
    // FAreaOfInterestActorEffect's bRequireOrgAffiliation and bRequireAllAlignments, as CacheDB has them (true on every
    // road entry). Carried, not read: what the first asks of a rider is UNKNOWN (above).
    bool require_org_affiliation = false;
    bool require_all_alignments = false;
    bool for_class(RoadClassification who) const { return (classifications >> static_cast<int>(who)) & 1; }
};

struct RoadAppearance {
    uint64_t id = 0;
    std::string name;
    double width_cm = 0;
    std::vector<RoadBuff> buffs;
    /// The entry for `who`; null when none is for it.
    const RoadBuff* buff_for(RoadClassification who) const;
};

struct RoadPreset {
    uint64_t id = 0;
    std::string name;
    std::vector<uint64_t> appearances;  // one per ENodeLevel; 0: off at that level
    /// The appearance at node level `level`: appearances[min(level, count - 1)]; 0 when off.
    uint64_t appearance_at(uint8_t level) const;
};

/// One centre line: a road's sampled spline or one intersection connection.
struct RoadShape {
    std::string label;      // "BP_RoadActor10_Anvils_D", "BP_RoadIntersection14 #2"
    uint64_t preset = 0;
    int64_t node = 0;       // the node whose level decides the appearance
    bool intersection = false;
    std::string level;      // the Landscape_Platforms level of a node road; empty for a world one
    std::vector<std::array<double, 3>> points;  // world cm
};

/// A road at a point, with what the rule read to decide it.
struct RoadHit {
    const RoadShape* shape = nullptr;
    const RoadPreset* preset = nullptr;
    const RoadAppearance* appearance = nullptr;  // null when the road is off at its node's level
    const RoadBuff* buff = nullptr;              // the classification's entry; null when there is none
    uint8_t node_level = 0;
    double distance_cm = 0;   // horizontal, to the centre line
    double threshold_cm = 0;  // width / 2 + margin
    double road_z = 0;        // the centre line's z at its nearest point
    bool within() const { return distance_cm <= threshold_cm; }
};

class RoadNetwork {
public:
    using LevelOf = std::function<uint8_t(int64_t node)>;

    /// design/roads.json and design/road-presets.json; `zoi_nodes` names each ZOIRecord's city node (`zoi_nodes()`).
    /// A world road or intersection with no OwnerZOI, a ZOI with no node, or a preset the presets file lacks is left
    /// out and counted (`dropped`). Throws when a file cannot be read or is not the shape this reads.
    static RoadNetwork load(const std::filesystem::path& roads, const std::filesystem::path& presets,
                            const std::map<int64_t, int64_t>& zoi_nodes, const RoadSettings& settings = {});
    /// design/zois.json: ZOIRecord guid -> its city_node_id (only those that name one).
    static std::map<int64_t, int64_t> zoi_nodes(const std::filesystem::path& zois);

    RoadNetwork();
    RoadNetwork(RoadNetwork&&) noexcept;
    RoadNetwork& operator=(RoadNetwork&&) noexcept;
    ~RoadNetwork();

    /// Stands `level`'s roads (design/roads.json "platforms") for `node`, the level placed at the node's location and
    /// yaw composed with `prop` (a layout prop's transform: rotation quaternion xyz, translation xyz, scale xyz),
    /// replacing what the node stood before. False, and the node's old ones gone, for a level roads.json lacks.
    bool place_platform(int64_t node, const std::string& level, const std::array<double, 3>& node_location,
                        double node_yaw_deg, const std::array<double, 9>& prop);
    void remove_platform(int64_t node);

    /// Whether a structure's walkable top lies at (x, y) between `low` and `high` cm (GameServer asks its structure
    /// collision, world/structure_collision.h).
    using DeckAt = std::function<bool(double x, double y, double low, double high)>;
    /// This server's own rule (#1778, INFERRED -- docs/mounts.md "Bridges"): no exported road crosses a bridge, each
    /// ends at an abutment. Two world roads whose ends lie loose (no other road or spoke within 3 m), at most 150 m and
    /// 3 m of height apart, each running on towards the other, with a walkable deck (`deck_at`) at least every 4 m of
    /// the straight line between them, are joined by it: each road's half runs to the middle with its own preset and
    /// node. Each end joins its nearest such partner, and only when that partner's nearest is it. Returns the pairs.
    std::vector<std::string> join_bridges(const DeckAt& deck_at);
    /// The level `node` stands, or null.
    const std::string* platform_of(int64_t node) const;
    /// The Landscape_Platforms level a node-platform definition (t205) names; null for any other definition.
    const std::string* platform_level(int64_t definition) const;
    /// Whether design/roads.json holds `level`.
    bool has_level(const std::string& level) const;

    /// Every road `who` is on at (x, y, z): within its threshold of the centre line, inside the band about its z, its
    /// appearance on at its node's level and naming an entry for `who`. Nearest first.
    std::vector<RoadHit> hits(double x, double y, double z, const LevelOf& level_of, RoadClassification who) const;
    /// The road whose centre line is horizontally nearest (x, y) within `within_cm`, whatever the rule says of it
    /// (`!road`): its hit filled in as far as it goes.
    std::optional<RoadHit> nearest(double x, double y, double z, double within_cm, const LevelOf& level_of,
                                   RoadClassification who) const;

    const RoadPreset* preset(uint64_t id) const;
    const RoadAppearance* appearance(uint64_t id) const;
    const RoadSettings& settings() const { return settings_; }

    size_t world_shapes() const;
    size_t placed_shapes() const;
    size_t platforms_placed() const;
    size_t levels() const;
    /// What `load` left out, by reason: "no OwnerZOI", "ZOI without a node", "unknown preset".
    const std::map<std::string, size_t>& dropped() const { return dropped_; }

private:
    struct Index;
    struct Platform;
    RoadSettings settings_;
    std::map<uint64_t, RoadPreset> presets_;
    std::map<uint64_t, RoadAppearance> appearances_;
    std::map<int64_t, std::string> platform_levels_;
    std::map<std::string, size_t> dropped_;
    double pad_cm_ = 0;
    std::unique_ptr<Index> world_;
    // A platform level's shapes in its own frame, by level name.
    std::map<std::string, std::vector<RoadShape>> level_shapes_;
    std::map<int64_t, std::unique_ptr<Platform>> placed_;

    void consider(const Index& index, double x, double y, double z, const LevelOf& level_of, RoadClassification who,
                  double within_cm, bool rule, std::vector<RoadHit>& out) const;
    RoadHit judge(const RoadShape& shape, double distance, double road_z, const LevelOf& level_of,
                  RoadClassification who) const;
};

/// The deck `RoadNetwork::join_bridges` asks for, read from the structure collision: a solid's top at (x, y) between
/// `low` and `high` that a pawn walks (its normal's z 0.719 or more, cos 44 deg: world/structure_collision.h). Holds
/// `structures` by reference: it outlives the joins.
RoadNetwork::DeckAt deck_on(const StructureCollision& structures);

/// Of `hits`, the one a mount takes: the highest bonus (`bonus_of` its entry's effect), the nearer on a tie. Null when
/// none names an entry.
const RoadHit* best_road(const std::vector<RoadHit>& hits, const std::function<double(uint64_t effect)>& bonus_of);

/// What an effect record adds to the stat `stat`: the plain numbers of its stat mods on it (Road_T4_Speed_Caravan adds
/// 1.5 to Caravan_MoveSpeedRoadMod, design/effect-records.json "magnitudes"); 0 for a record with none or not known.
double stat_bonus(const abilities::EffectRecordCatalog& records, uint64_t effect, std::string_view stat);

/// What an effect record adds to MoveSpeedMult: the plain numbers of its MoveSpeedMult stat mods (Road_T1_Speed_Mount
/// 0.15 ... Road_T4_Speed_Mount 0.30, design/effect-records.json "magnitudes"); 0 for a record with none or not known.
double move_speed_bonus(const abilities::EffectRecordCatalog& records, uint64_t effect);

/// MountAbility_Sprint's own share: `0.35 * GetStat(GetSource(), MoveSpeedMult)` (design/effect-records.json
/// 0x5429e70e9a36474f), the source the mount -- 0.35 x its MoveSpeedMult when the Dash goes on (INFERRED: frozen
/// then, as a non-recalculating stat mod is). Off a road, 0.35: retail's 1.35.
inline double mount_sprint_bonus(double road_bonus) { return 0.35 * (1.0 + road_bonus); }

/// A mount's MoveSpeedMult: 1, its road's bonus and its Dash's while that runs, added -- MoveSpeedMult does not
/// multiply its mods (design/stat-definitions.json: multiply_stat_mods false), and retail recomputes it from base and
/// mods (0x3F7FFFFF after a T4 buff comes off: 1 + 0.3 - 0.3 in float). T1 1.15, the Dash 1.35, both on T4 1.755. All of it times
/// the operator's move_mount (features/live_rates; 1 unless set), which the ride judge reads through GameServer::mount_speed too.
inline float mount_speed_multiplier(double road_bonus, double sprint_bonus) {
    return static_cast<float>((1.0 + road_bonus + sprint_bonus) * live_rates::factor(live_rates::Rate::MoveMount));
}

}  // namespace aoc::world
