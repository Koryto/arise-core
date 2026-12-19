// Included inside GameServer. The server half of the GM resource-node controls
// (`!res`, net/gathering/resource_controls.h): each call reaches the system
// that owns that kind of node -- a foliage spot's FoliageComponentState
// (foliage_cells.inl), a GM node's GatherableActors, a rare's spawn worker --
// and decides nothing of its own beyond which one that is.

/// The connection whose `!res` is running, for the lock a GM "harvested"
/// writes on an actor node (GatherableActors::mark_gathered); set by the
/// command for the length of the call. Empty for the dev API's res.deplete:
/// nobody harvests, each viewer's lock names its own pawn.
std::string resource_caller_;

// The live (cell, component) a foliage id names, and its species name.
struct ResourceFoliageSpot {
    FoliageComponentRef ref;
    const aoc::world::FoliageCellComponent* component = nullptr;
};
std::optional<ResourceFoliageSpot> resource_foliage_spot(const aoc::net::ResourceNodeId& id);
aoc::net::ResourceNode resource_foliage_node(const aoc::world::FoliageCell& cell,
                                             const aoc::world::FoliageCellComponent& component, int32_t key,
                                             const std::array<double, 3>& at, std::optional<uint8_t> states,
                                             std::optional<double> respawn_at, double now_seconds);
aoc::net::ResourceNode resource_actor_node(const aoc::net::GatherableActors::NodeInfo& info);
aoc::net::ResourceNode resource_rare_node(const aoc::net::GatherableSpawnApplier::NearbyPlacement& p);
std::vector<aoc::net::ResourceNode> resource_nodes_in(double x, double y, double radius_cm, unsigned which);
std::optional<aoc::net::ResourceNode> resource_node(const aoc::net::ResourceNodeId& id);
std::string resource_respawn(const aoc::net::ResourceNodeId& id);
std::string resource_harvest(const aoc::net::ResourceNodeId& id);
std::string resource_despawn(const aoc::net::ResourceNodeId& id);
std::string resource_unhide(const aoc::net::ResourceNodeId& id);
std::vector<aoc::net::IResourceNodeSink::Kind> resource_kinds(const std::string& text);
/// The surface a node placed at (x, y) stands on: the one nearest `near_z` on `gatherable_ground`, else the landscape
/// there (the town's in a node town); `near_z` itself where the server knows no ground.
std::optional<double> resource_floor_z(double x, double y, std::optional<double> near_z);
/// The ground a gatherable stands on: `world_ground`'s, every solid structure counted, less the harvestable trees and
/// rocks (world/gathering/gatherable_ground.h). Made once.
const aoc::world::WorldGround& gatherable_ground();
std::optional<aoc::world::WorldGround> gatherable_ground_;
std::optional<aoc::net::ResourceNodeId> resource_spawn(uint64_t def_id, uint8_t rarity, double x, double y, double z,
                                                       std::string& error);
void resource_reroll_rares();
