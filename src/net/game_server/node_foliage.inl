// Included inside GameServer, after foliage_cells.inl. Settlement-centre
// foliage: the plants, stones and trees a node's layout props plant
// (docs/gathering-wire.md "Node-layout foliage"). The client builds them into
// an InstancedFoliageActor named IFA_NodeLayoutReplicator_<node guid>_<N>
// when the NodeLayoutReplicator opens, and has no gather state for them until
// the server opens an AIntrepidStateIFA of that name -- which is all a world
// cell is (foliage_cells.inl), so these actors are minted into the same
// `foliage_cell_actors_` and opened, depleted, regrown and reopened by the
// same tick. What differs: they are per node and per level (the level decides
// the components, `NodeFoliageCatalog::plant`), so a level change retires the
// node's actors and mints new ones; and the harvest resolves them through
// `node_foliage_registry_` (world/gathering/node_foliage_registry.h) because
// the world catalog is immutable.
//
// Native mode only; the replay path never reaches this.

aoc::world::NodeFoliageCatalog node_foliage_catalog_;
aoc::world::NodeFoliageRegistry node_foliage_registry_;
struct NodeFoliageState {
    uint8_t level = 0;
    std::vector<uint64_t> actors;  // empty when the node plants nothing at `level`
    // The GatherableActors standing on the town's ground in place of the plants held off it (open_node_foliage).
    std::vector<uint64_t> stand_ins;
};
std::map<int64_t, NodeFoliageState> node_foliage_;
// Actors a level change replaced, until every connection that had them open
// has been sent the Destroyed close: actor -> node.
std::map<uint64_t, int64_t> node_foliage_retiring_;
uint32_t node_foliage_generation_ = 0;
void open_node_foliage(const aoc::world::CityNodeRecord& node, uint8_t level,
                       const FoliageCellActor* previous = nullptr);
void initialize_node_foliage();
void node_foliage_level_changed(int64_t node_guid, uint8_t level);
bool node_foliage_awaiting_destroy(const ClientState& cs, int64_t node) const;
void retire_node_foliage_views(ClientState& cs, const std::string& client_key);
void reap_retired_node_foliage();
