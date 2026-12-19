#pragma once
// Standalone AGatherableActor nodes -- a tree, an ore vein, a mining
// deposit -- that open on their own actor channel instead of riding a
// FoliageData 945 (docs/gathering-wire.md "Actor-Pfad (GatherableActor)").
// Stage 1: a GM command spawns one and one player can harvest it live, end
// to end. It owns the nodes (def, rarity, position, actor/IC guid,
// GatherableGuid, gathered flag, respawn time, harvester) and the per-
// connection view lifecycle (ClientState::GatherableView, client_state.h).
//
// Follows the effect engine's own split (src/net/effect_engine.h, "WHERE
// THE LINE IS"): this class owns the rules and builds the wire bunches
// (GatherableActorCodec is a pure codec, no GameServer dependency, so
// nothing stops it), but every send, every channel and every GameServer-
// only lookup (a character's snapshot, its inventory, the certification
// gate, the reward roll) goes through `IGatherableActorSink`, which
// `GameServer` implements with a private nested relay -- the pattern
// docs/code-conventions.md names for tier 2 of the `game_server.h` split,
// and the "no new code in game_server.h" rule this component follows:
// `GameServer` keeps one member, the relay, and a tick call.
//
// Channels are taken from the same population pool loot piles and foliage
// cells already share. A view's channel is released back to it -- ack-
// gated, the same PopulationChannelPool::release/reclaim cycle every other
// population channel already uses -- once its player walks past 1.25x the
// visibility radius (`tick`'s own relevancy-close pass) or the node itself
// is despawned (`despawn`); never while dormant without a reopen first (a
// dormant channel is never closed directly, "Destroying a dormant actor",
// docs/gathering-wire.md), and never while the view is mid-delivery or its
// player is harvesting it.
//
// Stage 2 adds a `no_inplace_respawn` spawn option for a spawner-placed
// node (as opposed to a GM's `!gatherable` one): it is never respawned on
// the spot, only reported once through `take_harvested` for a driver (not
// this file) to remove and replace elsewhere.
//
// A freehold's planted plants (docs/freeholds.md "Planting") are nodes of
// this component too, in two kinds. `spawn_growing` is a plant still growing:
// the native APlaceableGatherableActor (GatherableActorFields::foliage_state),
// which offers nothing to press (docs/freeholds.md:851-854), so `try_interact`
// ignores it, and which `grow` steps through its EFoliageState. `spawn_planted`
// is the full-grown one, an ordinary choppable GatherableActor with the plant's
// stored rarity. Both are PLANTED -- the harvest's quality is raised to the
// rarity's floor (GatheringNode::gatherable_planted) and the node is never
// respawned in place: a harvest removes the plant ("Gone, slot freed", the
// user, 2026-10-15), which the planting component sees through `node()` and
// acts on -- and both carry a `harvest_owner`: only that character may harvest
// the plant, empty meaning anyone. A world node has none of this, and every
// path it takes is as it was.
//
// What is unverified, named as such at each site below: the respawn wire
// shape, including its own IC un-lock (no capture runs a session long
// enough to show a node actually respawning, so both `respawn_update`'s
// bGathered=0 combination and its h3/h10 clear are this server's own
// construction, the latter borrowed from a hunting fixture rather than
// evidenced for this use).
#include "items/inventory.h"
#include "net/character/character_position.h"
#include "net/connection/client_state.h"
#include "net/npc/npc_emitter.h"
#include "net/npc/population_delivery.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/gathering/gatherable_actor_codec.h"
#include "protocol/emit/interactable_channel_codec.h"
#include "protocol/net_guid_allocator.h"
#include "stats/stat_sheet.h"
#include "world/character.h"
#include "world/gathering/gathering.h"
#include "world/gathering/gatherable_actor_pids.h"
#include "world/gathering/gatherable_spawner.h"
#include "world/monster_population.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <unordered_map>
#include <optional>
#include <queue>
#include <set>
#include <string>
#include <vector>

namespace aoc::util { class TickWorkers; }

namespace aoc::net {

// Everything a GatherableActors component asks its host to do: send a
// bunch, manage a channel, look a character up, commit a harvest session,
// grant its reward. Told what to do, not handed a list, the same reasoning
// IEffectSink documents -- the order between two sends is part of the
// behaviour (the wake-up reopen or wake update before ChannelingData start,
// docs/gathering-wire.md "78 -> try_interact").
class IGatherableActorSink {
public:
    virtual ~IGatherableActorSink() = default;

    /// The channel this connection uses for `actor`, taking one from the
    /// population pool if it has none yet (GameServer::acquire_channel).
    /// Zero means every index is in use or still closing.
    virtual uint32_t acquire_channel(ClientState& cs, uint64_t actor) = 0;

    /// Pushes whatever `delivery` still has, through GameServer::
    /// deliver_population_view -- the fresh-open-with-exports path, which
    /// may span more than one tick for a large open.
    virtual bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel,
                         aoc::net::PopulationDelivery& delivery) = 0;

    /// One whole reliable bunch, through GameServer::send_reliable_blocks --
    /// the wake-up reopen, the gathered/respawn deltas: everything this
    /// component itself builds a payload for and does not need the
    /// multi-tick PopulationDelivery machinery for.
    virtual bool send_reliable(ClientState& cs, const std::string& client_key, uint32_t channel,
                               const aoc::protocol::emit::BunchWriter& block) = 0;

    /// A Dormancy close (reason 1, not paused, kept for resend) through
    /// GameServer::send_channel_close -- never a Destroyed close: a channel
    /// is only ever fully let go by `close_and_release` below, and only
    /// after being woken with a reopen first if it was dormant.
    virtual bool close_dormancy(ClientState& cs, const std::string& client_key, uint32_t channel) = 0;

    /// Lets `actor`'s channel go for good: the default-reason close (kept
    /// for resend, paused) through GameServer::send_channel_close, then the
    /// pool's own release (GameServer::release_channel) so a later
    /// `reclaim_channels` can hand the index to another actor once the
    /// client has acknowledged it -- the same close-then-release block
    /// monster_population.inl's own `drop_population_views` already sends
    /// a departed monster's view through. The caller must reopen a dormant
    /// view first (a dormant channel is never closed directly, "Destroying
    /// a dormant actor", docs/gathering-wire.md) -- this call always sends
    /// the closing (non-Dormancy) close. False only when the close itself
    /// could not be sent, in which case the channel is abandoned
    /// (PopulationChannelPool::abandon) rather than released -- either way
    /// the caller drops its own view, since the actor is stranded on this
    /// connection from here on regardless.
    virtual bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel,
                                   uint64_t actor) = 0;

    /// Hands back every channel this connection has released whose close
    /// the client has since acknowledged (GameServer::reclaim_channels,
    /// PopulationChannelPool::reclaim) -- called once per client every
    /// tick here rather than relied on from the monster/world-object
    /// ticks, which return at once with nothing loaded and so would never
    /// call it on a server running gatherable nodes alone.
    virtual void reclaim_channels(ClientState& cs) = 0;

    /// A fresh server-minted NetGUID block for `key` (idempotent: the same
    /// key always answers the same block), through GameServer::
    /// allocate_player_block -- used both to mint a node's own actor and to
    /// read a harvester's already-allocated pawn back out for the IC's own
    /// InteractingPlayer field. `quiet`, set only for a spawner-flagged
    /// node's own mint (`spawn`), logs the allocator's per-block line at
    /// debug instead of info (net_guid_allocator.h): a GM's handful of
    /// spawns is worth an info line each, a spawner's tens of thousands
    /// over a session are not.
    virtual aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key, bool quiet = false) = 0;

    /// The connection's character, or nothing for a connection that is not
    /// logged in yet.
    virtual std::optional<aoc::world::CharacterSnapshot> character(const std::string& client_key) = 0;

    /// The character's own inventory (for the tool-slot check `Gathering::
    /// start_interaction` needs), or nothing when it has none loaded.
    virtual std::optional<aoc::items::InventorySnapshot> inventory(const std::string& character_id) = 0;

    /// This server's synchronized clock (GameServer::synchronized_seconds),
    /// the same one every other gathering session is started against.
    virtual double now_seconds() = 0;

    /// A fresh random instance-id string, the same generator every other
    /// item/pile/callout guid on this server mints from
    /// (GameServer::random_item_instance_id) -- what a node's own
    /// GatherableGuid is parsed from, the loot pile's own GUID rule.
    virtual std::string random_instance_id() = 0;

    /// Commits `session` to `cs.gathering`: the certification gate, the
    /// duration formula, and the one field the caller's own kind of session
    /// needs beyond what `Gathering::start_interaction` already filled in
    /// (GameServer::start_interaction_session, extracted from
    /// handle_hunting_interaction for exactly this reuse). False only when
    /// the certification gate itself rejects -- it logs its own line, so
    /// nothing here needs to log again, and `cs.gathering` is left
    /// untouched. A harvest of something else still running on `cs` is
    /// interrupted first (GameServer::interrupt_gathering, docs/gathering-
    /// wire.md "Interrupt: 175"), which for another node of this component
    /// comes back here as `abandon`.
    virtual bool start_session(ClientState& cs, const std::string& client_key, aoc::world::GatheringSession session,
                               const aoc::world::CharacterSnapshot& state, const std::string& subject,
                               uint64_t gatherable_actor, uint8_t gatherable_rarity) = 0;

    /// UCharacterSecondaryInfo.ChannelingData start on the harvester's own
    /// pawn, target = the node's actor, InteractInfo 0/0 -- exactly hunting's
    /// own send (GameServer::send_channeling_start). Reads the session back
    /// out of `cs.gathering`, which `start_session` above must have already
    /// committed.
    virtual bool channeling_start(ClientState& cs, const std::string& client_key,
                                  const aoc::protocol::emit::FIntrepidNetworkGUID& target) = 0;

    /// ChannelingData finish (all four optional slots unset) -- hunting's own
    /// finish send, `GameServer::send_channeling_finish`
    /// (game_server_gathering.inl, next to `send_channeling_start`), shared
    /// with `finish_hunting_harvest` the same way `channeling_start` above
    /// already is. `status` is InteractableChannelCodec::
    /// kChannelingFinishSuccess for a harvest that ran its course,
    /// kChannelingFinishFail for one `abandon` ends.
    virtual void channeling_finish(ClientState& cs, const std::string& client_key,
                                   const aoc::protocol::emit::FIntrepidNetworkGUID& target, uint8_t status) = 0;

    /// The loot roll, the grant, the XP and the bag-full overflow pile --
    /// GameServer::grant_gathering_reward, unchanged, `pile_position` the
    /// node's own position.
    virtual void grant_reward(ClientState& cs, const std::string& client_key,
                              const aoc::world::CharacterSnapshot& state, const aoc::world::GatheringNode& node,
                              const aoc::net::CharacterPosition& pile_position) = 0;

    /// The item definitions a broken tool is told apart by
    /// (`Gathering::start_interaction`, docs/durability.md "Broken"); nothing
    /// leaves the tool's durability unlooked-at (config/durability.json
    /// `broken_tool_refused` off). Pure, so a sink cannot forget the refusal
    /// below and leave that branch undriven.
    virtual const aoc::items::ItemDefinitionCatalog* item_definitions() = 0;

    /// A harvest refused because the tool in `slot` is broken: the player is
    /// told (DurabilityService::tell_broken_tool).
    virtual void broken_tool(ClientState& cs, const std::string& client_key,
                             const aoc::world::CharacterSnapshot& state, const aoc::items::InventorySnapshot& inventory,
                             aoc::items::EquipSlot slot, const std::string& subject) = 0;
};

class GatherableActors {
public:
    // `respawn_override_seconds`: AOC_GATHERABLE_RESPAWN_SECONDS, read by the
    // caller and injected here rather than read from the environment inside
    // this class (item 5) -- the same value `finish` used to fetch itself on
    // every call. `std::nullopt` (the default) means "no override, use the
    // def's own timing", the shape every production caller but a test gets.
    GatherableActors(const aoc::world::GatheringCatalog& gathering_catalog,
                     const aoc::world::GatherableActorPidCatalog& pid_catalog, double visibility_radius_cm,
                     IGatherableActorSink& sink, std::optional<double> respawn_override_seconds = std::nullopt)
        : gathering_catalog_(gathering_catalog), pid_catalog_(pid_catalog),
          visibility_radius_cm_(visibility_radius_cm), interact_reach_cm_(visibility_radius_cm), sink_(sink),
          respawn_override_seconds_(respawn_override_seconds) {}

    /// How near (horizontally, cm) a pawn must be to interact with a node; the visibility radius it opens at by default.
    void set_interact_reach_cm(double cm) { interact_reach_cm_ = cm; }

    // ── Naming, for the GM command (pure -- no sink call needed) ──────────

    /// One kind with a known PID, as `!gatherable list` shows them.
    struct KnownKind {
        std::string label;      // design/gatherable-actor-pids.json's own key, e.g. "willow"
        uint64_t def_id = 0;
        std::string def_name;   // the GatherableActorDef's own record name, e.g. "Tree_WeepingWillow_Large"
    };
    std::vector<KnownKind> known_kinds() const;

    /// `<name|0xdef>` -> a GatherableActorDef id. A `0x...` argument is the
    /// id itself. Otherwise: the PID catalog's own labels first,
    /// case-insensitive ("willow" -> 0x5429e633bc390072, "Tree_Oak_Large_2")
    /// -- exactly the kinds `spawn` below can actually open, so this is the
    /// path every ordinary `!gatherable <name>` takes; then an exact
    /// GatheringCatalog record name (`gatherable_actor_defs_by_name`, first
    /// match -- a name like "Stone_Limestone_Large" is not unique across
    /// rarity variants, docs/gathering-wire.md "Rarity"). Neither branch
    /// checks for a known PID itself: `spawn` does that, so a name that
    /// resolves here but has no seeded PID still gets a clear refusal
    /// there rather than a silent nullopt here.
    std::optional<uint64_t> resolve_name(const std::string& query) const;

    // ── Spawning (the GM command, and a spawner's own placements) ─────────

    struct SpawnOutcome {
        bool ok = false;
        uint64_t actor = 0;
        std::string def_name;
        std::string error;   // set when !ok
    };
    /// Registers a node in memory; the tick delivers it. Refuses (with a
    /// log line) a def id nothing resolves or one with no PID -- of the
    /// export's 454 defs, the 339 with one can be opened on the wire
    /// (GatherableActorPidCatalog). `no_inplace_respawn`: a spawner
    /// placement (unlike a GM's `!gatherable` one, which leaves this
    /// false) that `finish` never schedules an in-place respawn timer for
    /// -- `take_harvested` reports it instead, for a driver to remove and
    /// spawn its replacement elsewhere (item 3). It also quiets this
    /// spawn's own NetGUID-block mint to a debug line
    /// (`IGatherableActorSink::allocate_block`'s own `quiet`): a spawner
    /// mints one of these per placement, at whatever rate the driver
    /// materialises them, not per GM command. `rotation_pyr_deg`: the
    /// pitch, yaw and roll (degrees) the open stands it at -- a spawner's
    /// rare on a rock leans with the landscape (world/gathering/ground_lean.h);
    /// nothing stands it upright, as every GM node does.
    SpawnOutcome spawn(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm,
                       bool no_inplace_respawn = false,
                       std::optional<std::array<double, 3>> rotation_pyr_deg = std::nullopt);

    // ── A freehold's planted plants (docs/freeholds.md "Planting") ─────────

    /// EFoliageState Adult (Infancy 0, Juvenile 1, Adult 2, Empty 3:
    /// client type layout), the state a plant is
    /// chopped at -- "Full-grown only" (the user, 2026-10-15). A growing node is
    /// always below it; at it the planting component despawns the growing node
    /// and plants a choppable one in its place (`spawn_planted`).
    static constexpr uint32_t kAdultFoliageState = 2;

    /// What makes a node a freehold's plant.
    struct Planting {
        /// The character allowed to harvest it: the id string of
        /// CharacterSnapshot::identity.id (FreeholdOwnership::character is the
        /// same string). Empty: anyone may.
        std::string harvest_owner;
        /// The turn it was planted at, degrees (the plant row's `yaw`), written
        /// into the open's rotation. 0 for every world node.
        double yaw_deg = 0;
    };

    /// A plant that can be chopped: a node as `spawn` makes it, with the same
    /// refusals, that is PLANTED -- the harvest raises the quality to the floor
    /// of `rarity` (GatheringNode::gatherable_planted), a harvest is never
    /// followed by a respawn on the spot, and only `planting.harvest_owner` may
    /// harvest it. `rarity` is the plant's stored one, 0-6.
    SpawnOutcome spawn_planted(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm, Planting planting);

    /// A plant that is still growing: the same node, but the open is the native
    /// APlaceableGatherableActor shown at `foliage_state` (GatherableActorCodec,
    /// `GatherableActorFields::foliage_state`) and `try_interact` ignores it --
    /// nobody can harvest a plant that is not full-grown. Refused, besides what
    /// `spawn` refuses, for a state at or above kAdultFoliageState: that plant
    /// is `spawn_planted`'s. `grow` steps it.
    SpawnOutcome spawn_growing(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm, Planting planting,
                               uint32_t foliage_state);

    /// Steps a growing plant to `foliage_state`, below kAdultFoliageState, and
    /// tells every connection that has a view of it: an open view gets
    /// GatherableActorCodec::foliage_update (h29 alone), a dormant one is
    /// reopened (the idle reopen is built from the node, so it carries the new
    /// state) and goes dormant again on the tick, and a view still mid-delivery
    /// is left as it is -- its open was built at the old state and shows it
    /// until the connection's next reopen (the one limit: ClientState keeps no
    /// field for a state owed to a view, and client_state.h is in ~70 files).
    /// The same state again is a no-op that is true. False, with `refusal` set,
    /// for an unknown node, one that is not a growing plant, or a state at or
    /// above Adult (the swap for `spawn_planted` is the caller's).
    bool grow(uint64_t actor_id, uint32_t foliage_state, ::ClientTable& clients, std::string& refusal);

    // ── Field 78: ServerInteractWithInteractableComponent on actor+2 ──────

    /// True when `ic_object_id` names one of this component's own nodes --
    /// whether or not the interaction was actually allowed, so the caller
    /// (loot_piles.inl's own field-78 fallthrough) never tries hunting next
    /// for an id that is already ours. A plant still growing is never
    /// interactable (it offers nothing to press, and is chopped at Adult only),
    /// and a plant with a `harvest_owner` is harvested by that character alone;
    /// both are ignored the way an out-of-range press is. A node with neither
    /// (every world node) is as it always was.
    bool try_interact(ClientState& cs, const std::string& client_key, uint64_t ic_object_id);

    // ── finish_gathering's own gatherable branch ───────────────────────────

    /// Called once `cs.gathering->node.gatherable_actor` is set and the
    /// session is due (game_server_gathering.inl's `finish_gathering`).
    /// `clients` is every connection, not just the harvester's -- item 3,
    /// docs/gathering-wire.md "Actor-Pfad (GatherableActor), stage 1":
    /// `gathered_update` goes to every one of them that has a view.
    void finish(::ClientTable& clients, ClientState& cs, const std::string& client_key,
               const aoc::world::CharacterSnapshot& state, const aoc::world::GatheringNode& node);

    // ── An interrupted harvest (GameServer::interrupt_gathering) ───────────

    /// The harvest `client_key` had running on `actor_id` ended without its
    /// reward (combat, a move, death, another interaction -- docs/gathering-
    /// wire.md "Interrupt: 175"); the caller has already taken the session
    /// off `cs.gathering`. Ends the harvester's cast bar (ChannelingData
    /// finish, FINISH_FAIL) and frees the node at once -- the lock and the
    /// view's `harvesting` -- so the same player, or anyone, can start it
    /// again straight away rather than a tick later through
    /// `release_abandoned_harvests`. Nothing is granted and the node is not
    /// gathered. A despawn deferred while it was busy still completes on the
    /// next tick (`release_abandoned_harvests`). A node that no longer
    /// exists still gets its cast bar ended, against a null target. The
    /// harvester's view is closed and let go, so the tick reopens the node
    /// to it without the start's "in use by" IC state.
    void abandon(ClientState& cs, const std::string& client_key, uint64_t actor_id);

    // ── despawn, and the spawner harvest queue ─────────────────────────────

    /// Every spawner-flagged node harvested since the last call, as actor
    /// ids only, and clears the list -- a queue the driver drains on its own
    /// cadence, not a log this component keeps forever (item 3: a spawner
    /// node is never respawned in place, so the driver removes and replaces
    /// it elsewhere instead). The def id and position an earlier version of
    /// this queue also carried were never read by any caller (item 6);
    /// `GatherableSpawnRelay::take_harvested_actor_ids` (game_server.h)
    /// forwards this straight through.
    std::vector<uint64_t> take_harvested();

    /// Closes every connection's view of `actor_id` (a dormant one reopened
    /// first, then closed and released the same way `tick`'s own
    /// relevancy-close pass lets a view go) and removes the node itself --
    /// the driver's own follow-up to a `take_harvested` entry once it has
    /// spawned the replacement, or any other caller done with a node for
    /// good (a GM's `!rares reroll`/removal among them).
    ///
    /// Deferred instead (`despawn_pending` set, no view touched) while the
    /// node is busy, the same two conditions `tick`'s own Pass 0 relevancy-
    /// close already refuses to let a busy view go for (`node_busy`, item
    /// 1): a harvester mid-session, or any viewer's delivery still in
    /// flight. Closing the harvester's own channel out from under it here
    /// used to leave `finish` finding the node already gone -- no loot, no
    /// XP, and the ChannelingData finish never sent. `finish` and
    /// `release_abandoned_harvests` below both check `despawn_pending` and
    /// call `complete_despawn` once their own reason for the busy-ness they
    /// each handle ends; a harvest already running still gets its loot.
    void despawn(uint64_t actor_id, ::ClientTable& clients);

    // ── GM node controls (net/gathering/resource_controls.h) ──────────────

    /// Gathers `actor_id` without a harvest: the same gathered update every
    /// viewer gets after a real one (its lock naming `by_client_key`'s pawn)
    /// and the same aftermath -- the def's own respawn clock, or, for a
    /// spawner node, `take_harvested` -- but no loot. An empty
    /// `by_client_key` (nobody to harvest as) names each viewer's own pawn
    /// in the lock. False, with `refusal` set, for an unknown node, one
    /// already gathered, one a player is harvesting right now or a plant that
    /// is still growing (nothing to harvest there).
    bool mark_gathered(uint64_t actor_id, ::ClientTable& clients, const std::string& by_client_key,
                       std::string& refusal);
    /// A gathered node's respawn falls due now; the next tick's own
    /// `respawn_due` sends it. False, with `refusal` set, for an unknown
    /// node, one not gathered, a spawner node (never respawned in place:
    /// its spawn worker replaces it) or a planted plant (gone once harvested).
    bool respawn_now(uint64_t actor_id, std::string& refusal);

    /// One node as a GM control lists it.
    struct NodeInfo {
        uint64_t actor = 0;
        uint64_t def_id = 0;
        std::string def_name;
        uint8_t rarity = 0;
        double x_cm = 0, y_cm = 0, z_cm = 0;
        bool gathered = false;
        bool spawner = false;  // a rare spawner's placement (`no_inplace_respawn`)
        // Seconds from now until `respawn_at` (gathered && respawns only);
        // nothing when full, a spawner node (never respawned in place: see
        // `spawn`), or a def with no respawn timer at all.
        std::optional<double> respawn_in_seconds;
        // A freehold's plant (`spawn_planted`, `spawn_growing`): a planted one
        // is never respawned, so `gathered` is the planting component's cue to
        // remove it. `foliage_state` is set while it is still growing.
        bool planted = false;
        std::string harvest_owner;
        std::optional<uint8_t> foliage_state;
    };
    std::vector<NodeInfo> nodes() const;
    std::optional<NodeInfo> node(uint64_t actor_id) const;
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> actor_guid(uint64_t actor_id) const;

    // ── The population/foliage-cadence tick ────────────────────────────────

    void tick(::ClientTable& clients, int tick_ms, int opens_per_tick);
    /// The pool `tick` serves the connections on (util/tick_workers.h, AOC_TICK_WORKERS): each connection's three
    /// passes are its own and read the nodes, which nothing changes meanwhile. Null, the default: one after another
    /// on the calling thread, as before.
    void set_workers(aoc::util::TickWorkers* workers);

private:
    struct GatherableNode {
        uint64_t def_id = 0;
        uint8_t rarity = 0;
        double x_cm = 0, y_cm = 0, z_cm = 0;
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        std::array<uint32_t, 4> gatherable_guid{};
        uint64_t interaction_def_id = 0;  // the PID, resolved once at spawn
        bool gathered = false;
        bool respawns = false;
        std::chrono::steady_clock::time_point respawn_at{};
        std::string harvester;  // client_key of whoever holds this node, empty = free
        bool no_inplace_respawn = false;  // a spawner placement (item 3): see `spawn`
        // A `despawn` arrived while `node_busy` -- a harvester, or some
        // view still mid-delivery -- so it was deferred instead of closing
        // views out from under an active session (item 1). `finish` and
        // `release_abandoned_harvests` both complete it (`complete_despawn`)
        // once the reason it was busy ends.
        bool despawn_pending = false;
        // A freehold's plant (spawn_planted, spawn_growing). `planted`: its harvest
        // raises the quality to the rarity's floor (GatheringNode::gatherable_planted)
        // and it is never respawned in place. `harvest_owner`: the only character
        // that may harvest it, empty = anyone (every world node). `foliage_state`:
        // set while it is still growing, the h29 of its open
        // (GatherableActorFields::foliage_state) -- a growing node is never
        // interactable. `yaw_deg`: the turn it was planted at, in the open's rotation.
        bool planted = false;
        std::string harvest_owner;
        std::optional<uint8_t> foliage_state;
        double yaw_deg = 0;
        // The lean `spawn` was given (a spawner's rare on a rock), in the open's rotation; 0 stands it upright.
        double pitch_deg = 0, roll_deg = 0;
    };

    // `spawn`, `spawn_planted` and `spawn_growing`: one body. `planting` is
    // null for every world node; `rotation_pyr_deg` is `spawn`'s own.
    SpawnOutcome spawn_node(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm, bool no_inplace_respawn,
                            const Planting* planting, std::optional<uint8_t> foliage_state,
                            std::optional<std::array<double, 3>> rotation_pyr_deg = std::nullopt);

    GatherableNode* find_by_interactable(uint64_t ic_object_id);

    NodeInfo info_of(uint64_t actor_id, const GatherableNode& gn) const;

    // `finish`'s step 2, shared with `mark_gathered`: the gathered update
    // (h27=1 + the IC lock naming `client_key`'s pawn) to every viewer.
    void broadcast_gathered(::ClientTable& clients, const std::string& client_key, uint64_t actor_id,
                            GatherableNode& gn);
    // `finish`'s step 5, shared with `mark_gathered`: gathered, then a
    // deferred despawn completes, a planted plant stays gathered for good
    // (the planting component removes it), a spawner node goes on
    // `take_harvested`, or the def's own respawn clock starts. May erase the
    // node.
    void after_gathered(uint64_t actor_id, GatherableNode& gn, ::ClientTable& clients);

    // Whether a node is in range to open (the visibility radius). The relevancy close (`tick`'s Pass 0) and the opens
    // (Pass 2) measure off `nodes_near` instead.
    bool in_range(const aoc::net::CharacterPosition& p, const GatherableNode& node) const {
        return std::hypot(node.x_cm - p[0], node.y_cm - p[1]) <= visibility_radius_cm_;
    }

    aoc::protocol::emit::GatherableActorFields fields_for(const GatherableNode& node) const;

    // The first ChSequence for a fresh open on `channel`: continues this
    // connection's own reliable count for it, the same rule GameServer::
    // next_open_sequence follows -- pure ClientState-field access plus
    // NpcEmitter's own static helper, so this needs no sink round-trip.
    static uint32_t first_open_sequence(const ClientState& cs, uint32_t channel);

    // A reopen after a Dormancy close is a channel OPEN, bOpen set, its
    // sequence the channel's next -- delivered through the same
    // open_fragments/deliver path the first open takes, as loot_piles.inl's
    // own reopen is. Sent as a plain reliable bunch it reached a client
    // whose channel was closed: "Reliable bunch before channel was fully
    // open" for it and every later bunch, bGathered included (live
    // 2026-09-25).
    void deliver_reopen(ClientState& cs, const std::string& client_key, uint32_t channel,
                        const aoc::protocol::emit::BunchWriter& payload, ClientState::GatherableView& view,
                        const GatherableNode& node, const char* what);

    void send_wakeup_reopen(ClientState& cs, const std::string& client_key, uint32_t channel,
                            const GatherableNode& node, const std::string& character_id,
                            ClientState::GatherableView& view);

    // A second field-78 while this connection's own view is not dormant
    // (try_interact above): no close, no reopen -- just the IC's h3/h9 as a
    // plain reliable update on the channel it is already open on (item 1,
    // docs/gathering-wire.md "78 -> try_interact").
    void send_wake_update(ClientState& cs, const std::string& client_key, uint32_t channel,
                          const GatherableNode& node, const std::string& character_id);

    void send_idle_reopen(ClientState& cs, const std::string& client_key, uint32_t channel,
                          const GatherableNode& node, ClientState::GatherableView& view);

    // Lets `view` go: reopened first if it is dormant (a dormant channel is
    // never closed directly, "Destroying a dormant actor",
    // docs/gathering-wire.md), then closed and its channel released back to
    // the shared population pool (`IGatherableActorSink::close_and_release`).
    // Shared by `tick`'s own relevancy-close pass and `despawn`: both let a
    // view go the same way, just for a different reason (out of range vs.
    // the node itself gone).
    void close_view(ClientState& cs, const std::string& client_key, uint64_t actor_id, const GatherableNode& node,
                    ClientState::GatherableView& view);

    // A node is busy -- left alone by `despawn` (deferred to
    // `despawn_pending` instead) -- while it has a harvester or any
    // connection's view of it is mid-delivery: the same two guards `tick`'s
    // own Pass 0 relevancy-close already applies per view (item 1). A
    // harvester's own view is always `harvesting` too (`try_interact` sets
    // both together), so checking `node.harvester` alone would already
    // cover it, but this reads the literal per-view guard as well rather
    // than leaning on that invariant.
    bool node_busy(uint64_t actor_id, const GatherableNode& node, const ::ClientTable& clients) const;

    // The actual despawn `despawn` performs directly once the node is free,
    // or that `finish`/`release_abandoned_harvests` perform once a deferred
    // (`despawn_pending`) node's own reason for being busy ends (item 1):
    // closes every connection's view of `actor_id` (a dormant one reopened
    // first, exactly as `close_view` already does for a single one) and
    // removes the node.
    void complete_despawn(uint64_t actor_id, ::ClientTable& clients);

    // The un-gather send a respawned node's own viewer needs: reopen first
    // if dormant, then the respawn delta (GatherableActorCodec::
    // respawn_update, UNVERIFIED -- see respawn_due below) -- shared between
    // respawn_due's own immediate send (a viewer already in range the
    // moment the node respawns) and the tick's own catch-up pass (a viewer
    // who was out of range at that moment and has since come back, item 4,
    // docs/gathering-wire.md "Actor-Pfad (GatherableActor), stage 1").
    bool send_respawn_update(ClientState& cs, const std::string& client_key, uint32_t channel,
                             const GatherableNode& node, ClientState::GatherableView& view);

    // UNVERIFIED (docs/gathering-wire.md "Actor-Pfad (GatherableActor),
    // stage 1"): no capture shows a node actually respawning. Clears
    // `gathered` and, for a connection that was shown it gathered and is
    // still in range, sends the un-gather delta via `send_respawn_update`
    // above. One that is out of range keeps its view (and `shown_gathered`)
    // rather than forgetting it: a later fresh open never writes h27 at all
    // (every evidenced open's own actor block omits it, GatherableActorCodec
    // ::actor_block), so forgetting the view here used to leave the client
    // reading the last h27=1 it ever saw off a channel index this component
    // never actually releases (the file's own header) -- tick()'s own
    // catch-up pass sends the same reopen + respawn_update once this
    // connection is back in range instead (item 4). A connection that never
    // saw the node gathered at all needs nothing here: it either has no view
    // yet (the fresh-open pass handles it, now with an explicit h27=0 of its
    // own, opt-in and harmless) or already has a live, non-gathered one.
    void respawn_due(::ClientTable& clients);

    // Releases an abandoned harvest's lock: the harvester's connection is
    // gone, or its own session no longer names this node (replaced by a
    // second interaction elsewhere, or already cleared by finish() -- this
    // only ever finds something to release when finish() never ran). Live-
    // derived every tick rather than tied to a disconnect hook, the same
    // shape hunting's own lock already has: hunting never stores a lock
    // field at all, `handle_hunting_interaction` re-scans every connection's
    // current `cs.gathering` on each 78 instead (game_server_gathering.inl
    // ~865-871), so a harvester lock there never outlives whatever ended the
    // session either. Item 2, docs/open-defects.md "Gathering: the actor-
    // path stage 1 leaves a few things unfinished".
    void release_abandoned_harvests(::ClientTable& clients);

    const aoc::world::GatheringCatalog& gathering_catalog_;
    const aoc::world::GatherableActorPidCatalog& pid_catalog_;
    double visibility_radius_cm_ = 0;
    // How near the pawn must be to interact with a node (try_interact): the visibility radius until the server tightens it
    // (set_interact_reach_cm, AOC_ANTICHEAT_TUNING reach.interact_cm).
    double interact_reach_cm_ = 0;
    IGatherableActorSink& sink_;
    std::optional<double> respawn_override_seconds_;  // AOC_GATHERABLE_RESPAWN_SECONDS, injected (item 5)

    std::map<uint64_t, GatherableNode> nodes_;  // keyed by actor.ObjectId
    // nodes_ by square of the visibility radius (`cell_of`), each with where it stands, so `tick` asks the squares round a
    // player instead of every node in the world (that scan was 2.5 % of the live combat thread, perf 2026-11-02, ~45
    // players) and measures a node there without looking it up in nodes_. Kept beside nodes_ where a node is added or
    // erased; a node never moves.
    struct CellEntry {
        uint64_t id = 0;
        double x_cm = 0, y_cm = 0;
    };
    std::unordered_map<uint64_t, std::vector<CellEntry>> cells_;
    uint64_t cell_of(double x_cm, double y_cm) const;
    // A node near a player: its id and its horizontal distance squared (cm^2).
    using Nearby = std::pair<uint64_t, double>;
    // Every node within the close radius (MonsterPopulation::kCloseRadiusScale x the visibility radius) of `p`,
    // ascending by id, as nodes_ and a connection's views iterate, into `out`: one grid question answers both the
    // relevancy close (Pass 0, a view not among them) and the opens (Pass 2, those within the visibility radius).
    void nodes_near(const aoc::net::CharacterPosition& p, std::vector<Nearby>& out) const;
    // One connection's part of `tick` (its Passes 0, 1, 1b and 2); `nearby` is the worker's own `nodes_near` scratch.
    void serve(ClientState& cs, const std::string& client_key, std::chrono::steady_clock::time_point now, int opens_per_tick,
               std::vector<Nearby>& nearby);
    aoc::util::TickWorkers* workers_ = nullptr;
    std::vector<std::vector<Nearby>> near_;   // `nodes_near`'s answer per worker, reused
    uint64_t next_index_ = 0;
    std::chrono::steady_clock::time_point next_tick_{};
    std::vector<uint64_t> harvested_spawner_actor_ids_;  // drained by take_harvested
    // The respawn clocks running, earliest first: `respawn_due` pops what has fallen due instead of walking every node
    // each tick -- with the 9 557 stand-ins of a171c97ea that walk and the one below were 1.3 % of the live combat
    // thread (perf, 2026-11-24). An entry is only a hint: the node it names may be gone, respawned already or given a
    // later clock since, and is read again when it comes up.
    using RespawnClock = std::pair<std::chrono::steady_clock::time_point, uint64_t>;
    std::priority_queue<RespawnClock, std::vector<RespawnClock>, std::greater<>> respawn_clocks_;
    // Nodes with a harvester or a deferred despawn, the only ones `release_abandoned_harvests` has anything to do
    // for; it drops a node from here once it has neither.
    std::set<uint64_t> held_;
};

}  // namespace aoc::net
