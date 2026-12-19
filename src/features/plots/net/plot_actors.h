#pragma once
// One connection's view of every plot's own crafting/processing stations
// (docs/plot-actors.md): the actors an operational plot
// spawns next to its building mesh (NodeLayoutReplicators). What spawns is
// design data (PlotPopulationCatalog::spawns over the plot's NodePlotState);
// the open is PlotActorEmitter's runtime shape (derived class ids, no export
// checksums).
//
// Lifecycle per actor and connection, GatherableActors' own shape
// (net/gathering/gatherable_actors.h): fresh open with exports when the
// player comes within the radius, Dormancy close the tick after the open
// settles, and -- once the actor is retired (its plot was demolished or
// rebuilt into something else, `node_changed`) or the player walks past
// 1.25x the radius -- a reopen without exports if the view is dormant (a
// dormant channel is never closed directly, docs/gathering-wire.md
// "Destroying a dormant actor"), then close_and_release. Never mid-delivery.
//
// Service NPCs open as creatures (NpcEmitter::build_monster_open) dressed by the sink
// (IPlotActorSink::plot_npc) and bound to their plot (the AoCNodePlot block, BaseCharacterInfo's
// AssociatedNode): the lifecycle is the same except that an NPC never gets the Dormancy close
// (whether retail puts a plot NPC to sleep is not captured; a population creature is never put to
// sleep either), so its view is closed outright when it is retired or out of range. An NPC the sink gives no
// placement (its class has no Blueprint export here) is skipped, one log line per class.
// A node's commission boards and drop boxes (PlotActorKind::Board, ::TurnInBox) open through
// CommissionBoardEmitter and TurnInBoxEmitter, the emitters the retail board and box opens are held to
// (test_commission_emitters), and live as a station does. One is skipped while config/crafting.json's
// `commission_boards` is off, when this server's own C5 already stands it (PlotCommissions::stands), for a box when no
// shape was handed in, and when its emitter refuses the placement it would open (CommissionBoardEmitter::refusal,
// TurnInBoxEmitter::refusal, asked before the open); one log line per class and reason (docs/plot-actors.md,
// "Runtime"). They come from the plots' population sets (PlotPopulationCatalog::spawns) and from the node's layout
// (::layout_spawns, plot 0: Joeva's four stand at level 4 only, with the node-only 81-bit NodePlot), and the layout's
// retire and return with the level the way a plot's do.
// A town's mailbox (PlotActorKind::Mailbox, Mailbox_C on the Warehouse plot of every Village and Town and in the starting
// areas' sets) opens through MailboxEmitter, held to retail's two opens (test_mailbox_emitter), and lives as a station does;
// none stands while AOC_MAIL is off, and a population file without one mailbox entry is warned about once at start (it
// predates the kind: design/plot-populations.json is read from dist/Release/design).
// Building-state actors (scaffolds of a building under construction, lights)
// come from PlotPopulationCatalog::item_spawns and ride the same machinery
// (docs/plot-actors.md, "Runtime"). A light is any MasterLightActor class the design data
// marks "light" (the Mayoral Hall's candles among them), each class exported once per
// connection; with AOC_BUILDING_LIGHTS=torch (`all_lights` false) only the torch stands.
// Native mode only -- GameServer never emplaces this under replay/relay.
#include "abilities/skill_tree_catalog.h"
#include "net/connection/client_state.h"
#include "features/nodes/net/node_layout_replicators.h"
#include "features/plots/net/node_plots.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "world/city_node_catalog.h"
#include "world/commission_catalog.h"
#include "features/nodes/data/node_layout_catalog.h"
#include "features/plots/data/plot_population_catalog.h"
#include "world/npc.h"
#include "world/standing_spots.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

// INodeLayoutSink's channel/GUID relay plus the two calls a channel
// that is let go for good needs -- the same pair IGatherableActorSink has
// (GameServer::close_or_abandon_population_channel, ::reclaim_channels).
class IPlotActorSink : public INodeLayoutSink {
public:
    /// Closes `actor`'s channel with the population close (kept for resend)
    /// and releases it to the pool, or abandons it if the close could not be
    /// sent. The caller reopens a dormant view first.
    virtual bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel,
                                   uint64_t actor) = 0;
    /// Hands back every released channel whose close the client acknowledged.
    virtual void reclaim_channels(ClientState& cs) = 0;
    /// `node_guid`'s level as the level component holds it, Wilderness (0)
    /// while the store has not answered; never asks the store
    /// (NodeLevelService::level_if_loaded).
    virtual uint8_t node_level(int64_t node_guid) = 0;
    /// `cs` carries one of `wanted` (a scaffold's crate items) so a delivery could take it: what retail's
    /// scaffold IC shows as InteractVisibleStateMap key 0 (UseConstructionCrate). Nothing on develop
    /// unless PlotsTuning::contribution_from_backpack (the crate is in the backpack then).
    virtual bool carries_crate(const ClientState&, const std::vector<int64_t>&) { return false; }
    /// The connection's pawn as the client knows it: a delivery's reopen and end update name it as the scaffold
    /// IC's InteractingPlayer (deliver_mining f581, f786).
    virtual std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> pawn_guid(const std::string&) {
        return std::nullopt;
    }
    /// The creature `spawn` (kind Npc) stands as: its Blueprint, level, health, name, look and the
    /// interaction F opens, at the spawn's own position and bound to its plot. Nothing for an instance
    /// or class this server has no dressing or Blueprint for (GameServer::plot_npc_placement).
    virtual std::optional<aoc::world::NpcPlacement> plot_npc(const aoc::world::PlotActorSpawn&) {
        return std::nullopt;
    }
    virtual std::vector<int64_t> node_relic_modifications(int64_t) { return {}; }
    virtual std::vector<int64_t> node_relic_recipe_sets(int64_t) { return {}; }
    /// The NodeModifications expansion record `expansion` names (FExpansionRecordBase.NodeModificationsIds,
    /// client type layout; design/building-node-mods.json `expansions`, BuildingNodeModCatalog::
    /// expansion_mods): what a station on a plot whose expansion is finished carries on StationModifications beside the
    /// base building's. Nothing by default.
    virtual std::vector<int64_t> expansion_modifications(int64_t) { return {}; }
};

// What PlotActors is told about the commission boards and drop boxes from outside, at construction: GameServer builds
// it from C5 (net/game_server/commissions.inl, the starting areas' own boards), a test by hand.
struct PlotCommissions {
    /// config/crafting.json's `commission_boards`, and false while design/commissions.json is missing or rejected
    /// (CommissionCatalog::empty). Off, no node board or drop box stands, as none of C5's does.
    bool on = true;
    /// The drop box's class and the legacy box's IC (design/commissions.json's `turn_in_box`,
    /// CommissionCatalog::box_class()): what a box's population instance, which names its IAD, ICD and PID, does not
    /// carry. Unset, no drop box stands.
    std::optional<aoc::world::TurnInBoxClass> box;
    /// The boards and boxes this server stands by itself already (C5), by the population instance each was placed from
    /// and where. A spawn of one of those instances within StandingSpots::kMatchCm (x and y) of its spot is that board or
    /// box, not a second one; the instance alone would be too much, one record is placed many times (Aven's End's drop
    /// box, 0x5429e6031de6008f, stands at every other node too). The same rule the NPC the population already stands
    /// is matched by.
    aoc::world::StandingSpots stands;
};

class PlotActors {
public:
    static constexpr const char* kMap = NodeLayoutReplicators::kMap;

    /// A spawn the filter answers true for is never stood, whatever its kind:
    /// sync asks it of every spawn that gets past commission_refusal (NPCs,
    /// stations, scaffolds, lights, and the boards and boxes that pass it).
    /// Production's filter answers false for all but an NPC the population
    /// already stands and the starting places' own stations (develop-sync D2).
    using SpawnFilter = std::function<bool(const aoc::world::PlotActorSpawn&)>;

    PlotActors(const aoc::world::CityNodeCatalog& catalog, const aoc::world::NodeLayoutCatalog& layouts,
               const NodePlots& plots, const aoc::world::PlotPopulationCatalog& populations,
               const aoc::abilities::SkillTreeCatalog& skills, IPlotActorSink& sink, SpawnFilter skip = {},
               PlotCommissions commissions = {}, bool mailboxes_on = true, bool all_lights = true);

    /// `radius_cm`: the open radius (GameServer's world_object_radius_cm_).
    void tick(::ClientTable& clients, double radius_cm, int tick_ms, int opens_per_tick);

    /// A node's level or one of its plots changed: recomputes its actor set,
    /// diffing by stable spawn key -- a vanished actor is retired (closed on
    /// every connection by the next `tick`), a new one added. Sends nothing.
    void node_changed(int64_t node_guid);

    struct Station {
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        std::string class_path;
        bool processing = false;
        // What a processing job is stored against: node, plot, station class (and the ordinal among that plot's
        // stations of the class), so a set swap by a level change, an expansion or a demolition keeps the job.
        std::string key;
        std::string spawn_key;  // the spawn's own key (node:plot:set:entry), what jobs were stored against before `key`
        int64_t node = 0;       // the node the station stands in: whose tax a craft pays and whose treasury it fills
        std::array<double, 3> at{};  // where the station actor stands (its spawn's x/y/z): what a player's reach to it is measured to
    };
    /// A station's InteractableComponent is its actor + 2 (PlotActorEmitter::station_payload,
    /// plot_actor_emitter.cpp:480/531, `ic_guid_export` / `ic_guid`).
    static constexpr uint64_t kInteractableComponentOffset = 2;
    /// The station actor a 943, 842 or 299 names (the actor, not its IC): station_for_ic of its component.
    std::optional<Station> station_for_actor(const aoc::protocol::emit::FIntrepidNetworkGUID& actor) const;
    /// The job keys (Station::key) of the stations standing on `plot` of `node` now -- what a processing job whose
    /// key is not among them has lost (ProcessingJobs::settle_orphans). Nothing when the node is not one this server
    /// has synced: its stations are unknown, not gone.
    std::optional<std::set<std::string>> station_keys(int64_t node, int64_t plot) const;
    /// The station whose stably-named InteractableComponent is `ic` (the
    /// actor + 2, PlotActorEmitter::station_payload) -- what a 78 names when
    /// the player interacts with it (docs/plot-actors.md, "Interacting with a
    /// station"). Nothing for any other object, a retired station included,
    /// and nothing for a scaffold (it has an IC too, but no window).
    std::optional<Station> station_for_ic(const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const;
    /// The station nearest to `from` (x, y, z) -- a processing one alone when `processing` -- and the distance to it
    /// in cm, measured as nearest_box measures; nothing when none stands. The `!process` dev command finds a town's or
    /// plot's station this way, then hands the 943 it writes to the call a client's 943 reaches.
    std::optional<std::pair<Station, double>> nearest_station(const std::array<double, 3>& from, bool processing) const;

    /// A plot NPC F can be pressed on: its InteractableComponent is the actor + 24
    /// (NpcEmitter::kInteractableOffset), where `mint` reserves it.
    struct Npc {
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        aoc::protocol::emit::FIntrepidNetworkGUID interactable;
        int64_t node = 0;              // the node of the plot it stands on: the dialogue's target node
        int64_t plot = 0;              // that plot: what a vendor's expansion predicate asks after
        uint64_t spawn_record = 0;     // the t230 instance (StarterNpcCatalog::plot_npc)
    };
    /// The plot NPC whose InteractableComponent is `ic` -- what a 78 names. Nothing for any other object,
    /// a retired NPC, or an NPC without an interaction of its own.
    std::optional<Npc> npc_for_ic(const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const;
    /// Where plot NPC `actor` (an ObjectId) stands, nothing for another actor.
    std::optional<std::array<double, 3>> npc_position(uint64_t actor) const;
    /// The plot NPC nearest to `from` (x, y, z) among those F can be pressed on for which `accept` is true, and the distance
    /// to it in cm; nothing when none passes. The `!market open` dev command asks for the Marketplace Manager this way.
    std::optional<std::pair<Npc, double>> nearest_npc(const std::array<double, 3>& from,
                                                      const std::function<bool(const Npc&)>& accept) const;
    /// Every plot NPC standing at `node` now that F can be pressed on (what `nearest_npc` and `npc_for_ic` count), each as
    /// `npc_for_ic(its interactable)` gives it, in ascending actor ObjectId order. Empty for a node with none, a node that
    /// was never stood and an unknown node; a retired NPC is not listed. `node_changed` stands them synchronously, so the
    /// answer after it is what stands there now. The Marketplace's closing rule asks it whether a Marketplace Manager stands
    /// at a node (MarketplaceRelay::manager_stands, net/game_server/marketplace.inl), after `stood_level` says the node was stood.
    std::vector<Npc> npcs_at(int64_t node) const;
    /// The level `sync` stood `node` at last: what IPlotActorSink::node_level answered then, which is Wilderness (0) for every node
    /// while the level component has not loaded its table (NodeLevelService::level_if_loaded). Nothing for a node never stood
    /// (no `sync` ran for it, or the catalog does not know it). npcs_at answers the same empty list for a node that stands no NPC
    /// and for one never stood, or stood at Wilderness while its table now says Town, so a reader that must tell "no Manager
    /// stands" from "not stood at the level it holds" compares this with the level it holds now.
    std::optional<uint8_t> stood_level(int64_t node) const;
    /// Plot NPC `actor` (an ObjectId) by its whole GUID, ServerId and Randomizer with it -- what an RPC naming it
    /// carries (the Citizenship Manager's 205, buy_1_tax_cert f411) -- nothing for another actor.
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> npc_actor(uint64_t actor) const;
    /// Whether `cs` has plot NPC `actor` open.
    bool npc_open(const ClientState& cs, uint64_t actor) const;

    /// A node's commission board a player can press F on (PlotActorKind::Board). Its InteractableComponent is the actor
    /// + 2 (CommissionBoardEmitter::kInteractableOffset), which a 78 names.
    struct Board {
        std::string key;       // the spawn's key (node:plot:set:entry); "plot:" + key is the board's id in ClientState's commission windows
        std::string class_path;  // /Game/DesignAssets/Quests/Commissions/CommissionBoard_Node<Artisan|Default|Hunting|Mayoral|Adventure_Dunir>.<the same>_C
        int64_t node = 0;      // the node it stands in: whose biome picks an Artisan board's list
        int64_t definition = 0;  // its CommissionBoardId (t61); 0 where the population gives none (the Mayoral and Hall Default boards)
        std::array<uint32_t, 4> board_guid{};  // ACommissionBulletinBoard::BoardGuid: what its list names (CommissionBoardEmitter::board_guid_for)
        std::array<double, 3> at{};  // where it stands (its spawn's x/y/z)
        double yaw_deg = 0;          // which way it faces (its spawn's yaw)
    };
    /// A node's commission drop box (PlotActorKind::TurnInBox); its InteractableComponent is the actor + 2 as well
    /// (TurnInBoxEmitter::kInteractableOffset).
    struct Box {
        std::string key;       // the spawn's key; "plot:" + key is the box's id in ClientState's turn-in window
        int64_t node = 0;      // the node a turn-in window names
        std::array<double, 3> at{};  // where it stands (its spawn's x/y/z)
    };
    /// The node board whose InteractableComponent is `ic` -- what a 78 names when the player presses F on it. Nothing
    /// for any other object (a station's IC, a box's, the board's own actor) and nothing for a retired board.
    std::optional<Board> board_for_ic(const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const;
    /// The same for a drop box.
    std::optional<Box> box_for_ic(const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const;
    /// The node board whose spawn key is `key` (Board::key): what a 718 finds a preview's board by, through its id in
    /// ClientState's commission previews ("plot:" + key). Nothing for an unknown key, a retired board, or a box's key.
    std::optional<Board> board_for_key(const std::string& key) const;
    /// Every node board standing at `node` now, in key order: what `!mayorcom <node> go` finds the Mayoral board by.
    std::vector<Board> boards_at(int64_t node) const;
    /// The drop box nearest to `from` (x, y, z), and the distance to it in cm; nothing when none stands. A delivery
    /// (994) names no box, so the server asks which one the player is at.
    std::optional<std::pair<Box, double>> nearest_box(const std::array<double, 3>& from) const;

    /// A town mailbox (PlotActorKind::Mailbox, docs/mail.md "The mailbox"): it opens through MailboxEmitter and lives as a
    /// station does; its InteractableComponent is the actor + 2 (MailboxEmitter::kInteractableOffset), which a 78 names. None
    /// stands while AOC_MAIL is off (the constructor's `mailboxes_on`).
    struct Mailbox {
        std::string key;  // the spawn's key (node:plot:set:entry)
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        int64_t node = 0;  // the node it stands in: the mail's <Node> is not this (a mail names its own node)
        std::array<double, 3> at{};  // where it stands (its spawn's x/y/z): what the 10 m checks measure to
        std::array<uint32_t, 4> guid{};  // its MailboxGuid (MailboxEmitter::mailbox_guid_for(key)): the 199's, the h19-h22's
    };
    /// The mailbox whose InteractableComponent is `ic`. Nothing for any other object (a station's IC, a box's, the
    /// mailbox's own actor) and nothing for a retired mailbox.
    std::optional<Mailbox> mailbox_for_ic(const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const;
    /// The live mailbox whose spawn key is `key`; nothing for another key or a retired one.
    std::optional<Mailbox> mailbox_for_key(const std::string& key) const;
    /// How many mailboxes stand now, over every node synced.
    size_t mailbox_count() const;

    /// A construction scaffold a player can deliver crates to (its IC is the actor + 2, like a station's;
    /// protocol notes "Construction contributions": deliver_mining f575 names IC 994554 of
    /// actor 994552).
    struct Scaffold {
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        aoc::protocol::emit::FIntrepidNetworkGUID ic;
        aoc::world::NodePlotRef node_plot;  // the plot the scaffold's AoCNodePlot block names
        std::array<double, 3> at{};         // where the scaffold stands (its spawn's x/y/z)
    };
    /// The scaffold whose InteractableComponent is `ic` -- what a 78 names when the player delivers a crate.
    /// Nothing for any other object (a station's IC included), and nothing for a retired scaffold.
    std::optional<Scaffold> scaffold_for_ic(const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const;

    /// How far waking a scaffold for one connection has got.
    enum class Wake { Pending, Ready, Failed };
    /// Holds `scaffold` awake on `cs` for a delivery: a dormant view is reopened (with the viewer maps and no
    /// exports, the wake-up shape every actor kind here uses) and kept from its Dormancy close. Call it each
    /// tick until Ready; `channel` is then the scaffold's channel, open on the client. Failed: this connection
    /// has no view of the scaffold (never opened, or out of channels) -- the 78 cannot be honoured.
    Wake wake(ClientState& cs, const std::string& client_key, const Scaffold& scaffold, uint32_t& channel);
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> pawn_guid(const std::string& client_key) {
        return sink_.pawn_guid(client_key);
    }
    /// Ends the hold: the next `tick` sends the view's Dormancy close again. A no-op without a view.
    void release(ClientState& cs, const Scaffold& scaffold);
    /// The viewer's crate went onto or off the back: every scaffold view of `cs` is reopened on a later tick
    /// with the crate input shown or hidden for it (open_fragments decides).
    void refresh_scaffolds(ClientState& cs) const;
    void refresh_node_stations(ClientState& cs, int64_t node_id) const;

private:
    struct Actor {
        aoc::world::PlotActorSpawn spawn;
        aoc::protocol::emit::FIntrepidNetworkGUID guid;
        // Scaffold: this actor's ordinal among its plot's scaffolds of the
        // same class (the tail_marker step, see open_fragments).
        uint8_t ordinal = 0;
        // Npc: what the sink dressed it as, built once per sync.
        std::optional<aoc::world::NpcPlacement> npc;
    };

    void sync(int64_t node_guid);
    void stand_world_spawns();
    // The NodeModifications of `plot`'s finished expansions (NodePlots::enabled_expansions, the sink's
    // expansion_modifications), each once: what its stations carry on StationModifications beside the base building's.
    std::vector<int64_t> expansion_modifications(int64_t node, int64_t plot) const;
    // The live actor of one of `kinds` whose InteractableComponent is `ic`, `offset` past the actor: what every *_for_ic
    // starts from. Nothing for another object, a retired actor, or a GUID whose ServerId or Randomizer is not the actor's.
    const Actor* actor_for_ic(const aoc::protocol::emit::FIntrepidNetworkGUID& ic, uint64_t offset,
                              std::initializer_list<aoc::world::PlotActorKind> kinds) const;
    // Station::key of a station actor: node, plot, class and the ordinal among the plot's stations of the class.
    std::string job_key(const Actor& actor) const;
    // Why a Board or TurnInBox spawn is not stood, empty when it is. PlotActors' own reasons: the switch is off, no drop
    // box shape was handed in, or C5 stands it already (PlotCommissions::stands). Anything else is the emitter's, asked of
    // the placement this spawn would open as (CommissionBoardEmitter::refusal, TurnInBoxEmitter::refusal).
    std::string commission_refusal(const aoc::world::PlotActorSpawn& spawn) const;
    // The GUID this spawn's actor opens with: the block its key names, minted as a plot actor's. Idempotent per key.
    aoc::protocol::emit::FIntrepidNetworkGUID actor_of(const aoc::world::PlotActorSpawn& spawn) const;
    // The Npc an actor is: nothing for any actor that is not a plot NPC, or has no interaction of its own. The one place an
    // Actor becomes an Npc (npc_for_ic, nearest_npc, npcs_at).
    static std::optional<Npc> npc_of(const Actor& actor);
    static Board board_of(const Actor& actor);
    static Box box_of(const Actor& actor);
    static Mailbox mailbox_of(const Actor& actor);
    // `cs`'s own CharacterGuid goes into the station IC's visibility maps.
    std::vector<aoc::protocol::emit::BunchWriter> open_fragments(const ClientState& cs, const Actor& actor,
                                                                 uint32_t channel, uint32_t sequence,
                                                                 bool with_exports,
                                                                 const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>&
                                                                     channeler_pawn = std::nullopt) const;
    // Reopens `view` if dormant, then closes and releases its channel.
    // False: not done this tick (no channel, a reliable bunch still pending
    // on it, or the reopen is still going).
    bool close_view(ClientState& cs, const std::string& client_key, const Actor& actor,
                    PlotActorViews::View& view);

    const aoc::world::CityNodeCatalog& catalog_;
    const aoc::world::NodeLayoutCatalog& layouts_;
    const NodePlots& plots_;
    const aoc::world::PlotPopulationCatalog& populations_;
    const aoc::abilities::SkillTreeCatalog& skills_;
    IPlotActorSink& sink_;
    SpawnFilter skip_;
    PlotCommissions commissions_;
    bool mailboxes_on_ = true;  // AOC_MAIL: off, no Mailbox spawn stands
    bool all_lights_ = true;    // AOC_BUILDING_LIGHTS: torch, no Light spawn but the torch stands
    std::map<uint64_t, Actor> actors_;   // by actor ObjectId
    // Removed by node_changed but still open on some connection; kept until
    // no connection has a view of it, and revived if the same key returns.
    std::map<uint64_t, Actor> retired_;
    std::map<int64_t, uint8_t> stood_levels_;  // the nodes `sync` has computed, each with the level it stood them at: whose stations station_keys knows
    bool world_stations_stood_ = false;        // true once startup stood at least one node-less world station (PlotPopulationCatalog::world_spawns)
    // Station actors a `sync` kept under the same key with other StationModifications (an expansion finished, or was
    // taken back): the next `tick` marks every connection's view of one for a reopen, which carries the new list.
    std::set<uint64_t> restated_;
    std::set<std::string> skipped_;  // undressed NPC and uncaptured light classes, refused boards and boxes: logged once
    std::chrono::steady_clock::time_point next_tick_{};
    // actors_ by square of the open radius, so `tick`'s opening pass asks the nine squares round a player instead of every
    // plot actor for every player: that walk was 1.8 % of the live combat thread (perf, 2026-11-02, ~45 players). Built
    // again from actors_ on the first tick after `sync` changed them, or when the radius changes; nothing else moves one.
    std::unordered_map<uint64_t, std::vector<uint64_t>> cells_;
    double cells_side_ = 0;
    bool cells_stale_ = true;
    std::vector<uint64_t> near_;   // `ids_near`'s answer, reused
    uint64_t cell_of(double x, double y) const;
    // The actors in the nine squares round (x, y), ascending by id as actors_ iterates: every one within `radius_cm` is
    // among them.
    const std::vector<uint64_t>& ids_near(double x, double y, double radius_cm);
};

}  // namespace aoc::net
