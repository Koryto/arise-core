#pragma once
// ============================================================================
//  features/freeholds/net/freehold_buildings.h
//
//  What a connection is shown of the freeholds, and how (docs/freeholds.md, "What stands"). Every estate that has a placement
//  (features/freeholds/data/freehold_estate_catalog.h) shows its well, and a house, a storage chest and a bed once somebody owns it
//  and the ground allows a house:
//    * owned, and FreeholdLayout::house_stands holds for its placement (the ground spreads at most 800 cm under the layout and, on
//      a small or large estate, the house's decals lie at least 25 cm under the ground): the Blueprint of its size --
//      BP_MvP_Freehold_01 for S, _02 for M, _03 for L (FreeholdLayout::variant_of) -- the well, and the storage chest and the bed,
//      which stand only where the house does;
//    * not owned, or owned where the rule fails: the well alone. BP_MvP_Freehold_Base, the fence, is never opened: the live
//      round of 2026-10-12 saw flat grey patches on the ground where it stood and a fence half under it (docs/freeholds.md,
//      "What stands" and "Ground decals").
//  An estate without a placement shows nothing, owned or not. Where an actor stands is FreeholdLayout's: the house at the
//  placement's origin and yaw, the well at the layout's offset turned by the yaw and at the placement's well_z, and the chest at
//  the chest offset of the estate's Blueprint turned by the yaw, with the chest's own yaw added to it (FreeholdLayout::chest_offset
//  and part_at), at the placement's z plus the offset's; the bed the same way at the bed offset of the estate's Blueprint
//  (FreeholdLayout::bed_offset: the house's place in the Blueprint composed with the bed's in the house).
//
//  Per connection, in the shape SkeletalMeshActors and PlotActors keep (net/world_state/skeletal_mesh_actors.h,
//  features/plots/net/plot_actors.h); this class owns the rule and builds the bunches, and every channel, send and id goes
//  through IFreeholdBuildingSink, which GameServer implements with a thin relay:
//    * only a connection that is CONNECTED, has finished its world entry and has a position is shown anything;
//    * an estate whose origin lies inside the world objects' radius (GameServer::world_object_radius_cm_,
//      src/net/game_server/world_objects.inl:24-27, :71-75) is opened; beyond 1.25 times it (src/world/monster_population.h:23)
//      it is closed, so that a player at the edge does not open and close it every tick. The test is the 3D one the population
//      and the Embersprings share (src/world/within_radius.h), from the placement's origin for both of an estate's actors;
//    * nothing is opened or pushed while the connection's ack window is full (ClientState::world_traffic_ready,
//      src/net/connection/world_traffic_window.h); a close is not held;
//    * a channel comes from the population pool (8192..32767; src/net/npc/population_channels.h), four at most per estate: the
//      house, the well, the chest and the bed. An actor that is still closing on its last channel, or was stranded, is not opened
//      (PopulationChannelPool::may_open), and a pool with none free defers the rest to a later tick;
//    * an open is never closed while its fragments are still going out (src/net/world_state/skeletal_mesh_actors.cpp:51-53:
//      a close on a channel the client has no actor on answers with a lost connection);
//    * `opens_per_tick` bounds the actors a connection is opened in one tick.
//
//  When an estate changes hands its house, its chest and its bed are opened (bought) or closed (given up); each close waits until
//  its open is whole, and nothing opens in their place. The well stays. A house, a chest or a bed bought back before the client has
//  acknowledged its close waits for its channel and returns under its own id. An estate where the house rule fails has no house,
//  no chest and no bed to open or close. In an estate's turn the house opens first, the well second, the chest third and the bed
//  last; the chest and the bed close whenever the house is not wanted, which is when the estate is given up, when the rule fails for
//  it, and when it lies beyond the band. The chest and the bed need what the well needs -- the quest objects' inputs and the
//  connection's character guid -- and open with the family's class checksum: the chest with the well's pid
//  (FreeholdOpenCodec::chest_open), the bed with a pid of its own, a constant of the codec (FreeholdOpenCodec::bed_open).
//
//  The ids. Every actor has a NetGUID block of its own, from the sink by the key "freehold:<estate id in hex>:<well|house|chest|bed>"
//  (allocate_block is idempotent per key), so that every connection is shown the same GUIDs and a GUID never names two classes:
//  the well, the house, the chest and the bed of an estate are four actors, and the house is always the Blueprint of the estate's
//  size. The actor is NpcEmitter::mint(block, 0, false).actor -- the block's base, server id 60 and randomizer_for(base) -- and the
//  InteractableComponent of the well, of the chest and of the bed is the actor + 2 (QuestObjectEmitter::kInteractableOffset,
//  src/net/emitters/quest_object_emitter.h:130), the id the pawn's field 78 named when F was pressed on the well (docs/freeholds.md,
//  "Building probe 2026-10-10") and on the chest and the bed ("Probe 2026-10-14: the chest, the bed and the rootball"). The ids
//  are kept for the life of the instance, minted when an estate is first shown to someone.
//
//  Threads: every call is made with the server's client_mu_ held, as every world tick is.
// ============================================================================
#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_layout.h"
#include "features/freeholds/net/freehold_views.h"
#include "features/freeholds/wire/freehold_open_codec.h"
#include "net/connection/client_state.h"
#include "net/npc/population_delivery.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace aoc::freeholds {

using FreeholdBuilding = aoc::protocol::emit::FreeholdBuilding;

/// What the well's open takes from the quest objects (FreeholdOpenCodec::well_open): the class default IC's one input, and the
/// family's class checksum. The chest's open takes the same two (FreeholdOpenCodec::chest_open); the bed's takes the checksum
/// alone (FreeholdOpenCodec::bed_open), its input being the Blueprint's own.
struct FreeholdWellInputs {
    uint64_t pid = 0;             // QuestObjectCatalog::default_pid
    uint32_t class_checksum = 0;  // QuestObjectCatalog::class_checksum
};

class IFreeholdBuildingSink {
public:
    virtual ~IFreeholdBuildingSink() = default;

    /// design/freehold-estates.json's catalog, the one FreeholdService reads (IFreeholdSink::estates); empty without the file.
    virtual const FreeholdEstateCatalog& estates() = 0;

    /// Whether anyone owns the estate (a record id) now. Asked for the estates a connection has a building open on or is near
    /// enough to be shown, each tick; an owner that appears or goes is seen on the next one.
    virtual bool owned(int64_t estate) = 0;

    /// The two values of the well's open that come from the quest objects, which the chest's open takes too and the bed's the
    /// checksum of; nullopt when there are none to give (no quest-objects.json), and then no well, chest or bed is opened.
    virtual std::optional<FreeholdWellInputs> well_inputs() = 0;

    /// The four words of the connection's character guid, which the well's, the chest's and the bed's visibility maps are written
    /// for (CharacterGuidCodec::parse of the character's id); nullopt for a connection with no character or an id that is not a
    /// guid, and then that connection is shown no well, no chest and no bed.
    virtual std::optional<std::array<uint32_t, 4>> viewer(const std::string& client_key) = 0;

    /// The channel this connection uses for `actor`, taking one from the population pool if it has none yet
    /// (GameServer::acquire_channel).
    virtual uint32_t acquire_channel(ClientState& cs, uint64_t actor) = 0;

    /// The first ChSequence for an open on `channel`, continuing this connection's own reliable count there
    /// (GameServer::next_open_sequence). Asked once per open.
    virtual uint32_t open_sequence(ClientState& cs, uint32_t channel) = 0;

    /// Pushes what `delivery` still has (GameServer::deliver_population_view).
    virtual bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel,
                         aoc::net::PopulationDelivery& delivery) = 0;

    /// Closes `channel` and gives it back to the pool, or abandons it when the close cannot go out
    /// (GameServer::close_or_abandon_population_channel). True once the close went out.
    virtual bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t actor) = 0;

    /// Hands back every released channel whose close the client acknowledged (GameServer::reclaim_channels). Called for a
    /// connection before anything is opened for it, as every population user does.
    virtual void reclaim_channels(ClientState& cs) = 0;

    /// A NetGUID block for `key` (GameServer::allocate_player_block), the same one for the same key.
    virtual aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) = 0;
};

class FreeholdBuildings {
public:
    explicit FreeholdBuildings(IFreeholdBuildingSink& sink) : sink_(sink) {}

    /// The parts of an estate that are opened: its house, its well, its storage chest and its bed. Public because what a pawn's
    /// 78 names is told by it -- `furniture_named` says a Chest from a Bed, and handle_interact sends each to its own call.
    enum class Kind { Well, House, Chest, Bed };

    /// On the world objects' cadence (`tick_ms`): for each connection that is connected, has finished its world entry and has a
    /// position, closes what stands wrong or too far, pushes an open still going out, then opens up to `opens_per_tick`
    /// actors. `radius_cm` is the open radius (GameServer's world_object_radius_cm_); the close radius is 1.25 times it.
    void tick(::ClientTable& clients, double radius_cm, int tick_ms, int opens_per_tick);

    /// A well a pawn's field 78 can name.
    struct NamedWell {
        int64_t estate = 0;                                   // FreeholdEstate::id
        aoc::protocol::emit::FIntrepidNetworkGUID actor;      // the well's actor, not its InteractableComponent
    };
    /// The well whose InteractableComponent is `interactable` -- what a 78 names when F is pressed on it: the actor + 2, with
    /// the actor's server id and randomizer. Nothing for the well's actor GUID itself, for any other GUID, or for a well no
    /// connection has been shown yet (its GUID is minted when its estate is first opened to someone).
    std::optional<NamedWell> well_named(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable) const;

    /// The estate whose well is the actor with ObjectId `actor`; 0 for any other actor.
    int64_t estate_of_well(uint64_t actor) const;

    /// Where a well stands, and whether this connection has it. Centimetres, in the world: x and y are the well's own (the
    /// layout's offset turned by the yaw), well_z the placement's.
    struct WellAnchor {
        double x = 0, y = 0, well_z = 0;
        bool open = false;  // this connection's open of the well is whole, so the client has the actor
    };
    /// The anchor of well `actor` (its ObjectId) for `cs`; nothing for an actor that is no well -- a chest included.
    std::optional<WellAnchor> well_anchor(const ClientState& cs, uint64_t actor) const;

    /// A piece of furniture a pawn's field 78 can name: an estate's storage chest or its bed.
    struct NamedFurniture {
        int64_t estate = 0;                                   // FreeholdEstate::id
        aoc::protocol::emit::FIntrepidNetworkGUID actor;      // the furniture's actor, not its InteractableComponent
        Kind kind = Kind::Chest;                              // Chest or Bed: what handle_interact sends it to the service by
    };
    /// The furniture whose InteractableComponent is `interactable` -- what a 78 names when F is pressed on it: the actor + 2, with
    /// the actor's server id and randomizer. Nothing for a furniture actor's own GUID, for any other GUID, for a well, or for a
    /// chest or a bed no connection has been shown yet (its GUID is minted when its estate is first opened to someone). A chest's
    /// component is a Chest and a bed's a Bed, never the other; a well's component names no furniture, and a piece of furniture's
    /// names no well (well_named).
    std::optional<NamedFurniture> furniture_named(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable) const;

    /// Where a piece of furniture stands, and whether this connection has it. Centimetres, in the world.
    struct FurnitureAnchor {
        double x = 0, y = 0, z = 0;  // its place as it is opened: the layout's offset turned by the yaw, at the placement's z plus the offset's
        bool open = false;           // this connection's open of it is whole, so the client has the actor
        Kind kind = Kind::Chest;     // Chest or Bed
    };
    /// The anchor of furniture `actor` (its ObjectId) for `cs`, a chest's or a bed's, told by `kind`; nothing for an actor that is
    /// no furniture -- a well included.
    std::optional<FurnitureAnchor> furniture_anchor(const ClientState& cs, uint64_t actor) const;

private:
    // Opened: an actor went out. Waiting: this one cannot open now (its last channel is closing, it was stranded, or there is
    // nothing to build it from); go on to the next. PoolSpent: no channel is free, so nothing else can open this tick.
    enum class Outcome { Opened, Waiting, PoolSpent };

    struct Guids {
        std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> well, house, chest, bed;
    };
    /// A well, a chest or a bed a pawn's 78 can name, by the actor's ObjectId: the estate it belongs to and where it stands.
    struct Site {
        Kind kind = Kind::Well;
        int64_t estate = 0;
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        FreeholdTransform at;
    };

    /// What should stand against `estate`'s well: the house of its size if the estate is owned and FreeholdLayout::house_stands
    /// holds for its placement; otherwise nothing, and the well stands alone. An owned estate whose name has no size letter (the
    /// catalog has none) has no house to pick, and an estate with no placement has nothing at all. The chest and the bed stand
    /// exactly where this gives a house.
    std::optional<FreeholdBuilding> building_for(const FreeholdEstate& estate);

    /// Where `estate`'s well, chest or bed is opened: nothing for an estate with no placement and, for the chest and the bed, for
    /// one whose name gives no Blueprint (FreeholdLayout::variant_of). Not for the house, which is opened at the placement's origin.
    static std::optional<FreeholdTransform> place_of(const FreeholdEstate& estate, Kind kind);

    /// The GUID of one of an estate's actors, minted (and, for the well, the chest and the bed, recorded) on first use. Nothing
    /// when the sink gave no valid block, or for a well, a chest or a bed that has no place (place_of).
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> guid_of(const FreeholdEstate& estate, Kind kind);

    /// The recorded well, chest or bed with this actor ObjectId, if it is of `kind`; nullptr for any other actor.
    const Site* site_of(uint64_t actor, Kind kind) const;
    /// The recorded site of `kind` whose InteractableComponent is `interactable` (the actor + 2, with the actor's server id and
    /// randomizer); nullptr for anything else.
    const Site* site_named(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable, Kind kind) const;

    void close_parts(ClientState& cs, const std::string& client_key, const FreeholdEstateCatalog& catalog,
                     const std::array<double, 3>& position, double close_radius_cm);
    // Closes `part` if its open is whole; false while it is still going out. `what` is for the log.
    bool close_part(ClientState& cs, const std::string& client_key, std::optional<FreeholdViews::Part>& part,
                    const std::string& what);
    void push_parts(ClientState& cs, const std::string& client_key);
    void open_parts(ClientState& cs, const std::string& client_key, const FreeholdEstateCatalog& catalog,
                    const std::array<double, 3>& position, double radius_cm, int opens_per_tick);
    Outcome open_building(ClientState& cs, const std::string& client_key, const FreeholdEstate& estate,
                          FreeholdBuilding building);
    // The well's open, the chest's or the bed's (`kind`): the same inputs, the same checks, FreeholdOpenCodec's open for each.
    Outcome open_interactable(ClientState& cs, const std::string& client_key, const FreeholdEstate& estate, Kind kind);

    IFreeholdBuildingSink& sink_;
    std::map<int64_t, Guids> guids_;          // by FreeholdEstate::id
    std::map<uint64_t, Site> sites_;          // by the actor's ObjectId; filled where "...:well", "...:chest" or "...:bed" is allocated
    bool well_inputs_warned_ = false;         // the missing quest objects are said once, not every tick
    std::chrono::steady_clock::time_point next_tick_{};
};

}  // namespace aoc::freeholds
