#pragma once
// One connection's view of every ANodeLayoutReplicator on Verra_World_Master
// (docs/node-layout-wire.md): a node's own actor opens the first time its
// player comes within the class's own NetCullDistanceSquared of the node's
// CityNodeRecord.location -- at world entry from where the server restored
// the pawn, before the client's first move (docs/node-layout-wire.md,
// "World entry") -- never closes again except to Dormancy right after the
// client acks it -- no relevancy close, no reopen on re-entry
// (docs/node-layout-wire.md, "Relevancy") -- and a dormant view is reopened
// with a FastArray delta, same actor GUID, no exports, once a level change
// (`!nodelevel`) or a plot change (a mayor's building RPC, `!plot`)
// recomputes the node's item list (`node_changed`).
//
// Follows GatherableActors' own split (net/gathering/gatherable_actors.h,
// "WHERE THE LINE IS"): this class owns the rules and builds the wire
// bunches (NodeLayoutEmitter and NodeLayoutCatalog are pure codecs, no
// GameServer dependency), every send and every GameServer-only lookup goes
// through INodeLayoutSink, which GameServer implements with a private
// nested relay -- "no new code in game_server.h".
//
// Unlike gatherable_actors.h this is declared here and defined in the
// matching .cpp -- the same split every other component of aoc_node_layouts
// already follows (node_layout_catalog.h/.cpp, node_layout_emitter.h/.cpp).
#include "net/connection/client_state.h"
#include "features/nodes/wire/node_layout_emitter.h"
#include "net/character/character_position.h"
#include "net/npc/population_delivery.h"
#include "protocol/net_guid_allocator.h"
#include "world/city_node_catalog.h"
#include "features/nodes/data/node_layout_catalog.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

// Everything a NodeLayoutReplicators component asks its host to do: send a
// bunch, manage a channel, mint an actor GUID, read the nodes' levels. Told
// what to do, not handed a list, the same reasoning IGatherableActorSink
// documents.
class INodeLayoutSink {
public:
    virtual ~INodeLayoutSink() = default;

    /// The channel this connection uses for `node_guid`, taking one from the
    /// population pool if it has none yet (GameServer::acquire_channel).
    virtual uint32_t acquire_channel(ClientState& cs, uint64_t node_guid) = 0;

    /// The first ChSequence for a fresh open or a dormancy-wake reopen on
    /// `channel`, continuing this connection's own reliable count for it
    /// (GameServer::next_open_sequence).
    virtual uint32_t open_sequence(ClientState& cs, uint32_t channel) = 0;

    /// Pushes whatever `delivery` still has, through GameServer::
    /// deliver_population_view -- may span more than one tick for a large
    /// open (Wildport's is 68 items, ~58 Kbits).
    virtual bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel,
                         aoc::net::PopulationDelivery& delivery) = 0;

    /// A Dormancy close (reason kCloseReasonDormancy, not paused, kept for
    /// resend) through GameServer::send_channel_close -- never a Destroyed
    /// close: this channel is never released (docs/node-layout-wire.md,
    /// "Relevancy": no relevancy close, no reopen on re-entry, so there is
    /// nothing to give back to the pool).
    virtual bool close_dormancy(ClientState& cs, const std::string& client_key, uint32_t channel) = 0;

    /// A fresh server-minted NetGUID block for `key` (GameServer::
    /// allocate_player_block) -- used once per node, at construction, to
    /// mint its actor GUID.
    virtual aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) = 0;

    /// Every node's stored level (NodeLevelService::levels), asked once, at
    /// construction: one load attempt for all of them, where one ask per
    /// node made one attempt each while the store could not answer. A node
    /// it does not name starts Wilderness (0), as every node does while the
    /// store cannot answer; the level component passes the stored levels on
    /// through `level_changed` once it has them.
    virtual std::map<int64_t, uint8_t> node_levels() = 0;

    /// `node_guid`'s own plots, stored or design default (GameServer::
    /// node_plots().runtime_states(...)) -- empty for a node with no
    /// NodePlots component at all (native mode only). Read fresh on every
    /// `apply_items` call, so a plot change
    /// alone (no level change) still reaches the item list.
    virtual std::map<int64_t, aoc::world::PlotRuntimeState> plots(int64_t node_guid) = 0;

    /// Called after `apply_items` computes a node's layout item list (startup,
    /// `!nodelevel`, or plot change) so town navmesh overlays stay in sync.
    virtual void layout_applied(int64_t /*node_guid*/, const std::string& /*node_name*/, uint8_t /*level*/,
                                const std::vector<aoc::protocol::emit::NodeLayoutItem>& /*items*/) {}
};

class NodeLayoutReplicators {
public:
    // The class's own NetCullDistanceSquared, 210000 cm squared: its
    // constructor (protocol notes, protocol-ref-protocol-ref)
    // stores 44100001792.0f, the float nearest 4.41e10, through
    // protocol-ref, the setter of AActor's +0x214
    // (protocol notes; docs/node-layout-wire.md, "Class
    // defaults"). Compared squared, so no sqrt is needed at either end.
    static constexpr double kNetCullDistanceCm = 210000.0;
    // Distance (cm) inside which a fresh open bypasses riding streaming-quiet
    // deferral (docs/node-layout-wire.md, "World load settle"): while a client
    // streamed a level within `PlayerTeleport::kStreamingQuiet` outside a
    // login/teleport hold, nodes farther than this wait for streaming quiet so
    // `StartLoadAssetsForWorldState` does not flush in-flight World Partition
    // packages mid-ride. At 1200 m (~85-100 s out on a fast mount), a nonstop
    // rider still opens the town well before reaching its footprint.
    static constexpr double kDefaultRidingForceOpenCm = 120000.0;
    // NodeCulture is 0 in every capture; NodeSeason is 1 on Wildport, Kal
    // Torhum and Sandsquall River Harbor, 0 on the other five, and what sets
    // it is unknown (docs/node-layout-wire.md, "Header values"). Seasons 0-3
    // select the same items on every node and level, so 0 differs from
    // those three captures in the header byte alone.
    static constexpr uint8_t kNodeCulture = 0;
    static constexpr uint8_t kNodeSeason = 0;
    // Retail sends its actor GUID's own ServerId in 8 of the 11 captured
    // opens and 0 in 3 (docs/node-layout-wire.md, "Open questions"). 0 is
    // accepted live, as is the replayed Kal Torhum open, whose captured
    // value is 0.
    static constexpr uint32_t kAuthServerId = 0;
    static constexpr const char* kMap = "Verra_World_Master";

    NodeLayoutReplicators(const aoc::world::CityNodeCatalog& catalog, const aoc::world::NodeLayoutCatalog& layouts,
                         INodeLayoutSink& sink);

    /// The population/foliage-cadence tick: pushes an in-flight delivery or
    /// sends the Dormancy close the tick after one finishes, reopens a
    /// dormant view a level change has gone stale under, then opens every
    /// node newly in range (up to `opens_per_tick`) -- GatherableActors'
    /// own three-part shape, minus a relevancy-close pass this class never
    /// needs (docs/node-layout-wire.md, "Relevancy"). In range of the
    /// player's newest move, or before the first one, of the position the
    /// server restored the pawn at (`ClientState::position_last_saved`).
    void tick(::ClientTable& clients, int tick_ms, int opens_per_tick);

    /// Radius (cm) inside which a fresh open bypasses riding streaming-quiet
    /// deferral; clamped to [0, kNetCullDistanceCm]. kNetCullDistanceCm
    /// disables riding deferral; 0 waits for streaming quiet at any distance.
    void set_riding_force_open_cm(double cm);

    /// Whether `cs`'s client is done loading the world around it, so a fresh
    /// open may go out: it has moved since world entry (`position_current`),
    /// and, while a teleport or login is under way (placed, held, let fall,
    /// or a login's fall guard), has taken a teleport's placing (out of
    /// `Stage::Place`) and had no level made visible for
    /// `PlayerTeleport::kStreamingQuiet`.
    static bool world_load_settled(const ClientState& cs, std::chrono::steady_clock::time_point now);

    /// `!nodelevel` (node_level_service.cpp), or the node's stored level
    /// arriving late -- the store could not answer `node_levels()` at
    /// construction, and has now: recomputes `node_guid`'s own item
    /// list at `new_level` and its `sink_.plots` -- an item keeps its
    /// ReplicationID when every other field is equal to one it had before, a
    /// changed or brand new one gets a fresh one -- and bumps
    /// ArrayReplicationKey and PlotChangeVersion by one. Sends nothing
    /// itself: the next `tick()` reopens every connection that already has
    /// the node dormant with the delta (its view's own key no longer
    /// matches). A connection not in range gets nothing now -- `tick`'s own
    /// fresh-open pass always asks this node for its current state, so a
    /// later first open already carries it. The level the node already has
    /// changes nothing: no recompute, no bump, so no reopen and no rebuild
    /// on any client.
    void level_changed(int64_t node_guid, uint8_t new_level);

    /// A plot's own state (a mayor's building RPC, `!plot`) changed: the
    /// same recompute and bump as `level_changed`, at the level the node
    /// already has -- when the item list it yields differs. A change that
    /// places nothing new (a crate, a contribution) bumps nothing, so no
    /// client rebuilds the town.
    void node_changed(int64_t node_guid);

    /// What a node shows in the world, for `!nodelevel`'s reply: the pieces
    /// its item list holds now (at its current level and plots), and whether
    /// its layout places anything at any level 0-6 -- the starting areas, the
    /// artisan outposts, Mt. Dun and the Open Ocean never do
    /// (test_node_layout_catalog), so a level set there moves the map and the
    /// settlement window but nothing in the world. nullopt for a node off
    /// the table.
    struct Showing {
        size_t pieces = 0;
        bool ever = false;
    };
    std::optional<Showing> showing(int64_t node_guid) const;

private:
    struct NodeState {
        const aoc::world::CityNodeRecord* record = nullptr;
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        uint8_t level = 0;
        std::vector<aoc::protocol::emit::NodeLayoutItem> items;
        uint32_t array_key = 1;
        uint8_t plot_change_version = 1;
        // The next ReplicationID a brand new item gets; never reused, so a
        // deleted id is never handed to an unrelated later item
        // (docs/node-layout-wire.md, "Selection rule": RepIDs 1..N at
        // construction already leave this at N+1).
        uint32_t next_id = 1;
    };

    // Recomputes `node.items` at `level` from the catalog and `plots`,
    // keeping a previous item's own ReplicationID wherever every other field
    // still matches (`same_placement`) and minting a fresh one
    // (`node.next_id++`) for the rest. Called both at construction (nothing
    // to match yet, so every item is "brand new" and gets 1..N in the
    // catalog's order, this server's own numbering -- the catalog leaves
    // every id 0) and from `level_changed`/`node_changed`.
    void apply_items(NodeState& node, uint8_t level, const std::map<int64_t, aoc::world::PlotRuntimeState>& plots);

    // apply_items at `level`, then the key and PlotChangeVersion bump both
    // public changes end in.
    void rebuild(int64_t node_guid, NodeState& node, uint8_t level);

    // Builds and starts (or restarts) `view`'s delivery for `node` on
    // `channel`, which the caller has already acquired: a fresh open with
    // exports and every item as `changed` when `is_reopen` is false, or a
    // same-actor delta (no exports, deleted/changed against `view`'s own
    // last-sent ids) when it is true. Also records `view.pending_array_key`/
    // `pending_ids` from `node`'s state at this exact moment -- what the
    // fragments just built actually encode, for `push_delivery` to assign
    // once they are actually sent (review finding #13). Leaves
    // `view.dormant` and the rest of the delivery bookkeeping to the
    // caller -- `push_delivery` below, called right after, same as every
    // other pass.
    void start_delivery(ClientState& cs, const std::string& client_key, int64_t node_guid, NodeState& node,
                        ClientState::NodeLayoutView& view, uint32_t channel, bool is_reopen);

    // Pushes what `view.delivery` has (a fresh start or a continuation); on
    // success, records `close_at` for the Dormancy close this class owes
    // the tick after, and assigns `view.array_key`/`ids` from the `pending_*`
    // pair `start_delivery` set -- what was actually encoded, not the
    // node's state by the time this delivery happens to finish (review
    // finding #13): a second change while this one is still in flight must
    // still be seen as unsent, not folded in for free. Takes no `NodeState`
    // of its own for exactly that reason -- everything it assigns comes
    // from `view`, never read fresh off the node.
    bool push_delivery(ClientState& cs, const std::string& client_key, int64_t node_guid,
                       ClientState::NodeLayoutView& view, std::chrono::steady_clock::time_point now);

    double distance_sq(const aoc::net::CharacterPosition& p, const NodeState& node) const;
    bool in_range(const aoc::net::CharacterPosition& p, const NodeState& node) const;

    const aoc::world::NodeLayoutCatalog& layouts_;
    INodeLayoutSink& sink_;
    std::map<int64_t, NodeState> nodes_;
    double riding_force_open_cm_ = kDefaultRidingForceOpenCm;
    // Reused scratch for Pass 2 (nearest-first open ordering) so tick() allocates nothing.
    std::vector<std::pair<double, std::map<int64_t, NodeState>::iterator>> candidates_;
    std::chrono::steady_clock::time_point next_tick_{};
};

}  // namespace aoc::net
