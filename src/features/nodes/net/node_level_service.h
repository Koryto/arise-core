#pragma once
// A settlement's level, as this server keeps it and every client is told it
// (protocol notes, "Native"): the levels loaded from the store once,
// the all-Wilderness table a world entry falls back to while the store cannot
// answer, the table a connection is sent when its GameState channel opens,
// `!nodelevel`, which reads a level or changes it and sends the change to
// every connection that holds the table, and the world map's node summary,
// answered from the same levels (protocol notes, "The node summary
// round trip").
//
// NodeLevels (node_levels.h) holds the levels and mayors and builds the field records;
// this service decides when they are loaded and who is sent what. It never
// touches a socket or a database: the store is an INodeLevelRepository
// (storage/node_level_repository.h, implemented by
// storage/postgres/node_level_store.h), and the catalog, the connections and
// the sends go through INodeLevelSink, which GameServer implements with a
// private nested relay, the way ConsoleService reaches IConsoleSink
// (src/devtools/console/console_service.h, docs/code-conventions.md).
//
// Threads: every call is made with the server's client_mu_ held -- the table
// from the world entry, the command from a typed line or from the console
// inbox's tick, the summary request from the receive path's RPC dispatch --
// and the connections the sink hands out are only valid under it. The
// exceptions are `raise_to_minimum()` and `levels()` from GameServer::start(),
// which run before any of the server's threads do.
#include "net/chat_commands.h"
#include "net/console/command_answer.h"
#include "net/connection/client_state.h"
#include "net/connection/connection_ref.h"
#include "features/nodes/data/mayor_message.h"
#include "features/nodes/data/node_settings.h"
#include "features/nodes/data/node_vassalship.h"
#include "features/nodes/net/node_levels.h"
#include "features/nodes/storage/node_experience_repository.h"
#include "features/nodes/storage/node_vassal_repository.h"
#include "features/nodes/wire/siege_summary_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "storage/node_level_repository.h"
#include "world/city_node_catalog.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::net::world_state {

class INodeLevelSink {
public:
    virtual ~INodeLevelSink() = default;

    /// design/city-nodes.json's catalog, loaded on first use and kept for the
    /// process' life (DesignLibrary::city_nodes).
    virtual const aoc::world::CityNodeCatalog& city_nodes() = 0;
    /// Every connection, for a change to reach the ones that hold the table.
    virtual std::vector<ConnectionRef> connections() = 0;
    /// Reliable content blocks on the connection's GameState channel; false
    /// when a datagram could not be sent.
    virtual bool send_game_state_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                        const aoc::protocol::emit::BunchWriter& blocks) = 0;
    /// One reliable RPC on the connection's PlayerController channel, the one
    /// the node summary reply rides; false when it could not be sent.
    virtual bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// A PlayerController RPC this service could not read, logged the way
    /// the server logs every RPC it has no answer for.
    virtual void log_unhandled_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                                   const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) = 0;
    /// Every node's mayor (CharacterPersistence::mayors()), read on the same
    /// load as the levels so a node's level and its mayor start together or
    /// neither does. Throws when the store cannot answer, like `load_all`.
    virtual std::map<int64_t, aoc::world::NodeMayor> mayors() = 0;
    /// Every node's citizen count (CharacterPersistence::citizen_counts()),
    /// read on that same load; throws when the store cannot answer.
    virtual std::map<int64_t, uint32_t> citizen_counts() = 0;
    /// One node's citizen count, read after a join or renounce committed
    /// (once per change, never per tick); throws when the store cannot answer.
    virtual uint32_t citizen_count(int64_t node) = 0;
    /// A node's mayor message and the time of its last edit (MayorMessages::get); nullopt for a node that never had one.
    virtual std::optional<aoc::world::MayorMessage> mayor_message(int64_t node) = 0;
    /// A known node's PlotOverview for its summary reply (NodePlots::overview,
    /// protocol notes "Plot model"); empty without plots.
    virtual std::vector<aoc::protocol::emit::NodeSummaryPlot> plot_overview(int64_t node, uint8_t level) = 0;
    /// A plot's and a building's design names (NodeLayoutCatalog: Plot_18_Service, Smithy), for `!nodeinfo`'s plot
    /// list; empty when the guid names none, and by default -- the list then shows the guid.
    virtual std::string plot_name(int64_t) { return {}; }
    virtual std::string building_name(int64_t) { return {}; }
    /// Every node's VehicleDeployRadius (node_levels.h, VehicleDeployRadii),
    /// read when the levels are: the vehicles' -- the caravans' (docs/caravans-master.md,
    /// slice 0: every settlement from level 3) and the boats' (docs/boats.md 4.2: each
    /// harbour's own) are one table, one value for a node. None by default -- every
    /// radius 0, the table as it was before the vehicles.
    virtual VehicleDeployRadii vehicle_deploy_radii() { return {}; }
    /// A node's level has changed for what follows it -- its buildings
    /// (NodeLayoutReplicators::level_changed): `!nodelevel` saved a new one
    /// and sent it to every connection that holds the table, or the store
    /// has just answered for the first time since `levels()` had to answer
    /// all-Wilderness without it, and holds this node above Wilderness.
    /// Never called with the level the node was last given.
    virtual void level_changed(int64_t node_guid, uint8_t new_level) = 0;
    /// What `!nodelevel`'s reply adds about the node in the world, read after
    /// a change is applied: its settlement's pieces now, or that it never
    /// shows one at any level (NodeLayoutReplicators::showing). Empty by
    /// default -- the reply as it was.
    virtual std::string settlement_note(int64_t) { return {}; }
    virtual void fill_relics(aoc::protocol::emit::NodeSummary&) {}
    /// The node's war tokens, one entry each (MayorCommissions::war_tokens): the summary's AvailableWars
    /// (docs/mayor-commissions.md "War tokens"). None by default -- the summary as it was.
    virtual std::vector<int64_t> war_tokens(int64_t) { return {}; }
    /// Expiration unix seconds of each war declaration charge the node is recovering (NodeWarBook::charges_on_cooldown):
    /// the summary's WarDeclarationChargesOnCooldown. None by default -- the summary as it was.
    virtual std::vector<int64_t> war_charges_on_cooldown(int64_t) { return {}; }
    /// The node points its standing buildings give, per type in first-met plot order (world::settlement_skill_points): the
    /// summary's NodeSkillPoints (docs/settlement-building-boons.md). None by default -- the summary as it was.
    virtual std::vector<aoc::protocol::emit::NodeSummarySkillPoints> skill_points(int64_t) { return {}; }
    /// The next due instant of the service buildings' maintenance, Unix seconds (NodeMaintenance::next_due): the summary's
    /// TimeUntilNextMaintenance, which retail fills with an absolute epoch (protocol notes:886). Asked for a node of the map's
    /// table only. 0 by default -- no schedule runs (replay, relay), the summary as it was.
    virtual int64_t next_maintenance(int64_t) { return 0; }
    /// `!nodeinfo`'s maintenance line for a node: its next due instant and how its last charge went (NodeMaintenance::note). Empty by
    /// default -- no line.
    virtual std::string maintenance_note(int64_t) { return {}; }
    /// How many marketplace listings (LISTED or EXPIRED) a fall of the node would touch (MarketplaceStore::listing_nodes: a node it
    /// does not name has 0), for the guard on a fall to Wilderness (NodeLevelService::level); nullopt when the store cannot count
    /// them. 0 where the fall touches none: no marketplace runs, or it does nothing at a fall (Marketplace::acts_on_fall). Asked
    /// only for a node above Wilderness that `!nodelevel` is about to set to 0, never when the GM said `force`. None by
    /// default -- no listings, so the guard never refuses; a sink that holds a marketplace overrides it.
    virtual std::optional<size_t> market_listings_at(int64_t) { return size_t{0}; }
};

class NodeLevelService {
public:
    /// The map whose nodes the table carries.
    static constexpr const char* kMap = "Verra_World_Master";

    /// All outlive the service; none is copied. Without an `experience` store (the tests that have no use for one)
    /// no node earns anything and the idx-28 percent is the empty state. Without a `vassals` store nobody is ever a
    /// vassal, whatever configure() is given.
    NodeLevelService(aoc::storage::INodeLevelRepository& store, INodeLevelSink& sink,
                     aoc::storage::INodeExperienceRepository* experience = nullptr,
                     aoc::storage::INodeVassalRepository* vassals = nullptr)
        : store_(store), sink_(sink), experience_(experience), vassal_store_(vassals) {}

    /// config/nodes.json's max_level_nodes and vassalship (NodeSettings) and design/node-adjacency.json: the rules every
    /// level-up follows from now on (protocol notes "Vassalship"). GameServer::start() calls it before
    /// raise_to_minimum. Unconfigured: retail's Town cap (5) and no vassalship. The vassalship stays off without a vassal
    /// store or with an empty adjacency; levels loaded before the call take the stored vassal links now.
    void configure(const aoc::world::NodeSettings& settings, aoc::world::NodeAdjacency adjacency);
    bool vassalship_on() const { return vassal_rules_.enabled; }

    /// GameServer::start(), after raise_to_minimum, before any client connects: every settlement at or above the
    /// vassalship's minimum level that has not taken its vassals at its level takes them now -- the highest level first,
    /// then the most experience, then the guid -- so a server whose Towns were raised before the vassalship gets its
    /// regions once (a node a siege freed is not taken back: its parent already took at its level). Then every node held at
    /// 100 percent whose hold has lifted advances (a raised max_level_nodes, say). Logs one line and returns it.
    std::string settle();

    /// A siege won against `name`'s node -- node war's outcome. This server has no node war yet: `!nodesiege` stands in for
    /// it, and a war that lands later calls this. The node's region breaks: each of its own vassals is freed (keeping its
    /// own), and it leaves its parent. The only way out of a vassalship. Each change stored, then sent; then every freed node
    /// held at 100 percent advances. Refused while the vassalship is off.
    CommandAnswer siege_won(const std::string& name);
    /// `!nodesiege <node…>` (docs/chat-commands.md): siege_won after its words.
    std::string siege_command(const ChatCommandInvocation& in);

    /// `!nodevassals [node…]` (docs/chat-commands.md): a node's place in the vassalship -- its parent and sovereign, its
    /// vassals, its region against the size its level asks, and why it waits when it has earned more -- or, with no node,
    /// every region with vassals. Changes nothing.
    CommandAnswer vassals(const std::string& name);
    CommandAnswer vassals_command(const ChatCommandInvocation& in);

    /// Why a node that has earned its next level stands where it is (the Town cap, its parent, its region); empty when
    /// nothing holds it, or while the levels are not loaded.
    std::string held_reason(int64_t node);

    /// The node table, for a connection whose GameState channel has just
    /// opened: idx 26 for every node at its level, idx 28/29 for the nodes
    /// that qualify, in one reliable bunch. The connection's node keys are
    /// what it now holds -- or zero, keeping it out of every change, when the
    /// send failed or when the store could not answer and the table went out
    /// all-Wilderness: a table without the stored levels is no base to
    /// build a change on.
    void send_table(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// `!nodelevel <node…> [0-6|name] [force]` (docs/chat-commands.md): a node's level,
    /// or a change to it -- the old level read from the stored levels, then
    /// the new one saved, the node's experience clamped into the new level's
    /// span (NodeExperience::clamp_to_level; store and cache, the reply says
    /// when it moved), then sent to every connection that holds the
    /// table. Refused, with nothing changed, while the store cannot answer.
    /// Returns the reply, the sink's settlement_note after a read or a change.
    /// `!nodelevel all [0-6|name]` counts every node's level, or sets every
    /// node to exactly that one (all_command) -- "all" alone, any case, and
    /// only while no node of the map is named exactly that.
    /// A last word `force` (any case, after at least one other word) is taken off before the level is read: the GM's
    /// say-so for a fall to Wilderness that the guard below would refuse. With no level, or one above 0, it changes nothing.
    std::string command(const ChatCommandInvocation& in);
    /// `!nodelevel` after its words: the level of the node `name` names, or
    /// (`new_level` set) the change to it. The console's dev API calls this
    /// for node.info's level and node.set_stage (devtools/console/dev_api.h);
    /// `data` holds the node and its level after the call.
    ///
    /// The guard on a fall to Wilderness -- a SERVER CHOICE, not retail's (no source says what retail does with a market whose
    /// node falls), the user's decision of 2026-11-18, "Refuse unless forced": a node above Wilderness set to 0 while
    /// marketplace listings stand there (INodeLevelSink::market_listings_at) is refused, `listings_stand` (kListingsStand),
    /// with the count and nothing saved, sent or passed on. A store that cannot count them refuses too, `unavailable`. The sink
    /// counts only where a fall would touch the listings; elsewhere it answers 0 and the level is set as it always was. `force`
    /// skips the guard and the count: the level is set and passed on (`level_changed`), and the Marketplace mails the listings
    /// back to their sellers (docs/marketplace.md "When the Manager goes"). A level above 0, a node already at Wilderness and every other
    /// refusal (unknown node, bad level, levels unavailable) come as before, and first.
    CommandAnswer level(const std::string& name, std::optional<uint8_t> new_level, bool force = false);

    /// The guard's code (CommandAnswer::code) and its reply texts, in one place: the chat command answers the text, the dev
    /// API answers the code with it. `node` is the node's label; `listings` and `nodes` count what stands.
    static constexpr const char* kListingsStand = "listings_stand";
    /// "Joeva has 3 marketplace listings; !nodelevel Joeva 0 force takes them off the market and mails them back to their
    /// sellers".
    static std::string listings_refusal(const std::string& node, size_t listings);
    /// The store could not count the node's listings (code `unavailable`).
    static std::string listings_uncounted_refusal(const std::string& node);
    /// `!nodelevel all 0`: "2 nodes have 4 marketplace listings; !nodelevel all 0 force takes them off the market and mails
    /// them back to their sellers".
    static std::string listings_refusal_all(size_t nodes, size_t listings);
    /// `!nodelevel all 0` when the store could not count the listings of a node.
    static std::string listings_uncounted_refusal_all();

    /// `!nodexp <node…> [amount]` (docs/chat-commands.md, a dev tool): a node's experience, or `amount` added to it
    /// the way an action's grant adds it (add_experience). Returns the reply: `experience`'s.
    std::string experience_command(const ChatCommandInvocation& in);
    /// `!nodexp` after its words (the dev API's node.add_xp); `amount` 0 is refused, nothing reads the experience.
    CommandAnswer experience(const std::string& name, std::optional<uint32_t> amount);

    /// `!nodeinfo <node…>` (docs/chat-commands.md): a node at a glance -- level, experience and percent, citizens,
    /// mayor, and its plots at that level counted by EBuildingState (the sink's plot overview, stored or design
    /// default), then one line per plot, numbered as `!nodeplot` takes the number. Changes nothing. With no words it
    /// reads `here`, the node the sender stands at (empty: none). Returns the reply lines: `info`'s.
    CommandAnswer info_command(const ChatCommandInvocation& in, const std::string& here = {});
    /// `!nodeinfo` after its words (the dev API's node.info), with every number in `data` too.
    CommandAnswer info(const std::string& name);

    /// `node` earned `amount` experience (> 0): kept in the cache at once, handed to the store (which sums it with the
    /// node's other grants and writes it later, in one statement for all nodes), the new percent sent to every connection
    /// that holds the table, and the node levelled up, through the path `!nodelevel` takes, when the total reaches its next
    /// threshold -- unless the Town cap, its parent or its region holds it (next_level; the first hold is logged once) --
    /// and then takes its vassals and lets the nodes waiting on it advance (advance_waiting). A node already at the cap
    /// queues nothing but is still asked about its level, so a Village held at the cap takes a Town slot that has been
    /// freed. False, with nothing
    /// changed, for a node off this map's table, without an experience store, or while the levels cannot be loaded.
    /// Which node earns what is the caller's: the sources and their amounts are protocol notes "Node experience".
    bool add_experience(int64_t node, int64_t amount);

    /// Every node on the map at its stored level, the levels loaded on first
    /// use: what the nodes' buildings start from (NodeLayoutReplicators,
    /// built in GameServer::start(), asks once for all of them). While the
    /// store cannot answer it is empty -- every node starts Wilderness --
    /// after one load attempt and one warning, and the first load that
    /// succeeds later, the next world entry's or a `!nodelevel`'s, passes
    /// each node the store holds above Wilderness on through the sink's
    /// `level_changed`.
    std::map<int64_t, uint8_t> levels();

    /// The minimum level (config/nodes.json "minimum_level", features/nodes/data/node_settings.h): every node of the map
    /// whose stored level is below `minimum` is set to it as `!nodelevel` sets a level -- saved, its experience clamped into
    /// the level's span (store and cache), cached -- in the catalog's order; a node at or above it is left as it is, and so
    /// is a harbour -- a node whose design data details Wilderness (CityNodeRecord::details_level(0)): the nine harbours and
    /// the Turquoise Sea Trading Post, whose layout is drawn for Wilderness (protocol notes "A minimum level") --
    /// unless `harbours`.
    /// Called by GameServer::start() before the node layouts and plot actors are built and before any client can connect,
    /// so what they build from `levels()` and `level_if_loaded()` starts from the raised levels and nothing needs to be sent.
    /// 0 (off) reads nothing. The levels unavailable: nothing changes. A save the store refuses stops the raise there (each
    /// further ask could wait out a connect timeout); the nodes after it keep their stored levels. Logs one line and returns
    /// it: "[Nodes] minimum level 1: raised 36 of 46 nodes (to Crossroads; 0 already at or above it; 10 harbours left as
    /// stored)".
    std::string raise_to_minimum(uint8_t minimum, bool harbours = false);

    /// The map's ServerRequestNodeSummary (field 806), answered with
    /// ClientReceiveNodeSummary (field 232) on the connection's
    /// PlayerController channel: the requested node's NodeLevels::summary()
    /// (protocol notes, "The node summary round trip"), from the
    /// stored levels. It never asks the store itself: the map sends one
    /// request per node when it opens, and a load that fails can wait out a
    /// connect timeout under client_mu_ each time. The connection's own
    /// world entry loads the levels (send_table); until they are loaded, the
    /// answer comes from the same all-Wilderness view that entry sent. A
    /// request whose parameter cannot be read is logged as unhandled, the
    /// same as any other RPC this server cannot read, and gets no answer
    /// rather than a level-0 guess about a node it could not identify.
    void answer_summary_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

    /// A node's mayor message changed (MayorMessages::set): its summary (232) goes again to every connection that has
    /// been sent it, `except_key`'s excluded -- the editor's own client asks again in the bunch of its 888 and is
    /// answered by `answer_summary_request`.
    void push_summary(int64_t node, const std::string& except_key);

    /// The map's ServerRequestAllNodeSiegeCooldowns (790) and ServerRequestCurrentSiegeSummary (792), answered on the
    /// connection's PlayerController channel with retail's no-siege replies (SiegeSummaryCodec; docs/re-mayor-and-
    /// buildings.md, "790/792 -> 214/233"). The map sends 792 for every node it shows, once per open, and retail
    /// answers only the nodes of this map's table (46 of 49 in aoc_tank_open_map), so a node outside it gets no answer,
    /// as does a request whose parameter cannot be read (logged as unhandled, like 806's). Nothing here reads the
    /// store: the reply is the catalog's node name and guid, built per request.
    void answer_siege_cooldowns_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
    void answer_siege_summary_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                      const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

    /// A node's level as loaded, Wilderness (0) while the store has not
    /// answered: never touches the store, so the receive thread's readers
    /// (the building RPCs, `!plot`, the layouts' and plot actors' sinks) cannot
    /// wait out a connect timeout under client_mu_ -- only a world entry,
    /// `!nodelevel` and `levels()` load.
    uint8_t level_if_loaded(int64_t node_guid) const { return levels_ ? levels_->level(node_guid) : uint8_t{0}; }
    /// Top of `node_guid`'s vassal chain as loaded (`node_guid` itself when free or while the levels are not loaded):
    /// never touches the store.
    int64_t sovereign_if_loaded(int64_t node_guid) const {
        return levels_ ? levels_->vassals().sovereign(node_guid) : node_guid;
    }
    /// Whether the store has answered: `levels()` then returns the table without touching it.
    bool levels_loaded() const { return levels_.has_value(); }
    /// A node's citizen count as cached (idx 29's value, kept by `citizens_changed`), 0 while the levels are not loaded:
    /// never a query, so the mayoral elections may ask it every tick.
    uint32_t citizens_if_loaded(int64_t node_guid) const { return levels_ ? levels_->citizens(node_guid) : 0u; }
    /// A node's mayor as loaded or last set (NodeLevels::mayor), null for an empty seat or while the levels are not loaded:
    /// never a query, so the mayoral elections may ask it every tick.
    const aoc::world::NodeMayor* mayor_if_loaded(int64_t node_guid) const { return levels_ ? levels_->mayor(node_guid) : nullptr; }

    /// `!mayor`'s write, applied once the roles are saved: sets (or, with
    /// nullopt, clears) the node's mayor and sends the node's idx-26 item to
    /// every connection that holds the table. Nothing while the levels are not
    /// loaded: the mayor is read from the saved roles when they are.
    void set_mayor(int64_t node_guid, std::optional<aoc::world::NodeMayor> mayor);

    /// A join or renounce of `node` has committed: the cached citizen count is
    /// read again from the store and, when the node has an idx-29 entry
    /// (Village and above), every connection that holds the table is sent the
    /// new value. Nothing while the levels are not loaded (the load reads the
    /// counts) or the store cannot answer (the cache keeps its last count).
    void citizens_changed(int64_t node);

    /// One update's field records as one content block: each record's own
    /// field index and the GameState's bound, NodeTableCodec::kFieldMax, back
    /// to back under a single header -- how the replay's GameState open
    /// carries idx 26, 28 and 29 (protocol notes, "Native";
    /// protocol/emit/actor_content_block.h).
    static aoc::protocol::emit::BunchWriter field_block(const std::vector<NodeFieldRecord>& records);

    /// The map's node (what !nodelevel and the dev API's node.* ops read a name as) whose name is `name`, or null with `out` refused, saying why not: no match (not_found), or a
    /// fragment several nodes hold, with the names to choose from (ambiguous).
    const aoc::world::CityNodeRecord* find_node(const std::string& name, CommandAnswer& out);

private:
    /// The levels as the store holds them, loaded on first use and kept from
    /// then on; null while the store cannot answer -- unreachable, not merely
    /// empty -- with its error in `why`. A failure is never kept: `levels_`
    /// stays empty, so the next call asks the store again instead of being
    /// stuck on one failure for the process' life. The load that succeeds
    /// pays what `levels_owed_` records.
    NodeLevels* loaded(std::string& why);


    /// What `data` says of a node after any of the three commands: its name, guid, level and experience.
    nlohmann::json node_data(const aoc::world::CityNodeRecord& node, const NodeLevels& levels);

    /// Every connection that holds the table is sent what `records` builds from its own keys; a send that fails
    /// breaks that connection's chain, so its keys are zeroed rather than left to build the next change on a header
    /// the client never received (a zeroed connection gets no node changes until its next world entry).
    void send_to_holders(const std::function<std::vector<NodeFieldRecord>(NodeFieldKeys&)>& records);

    /// The node's level becomes `new_level` (already saved): cached, sent to the holders, passed on to what follows
    /// it (the layouts) when it is a change -- the part of `!nodelevel` a level-up by experience shares.
    void apply_level(NodeLevels& levels, int64_t node, uint8_t old_level, uint8_t new_level);

    /// A node's level set by hand -- `!nodelevel`, its `all` form and the minimum level: saved first (a store that cannot
    /// take it throws, and nothing has changed), then the node's experience clamped into the new level's span (store, then
    /// cache; one that cannot be stored stays, warned), then applied (apply_level) and, when the level stayed and the clamp
    /// moved the percent, the percent sent. Returns what the reply adds about the experience ("; experience 0 -> 2636934").
    std::string set_by_hand(NodeLevels& levels, const aoc::world::CityNodeRecord& node, uint8_t new_level);

    /// Every node of the map set to `level` by set_by_hand, in the catalog's order -- with `only_below`, only those below it
    /// (the minimum level); without, every node whose level or experience the set would change (`!nodelevel all`); without
    /// `harbours`, none whose design data details Wilderness (raise_to_minimum). The first save the store refuses
    /// stops it: `stopped` names that node and why, and the nodes after it are only counted.
    struct BulkSet {
        size_t nodes = 0;          // on the map
        size_t changed = 0;        // given the level (or, already at it, the experience clamped)
        size_t already = 0;        // nothing to set
        size_t left = 0;           // harbours, already at Wilderness
        size_t reset_harbours = 0; // harbours lowered back to Wilderness (#1334, #1267)
        std::string stopped;
    };
    BulkSet set_all(NodeLevels& levels, uint8_t level, bool only_below, bool harbours);

    /// `!nodelevel all [0-6|name]`: every node's level counted, or every node set to one (set_all). `all 0` is refused as a
    /// whole, before any node is set, while listings stand at the nodes it would drop (the guard of `level`), unless `force`.
    std::string all_command(std::optional<uint8_t> new_level, bool force);

    /// Whether `node` is a record of this map's table (the nodes the table, the summaries and the siege replies carry).
    bool on_map(int64_t node);

    /// The node's summary as it is now: the levels (or the Wilderness view while the store has not answered), the plot
    /// overview and the mayor message with the time its next edit is allowed from.
    aoc::protocol::emit::NodeSummary summary_of(int64_t node);

    /// The level a node holding `xp` reaches now (NodeExperience::level_after under the Town cap and its parent, then the
    /// region when vassalship.region_required), and, when it has earned more than that, why not.
    struct NextLevel {
        uint8_t level = 0;
        std::string held;
    };
    NextLevel next_level(NodeLevels& levels, int64_t node, int64_t xp);
    /// A level the node has earned: saved (the store first; a refusal leaves it where it was, warned, false), applied, then
    /// its vassals taken (take_vassals).
    bool advance(NodeLevels& levels, int64_t node, uint8_t old_level, uint8_t new_level, int64_t xp);
    /// Every node held at 100 percent whose hold has lifted advances, the most experience first, until none moves; the
    /// nodes that moved, in order. With or without the vassalship: a Town that falls frees a waiting Village at once.
    /// `except` is left where it is: the node a game master just set, whose experience a store that cannot answer left
    /// above its new level (it goes up on its next grant, as before).
    std::vector<int64_t> advance_waiting(NodeLevels& levels, int64_t except = 0);
    /// The vassals `node` takes at `level` (Vassalship::plan), once per level: each one's row stored, cached and sent, then
    /// the node's own acquired level. The ones taken.
    std::vector<int64_t> take_vassals(NodeLevels& levels, int64_t node, uint8_t level);
    /// One node's row: stored (a refusal is warned and changes nothing: false), cached, and the node's idx-26 item sent
    /// when its parent changed. A parent under the node itself is refused.
    bool store_link(NodeLevels& levels, int64_t node, aoc::world::VassalLink link);
    /// A level set by hand (set_by_hand) and the vassalship: a node at or above its parent's level leaves it, the vassals
    /// its level cannot keep are freed, a drop lowers the level it took vassals at, a rise takes them; then the nodes that
    /// wait advance. What the reply adds.
    std::string vassals_after_set(NodeLevels& levels, int64_t node, uint8_t old_level, uint8_t new_level);
    /// Whether `node` may take or be a vassal (vassalship.settlements_only: one of the four typed kinds).
    bool eligible(int64_t node);
    /// "Winstead (Town)".
    std::string named(const NodeLevels& levels, int64_t node);
    /// Names, comma-separated.
    std::string named(const NodeLevels& levels, const std::vector<int64_t>& nodes);

    aoc::storage::INodeLevelRepository& store_;
    INodeLevelSink& sink_;
    aoc::storage::INodeExperienceRepository* experience_ = nullptr;
    aoc::storage::INodeVassalRepository* vassal_store_ = nullptr;
    int max_level_nodes_ = aoc::world::NodeExperience::kMaxLevelNodes;
    aoc::world::VassalshipRules vassal_rules_;
    aoc::world::NodeAdjacency adjacency_;
    /// The nodes whose hold at 100 percent has been logged since they last moved: one line each, not one per grant.
    std::set<int64_t> held_logged_;
    std::optional<NodeLevels> levels_;
    /// `levels()` answered all-Wilderness because the store could not: what
    /// took that answer is owed each node the store holds above Wilderness,
    /// once, by the first load that succeeds.
    bool levels_owed_ = false;
};

}
