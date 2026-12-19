#pragma once
// ============================================================================
//  features/caravans/net/caravan_master.h
//
//  The Caravan Master's window, what is bought at it and what is launched from it (docs/caravans.md, M7.4 slices 1 to 3 "as built"; the research is docs/caravans-master.md
//  section A.2 to A.4, B, C, D and slices 1 to 3 of E): what is sent when "I'd like to manage my caravans." is picked at the NPC, what the window's own asks are answered with,
//  what a purchase makes and what a launch does. Placing the deploy item and the wagon 118 s later are slice 4, and add to this component.
//
//  THE WINDOW (`open_window`), in retail's order (L__Purchase_Caravan pkt132): the dialogue's FTE_Caravan_Management is answered with 283 ClientShowStabledVehicleWindow
//  (the NPC's node, type Caravan), and the dialogue's close, which the caller sends after it. The client's window is UCaravanMenu, which is also the Harbor Master's
//  (docs/caravans-master.md B.4): the moment it opens it asks for the warehouse's messages -- the Storage button's: 1012, 158, 814 and then 177 -- together with its own
//  510 and the pawn's 157 (L134). The warehouse's are the Storage Clerk's service's, which answers a 1012 only for a node a window was OFFERED for (WarehouseService::offer,
//  the part of its own `open_window` that does not send the 206): so the window is offered BEFORE the 283 goes out. A node with no warehouse definition has none to offer;
//  the window still opens, without Storage.
//
//  THE LIST. The 510 (ServerFetchStabledVehiclesAtNode: a node and a type) is answered with a 235 ClientReceiveStabledVehiclesFromFetch: the character's caravans stabled at that
//  node (`vehicle_list`: StabledVehicleCodec::vehicle_list written from the stored values, with `bHasActive` true when one of its caravans is Active), or -- none -- retail's own
//  empty answer, TWO bits: the array parameter at its default (not written) and bHasActive false (`no_vehicles`; the lifted writer spells an empty array [1][u16 0], eighteen
//  bits, which is the same value and not the captured bits). The vehicles are the character's as read at login (ICaravanMasterSink::vehicles): no window reads the database.
//
//  THE PURCHASE (`purchase`), the client's 752 ServerPurchaseStabledVehicle(template, type) -- CAPTURED, 68 bits, in both sessions (the lifted header still calls it INFERRED).
//  It names no node: the node is the connection's open window's. Each of these is refused BEFORE anything is written: a Caravan window is open for it on this connection (none:
//  ignored, with a line in the log), the connection plays a character, the template is Caravan_Basic and nothing else (the only vehicle any capture sells), the character's caravans
//  were read at login and so was its wallet, the limit (ICaravanMasterSink::vehicles_per_node, 16 by default: retail's is not known, `NoAvailableVehicleSlots` is the enum's value for
//  it) and the copper in memory against the price. Then the vehicle is made -- its own guid and its six base parts, by the one function that makes a GM's wagon's (VehicleMint) --
//  and stored: the vehicle's row, its parts and the 1000 copper in ONE transaction (ICaravanMasterSink::purchase). A purse the database finds short (AR001), a part instance held
//  elsewhere (23505) or any other failure stores nothing and changes nothing in memory; the player is told by a callout.
//  Only after the commit does the client hear of it, in retail's order (L256, A251): the 266 ClientShowCurrencyCallout (the Money tier, -1000: COPPER, not the warehouse's Gold
//  conversion: docs/caravans-master.md D.2), the wallet's block (the STORED balance, which the character adopted with the commit: the component computes no balance), and the
//  creation of the vehicle's crate container on the pawn. The list changes on the client's next 510 (about 390 ms later in L), as retail's did.
//
//  THE CONTAINER AND THE CACHE. Each stored vehicle has a container, a UWarehouseResourceStorageComponent created on the connection's pawn with the vehicle's crate store in it
//  (EItemLocation::Caravan, Crates: CaravanCargoCodec::container_creation). Its NetGUID is of a block of its own, `allocate_player_block("stable:" + key)` -- not the warehouse's
//  shared pool of 64 (docs/caravans-master.md F.6) -- one even id per container, 128 to a connection; the container is made once per connection and vehicle, at the purchase or,
//  for a vehicle bought in an earlier session, when the client's 157 asks (INFERRED: no capture has a first 157 with a vehicle in the stable). The pawn's 157 (the node) is answered
//  with OwnerInfo's h72 NodeStabledVehicleStorageCache -- the node and each caravan's container (OwnerInfoCodec::stabled_cache_properties) -- and the client's 177 for a container
//  with the pawn's 108, its contents: the vehicle's crate store as the character's list holds it -- a Basic caravan's 3 x 1 grid and the crate in each slot that has one (M7.4 slice 5 part 2: the rows of
//  item.stabled_vehicle_crates). The 808 for such a container is not this component's: it is Pack Crates' (CratePacking, crate_packing.h), which the server's storage-event handler asks before the warehouse's
//  (A.7: no capture of a Pack Crates move; `container_named` is what it asks this component).
//
//  THE LAUNCH (`launch`), the client's 700 ServerLaunchStabledVehicle(FGuid, type) -- CAPTURED, 132 / 158 bits, in both sessions (L116, A190) -- which the client sends in one packet
//  with the window's two closes, the warehouse's 440 and the Caravan window's 438. It names the vehicle and no node: the node is the open window's. Each of these is refused BEFORE
//  anything is written: a Caravan window is open for it, the connection plays a character, the character's caravans and its wallet were read at login, the vehicle is one of its
//  caravans (GeneralError otherwise), stabled at the window's node (LaunchingAtWrongNode) and in state Stabled (AlreadyActiveVehicleLaunch: a vehicle that is launched already waits
//  in state WaitingDeploy, and nothing reverts it), the copper in memory pays the fee (InsufficientCurrencyLaunch) and the backpack has a free slot for the deploy item
//  (NoInventoryRoom). Then the fee, the Caravan_Spawn_Item and the vehicle's state are stored in ONE transaction (ICaravanMasterSink::launch: CharacterPersistence::launch_vehicle),
//  and only after the commit does the client hear of it, in retail's order (L122-123, A198-199): the 266 (the Money tier, -1000 copper), the 236 Add of the item with its "Acquired"
//  toast, the 287 (the deploy ring around the node), the pawn's OwnerInfo -- h69 and h70 emptied (the Storage button's window closing), h72 rebuilt without the launched vehicle and
//  the wallet's field in the SAME block -- the DESTROY of the vehicle's container under the whole NetGUID it was created with, and the controller's CaravanLaunchNode := the
//  vehicle's node. (Retail sends all of these in one packet and the tab components' bReadOnly 1 among them; here they are several bunches in that order, and the tab flags are the
//  warehouse's own answer to the 440 that arrives after the 700 -- a guess that the order is what matters, not the packet.) The container's NetGUID goes back to the connection's
//  block when its DESTROY went out. The window stays open until the client's 438, as it does after a purchase. WaitingDeploy is kept across a relog and a restart (the login's read of
//  the vehicles) and nothing in this component ever changes it back: a launched caravan stays in the world (docs/caravans-master.md C.8, the user's rule). Not here: the FTUE blocks and
//  the caravan event's (rows 10 and 11 of A.4), the item's use and the placement (slice 4).
//
//  THE RESET (`reset`, slice 5 part 1: the dialogue's "I would like to delete any active or deploying vehicles" -> "Yes", AR_ResetCaravans 0x5429e7800f110000): the character's caravans that
//  are Active or WaitingDeploy are DELETED for good in ONE transaction (the sink's `reset_vehicles`: rows, parts, crates and the deploy items out of the backpack), and only after the commit does the
//  world follow -- the wagon taken down and its owner's client told, in retail's order (L__Delete_Caravans pkt260, A__DELETE pkt376), the 370, OwnerInfo with handles 75-80 zeroed and the container's
//  destroy; a construction pile dropped; the deploy items' 236; the controller's CaravanLaunchNode brought to the node of another waiting vehicle, else 0. Stabled vehicles and other characters' are
//  never touched. That the reset DELETES rather than returns to the stable is a guess in the user's direction (the dialogue's own words, and nothing returns to Stabled: docs/caravans-master.md H.3).
//
//  REFUSALS HAVE NO KNOWN WIRE FORM. EStabledVehicleErrorType (client type layout) is carried by no function or property of the SDK (docs/caravans-master.md
//  D.3), and no capture holds a refused purchase or launch. A refusal is a callout line -- the way the boats lane tells its own (origin/fishing-and-harbours: src/world/boats/stabled_vehicles.h)
//  -- with the enum's name in the log: a guess, and the first live refusal shows what the window does with it (probe (a) of docs/caravans-master.md E slice 2).
//
//  ONLY THE CARAVAN TYPE IS THIS COMPONENT'S. A 510, a 752 or a 700 of type Boat is the boats lane's (docs/caravans-master.md F.1: one router, by EAoCStabledVehicleType, written so that
//  that lane's own handler can sit beside this one): the method says it is not this component's, and the dispatch leaves it to the next handler. A 510, a 752 or a 157 for a
//  node no window of this component was opened for is ignored, with a line in the log; a 157, which names no type, is this component's only while its window is open.
//
//  STATE. A connection's open window is the node it was opened for, and its containers are the ones created on its pawn, kept here by client key and forgotten with the connection
//  (`forget`, which gives the connection's NetGUID block back), as WarehouseService keeps its sessions. A second window replaces the first; the 438 closes the window and leaves the
//  containers, which are the pawn's -- those of the vehicles still in the stable: a launched vehicle's is destroyed. Like every component of this kind, the rule is here and every send
//  and every read of the server is ICaravanMasterSink's, which GameServer implements with a thin relay (CaravanMasterRelay, game_server.h; the dialogue's hook and the dispatch
//  entries are caravan_master.inl's). Every call holds the server's client lock; the component has none of its own.
// ============================================================================
#include "features/caravans/data/stabled_vehicle.h"
#include "items/inventory.h"
#include "protocol/emit/boats/stabled_vehicle_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/owner_info_codec.h"
#include "protocol/emit/stabled_vehicle_window_codec.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class ICaravanMasterSink {
public:
    virtual ~ICaravanMasterSink() = default;

    /// One reliable RPC on the controller's channel of the connection `client_key` (GameServer::send_controller_rpc): the window's 283, the list's 235 and the purchase's 266.
    /// False when it could not be sent (the connection is gone, or its channel takes nothing yet).
    virtual bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;

    /// The window of `node` is offered to the connection's warehouse session (WarehouseService::offer), so that the 1012 the Caravan window sends for its Storage button is
    /// answered. False when the node has no warehouse definition, or the server has no warehouse service: the window then opens without Storage.
    virtual bool offer_storage(const std::string& client_key, uint64_t node) = 0;

    // ---- slice 2: the purchase ----

    /// The character a connection plays, as a purchase needs it: its id (whose the vehicle is), the four words of its FGuid (the container's PlayerGuid) and its name (the log).
    struct Owner {
        std::string id;
        std::array<uint32_t, 4> guid{};
        std::string name;
    };
    /// Nothing when the connection plays none, or its character's id is no FGuid.
    virtual std::optional<Owner> player(const std::string& client_key) = 0;

    /// The character's stabled vehicles, both types, as read at login and kept since (CharacterPersistence::vehicles): no window reads the database. Nothing when this session's
    /// read has not been made or failed -- a list shown empty because it was not read is not empty.
    virtual std::optional<std::vector<StabledVehicle>> vehicles(const std::string& client_key) = 0;
    /// The copper the character holds, as read at login and changed since; nothing when its wallet was not read this session.
    virtual std::optional<uint64_t> copper(const std::string& client_key) = 0;
    /// How many caravans one character may have stabled at one node (a config value, AOC_STABLED_CARAVANS_PER_NODE, 16 by default).
    virtual uint32_t vehicles_per_node() = 0;

    /// A fresh 32-hex item instance id (GameServer::random_item_instance_id): the vehicle's own guid and each part's, and the ticks now (GameServer::fdatetime_now_ticks): the
    /// second the parts were made.
    virtual std::string random_instance_id() = 0;
    virtual uint64_t now_ticks() = 0;

    /// How a purchase ended. Anything but Done stored neither the vehicle nor the coin, and changed nothing in memory.
    enum class Bought { Done, NoFunds, Failed };
    /// `vehicle` is bought for `price` copper: its row, its parts and the debit in ONE transaction (CharacterPersistence::purchase_vehicle); after the commit, and only then, the
    /// character's wallet adopts the stored balance and its list takes the vehicle. NoFunds: the stored purse cannot pay (AR001). Failed: the database refused it (a part instance
    /// held in another place is 23505), or the character's vehicles or wallet were not read this session.
    virtual Bought purchase(const std::string& client_key, const StabledVehicle& vehicle, uint64_t price) = 0;
    /// The wallet's block to the client (GameServer::replicate_wallet): whatever the character's copper now is that the client does not hold yet. False when it could not be sent.
    virtual bool send_wallet(const std::string& client_key) = 0;
    /// A line of text in the middle of the screen (GameServer::send_trade_callout, ECalloutType::Action): how a refusal is told. False when it could not be sent.
    virtual bool callout(const std::string& client_key, const std::string& text) = 0;

    // ---- slice 2: the containers ----

    /// A NetGUID block for `key` (GameServer::allocate_player_block, which gives the same block for the same key): 256 ids, even ones for dynamic objects. Not valid: none could be
    /// minted. And given back when the connection goes (NetGuidAllocator::release_player_block).
    virtual aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) = 0;
    virtual void release_block(const std::string& key) = 0;
    /// `container` is created on the connection's pawn, owned by `owner` (the words of its character's FGuid): CaravanCargoCodec::container_creation, preceded -- when this connection
    /// has had neither the Storage Clerk's classes nor a wagon's window -- by the export of its class, UWarehouseResourceStorageComponent. False when it could not be sent.
    virtual bool create_container(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& container, const std::array<uint32_t, 4>& owner) = 0;
    /// A property stream for the pawn's OwnerInfo (OwnerInfoCodec::subobject_block, on the pawn's channel). False when it could not be sent.
    virtual bool owner_info_block(const std::string& client_key, const aoc::protocol::emit::BunchWriter& properties) = 0;
    /// One reliable RPC on the character's own pawn (GameServer::send_pawn_rpc): ClientReceiveStoragePayload, the 108.
    virtual bool pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;

    // ---- slice 3: the launch ----

    /// Whether the character's backpack has a free slot for the deploy item, by the inventory the server holds (its cache: no statement). False when it has none and when the
    /// inventory cannot be read -- a launch is refused either way, before anything is written.
    virtual bool backpack_has_room(const std::string& client_key) = 0;

    /// What a launch grants: Caravan_Spawn_Item (CaravanMaster::kDeployItem), one, at quality 1, under the instance id the component minted -- the vehicle's `deploy_item_id`.
    struct DeployItem {
        uint64_t record = 0;
        uint32_t quantity = 1;
        uint32_t quality = 1;
        std::string id;
    };
    /// How a launch ended. Anything but Done stored nothing and changed nothing in memory (`before` and `after` are then empty and unread).
    struct Launched {
        enum class Outcome { Done, NoFunds, Failed };
        Outcome outcome = Outcome::Failed;
        aoc::items::InventorySnapshot before, after;   // Done: the character's backpack as it was and as it is, which the 236 describes
    };
    /// The fee, `item` into the backpack and `vehicle_guid`'s row from Stabled to WaitingDeploy with the item's id, in ONE transaction (CharacterPersistence::launch_vehicle); after the
    /// commit, and only then, the character's wallet adopts the stored balance, its list holds the vehicle WaitingDeploy and its carried items hold the item. NoFunds: the stored purse
    /// cannot pay (AR001). Failed: the database refused it (a stale inventory, AR002, among the reasons), the vehicle is not the character's Stabled one, or the character's vehicles or
    /// wallet were not read this session.
    virtual Launched launch(const std::string& client_key, const std::string& vehicle_guid, uint64_t price, const DeployItem& item) = 0;
    /// The 236 that tells the client the backpack changed from `before` to `after`, with the "Acquired" toast (GameServer::send_trade_storage_events): the Add of the deploy item. False
    /// when it could not be described or sent -- the containers then go out again on the next heartbeat.
    virtual bool item_added(const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) = 0;
    /// A property stream for the pawn's OwnerInfo with the wallet's field after it in the SAME block, when the client does not hold the character's copper yet (it never does after a
    /// debit): retail's launch is one block of 487 bits (docs/caravans-master.md A.4 row 6; GameServer::replicate_wallet). The properties go out whether the wallet is due or not.
    virtual bool owner_info_block_with_wallet(const std::string& client_key, const aoc::protocol::emit::BunchWriter& properties) = 0;
    /// `container` is destroyed on the connection's pawn, under the whole NetGUID it was created with (ResourceStorageReplicationCodec::destroy_block). False when it could not be sent.
    virtual bool destroy_container(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& container) = 0;
    /// The controller's CaravanLaunchNode := `node`, sent reliably on the controller's own channel (retail's is unreliable, like the wallet's; StabledVehicleCodec::launch_node_block), and written down as the node the connection's
    /// controller holds (`CaravanViews::launch_node`) once it went out: CaravanDeploy::use sends its own node only when that cache is not the node a caravan was launched at, so a send the cache does not know of makes a caravan
    /// placed after a cancelled preview refuse "Too far from deploy radius!". Both senders here ask for it: the launch, and the reset that brings the node to what the vehicles left say. False when it could not be sent; the cache is
    /// then as it was.
    virtual bool launch_node(const std::string& client_key, uint64_t node) = 0;

    // ---- slice 5, part 1: the reset ----

    /// What a reset's transaction did.
    struct Reset {
        bool done = false;                                  // the transaction committed; false: nothing changed
        std::vector<StabledVehicle> deleted;                // the vehicles it deleted, as the character's list held them (guid, state, deploy item, place); the list has let go of them
        bool item_removed = false;                          // a deploy item left the backpack with them
        aoc::items::InventorySnapshot before, after;        // item_removed: the backpack as it was and as it is, which the 236 describes
    };
    /// The character's vehicles `guids` -- caravans in state Active or WaitingDeploy, which this component chose -- are DELETED for good, in ONE transaction: their rows (the parts and the crates
    /// in their stores go with them: the foreign keys cascade) and the deploy item of each that waits for it, taken out of the backpack (CharacterPersistence::reset_vehicles). After the commit,
    /// and only then, the character's list lets go of them. Not done, nothing changed, when the vehicles were not read this session, the character is not in the world or the database refuses.
    virtual Reset reset_vehicles(const std::string& client_key, const std::vector<std::string>& guids) = 0;
    /// The wagon of the deleted vehicle `vehicle_guid` of the character whose FGuid is `owner` is taken down (CaravanService::take_down: found by the vehicle and the character, whichever
    /// connection spawned it; the rider put on foot, the views closed, the block released, and the owner's client told the 370, OwnerInfo zeroed and the container's destroy). True when one stood.
    virtual bool take_down_wagon(const std::string& vehicle_guid, const std::array<uint32_t, 4>& owner) = 0;
    /// What stands for the deleted vehicle in the deploy component -- its construction pile, a placement preview a connection holds -- is dropped (CaravanDeploy::drop). True when something was.
    virtual bool drop_deployable(const std::string& vehicle_guid) = 0;
    /// The 236 Remove of the deploy items that left the backpack, from `before` to `after`, with no toast (GameServer::send_storage_change; the player's own character is the instigator).
    /// False when it could not be described or sent -- the containers then go out again on the next heartbeat.
    virtual bool item_removed(const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) = 0;

    // ---- component installation (695 -> 217) ----

    struct InstallCandidate {
        aoc::items::ItemInstance item;
        std::vector<uint8_t> equip_slots;
        bool offered_in_trade = false;
        std::string display_name;
    };
    /// Looks up `item_guid` in the character's backpack alongside its catalog equip slots and active trade-offer lock.
    virtual std::optional<InstallCandidate> inspect_install_item(const std::string& client_key, const std::string& item_guid) {
        (void)client_key;
        (void)item_guid;
        return std::nullopt;
    }
    /// Reads the minimum value of `stat_id` on `item_id` at `quality` from the item definitions catalog.
    virtual std::optional<double> part_stat(uint64_t item_id, uint32_t quality, uint64_t stat_id) {
        (void)item_id;
        (void)quality;
        (void)stat_id;
        return std::nullopt;
    }
    struct InstalledPart {
        bool done = false;
        aoc::items::InventorySnapshot before, after;
    };
    /// Removes `item_guid` from the backpack and writes `parts` to `item.stabled_vehicle_parts` in ONE transaction, resizing the in-memory crate store to `(width, height)`.
    virtual InstalledPart install_part(const std::string& client_key, const std::string& vehicle_guid, const std::vector<StabledPart>& parts, uint16_t width, uint16_t height,
                                       const std::string& item_guid) {
        (void)client_key;
        (void)vehicle_guid;
        (void)parts;
        (void)width;
        (void)height;
        (void)item_guid;
        return {};
    }
};

class CaravanMaster {
public:
    /// The dialogue's ActionResponse of "I'd like to manage my caravans." -- FTE_Caravan_Management (design/dialogues.json:2351-2356; the same response ends four
    /// Caravan Master nodes and the "Yes, please." of the crate offer), a CacheDB record that names no function: what the server does with it is this component's.
    static constexpr uint64_t kManagementResponse = 0x5429e6be6e1f0000ULL;
    /// The ActionResponse of "I would like to delete any active or deploying vehicles" -> "Yes": AR_ResetCaravans = ResetPlayerActiveCaravan with StabledVehicleType Caravan (design/dialogues.json:2266-2290,
    /// the Yes of node 0x5429e8cf35714503; docs/caravans-rules.md:348), a CacheDB record that names no function: what the server does with it is `reset`'s.
    static constexpr uint64_t kResetResponse = 0x5429e7800f110000ULL;

    /// What a Caravan_Basic costs: `Base_Caravan` 0x5429e543cbb60000, a BaseItemValue of the Money tier with the value "1000" (CacheDB table 20, docs/caravans-rules.md:88-95;
    /// Caravan_Basic's PurchaseCostId). In COPPER: the wallet goes 7127 -> 6127 between the purchase and the launch of one session (L256, L123) and 7743 -> 6743 in the other (A251,
    /// A199), the launch's 266 is the same -1000, and the purchase's own 266 equals it (docs/caravans-master.md D.2). No capture holds the balance before the purchase.
    static constexpr uint64_t kBasicCaravanPrice = 1000;
    /// What launching a Caravan_Basic costs: `CaravanLaunchFee` 0x5429e75c599a0000, the LaunchFeeId of Caravan_Basic (docs/caravans-rules.md:78-95), a BaseItemValue of the Money tier
    /// with the value "1000". In COPPER, as the price is: the wallet goes 7127 -> 6127 between the purchase and the launch of Lance's session (L256, L123) and 7743 -> 6743 in A's (A251,
    /// A199), with the launch's 266 at -1000 (docs/caravans-master.md D.2).
    static constexpr uint64_t kBasicCaravanLaunchFee = 1000;
    /// The deploy item a launch grants: `Caravan_Spawn_Item` 0x5429e4da02f00007 (design/item-definitions.json:38286, shown as "Caravan", default quality 1, a stack of one), one of it at
    /// quality 1 into the backpack (the 236 Add of both launches: design generator*.json, spawn_item_236).
    static constexpr uint64_t kDeployItem = 0x5429e4da02f00007ULL;
    static constexpr uint32_t kDeployItemQuantity = 1, kDeployItemQuality = 1;
    /// The 700's parameter bits: [1][the vehicle's FGuid, 128 bits][1][u2 type], in both sessions (158 payload bits with the field and its length, L116 and A190).
    static constexpr uint64_t kLaunchBits = 132;
    /// The Money tier ClientShowCurrencyCallout names (tier 0x5429e40f5d650000 in L256 and A251, fixture callout_266).
    static constexpr uint64_t kMoneyTier = 0x5429e40f5d650000ULL;
    /// The containers one connection may have: the block's 256 ids at the stride of 2 every dynamic id has (protocol/net_guid_allocator.h).
    static constexpr uint32_t kContainerSlots = aoc::protocol::NetGuidAllocator::kBlockSize / 2;

    explicit CaravanMaster(ICaravanMasterSink& sink) : sink_(sink) {}

    /// "I'd like to manage my caravans." is picked at the Caravan Master of `node` (a city-node record): the window is offered to the warehouse's session, 283 is sent, and
    /// the window is recorded as open for `client_key`, replacing a window it had open. The caller closes the dialogue after it (retail's order). False -- nothing sent,
    /// nothing recorded -- when the NPC belongs to no node this server knows (`node` 0) or the 283 could not be sent.
    bool open_window(const std::string& client_key, uint64_t node);

    /// The client's 510 for the Caravans (or the Boats) at `fetch.node`. False when it is not this component's: its type is not Caravan -- the boats lane's, or none --
    /// and the dispatch leaves it to the next handler, nothing sent and nothing logged. True when it is: answered with the 235 -- the character's caravans stabled at that node,
    /// or the empty list -- when a window of this connection is open for that node, ignored (and logged) when none is.
    bool fetch_vehicles(const std::string& client_key, const aoc::protocol::emit::StabledVehicleWindowCodec::Fetch& fetch);

    /// The pawn's 157 for the node: True when a window of this connection is open for it -- answered with the container of each of the character's caravans stabled there
    /// (created now when this connection has none yet) in OwnerInfo's h72, or with nothing when it has none; false when no window is open for it, so that the dispatch can leave it
    /// to the next handler (a 157 carries no type).
    bool fetch_inventories(const std::string& client_key, uint64_t node);

    /// The client's 752: a Caravan_Basic is bought at the window's node, as the class comment says. False when it is not this component's: its type is not Caravan -- the boats
    /// lane's, or none -- and the dispatch leaves it to the next handler, nothing sent and nothing logged. True when it is: bought, refused or ignored, each with its line in the log.
    bool purchase(const std::string& client_key, const aoc::protocol::emit::StabledVehicleCodec::Purchase& request);

    /// The client's 700: one of the character's Stabled caravans is launched at the window's node, as the class comment says. False when it is not this component's: its type is not
    /// Caravan -- the boats lane's, or none -- and the dispatch leaves it to the next handler, nothing sent and nothing logged. True when it is: launched, refused or ignored, each
    /// with its line in the log.
    bool launch(const std::string& client_key, const aoc::protocol::emit::StabledVehicleCodec::Launch& request);

    /// The client's 695 for a vehicle that is one of the character's caravans: validates the stabled caravan, open window, slot (42..52), utility-slot unlock and crate capacity, commits the
    /// backpack removal + `item.stabled_vehicle_parts` replacement in one transaction, and answers every exit path with 217 ClientReceiveCaravanComponentInstallationResponse so BusyOverlay
    /// always clears. Returns false without sending when the vehicle is not one of the character's caravans (leaving ships to boats.inl) or vehicles were not read this session.
    bool install(const std::string& client_key, const aoc::protocol::emit::StabledVehicleCodec::Install& request);

    /// The property stream of the OwnerInfo block a launch sends, before the wallet's field: the two warehouse lists emptied -- the Storage button's window closing -- and h72 for `node` with
    /// `remaining`, the containers of the caravans that are still stabled there (none when the launched one was the only one). Held against both captures' block in
    /// test_stabled_vehicle_codecs (177 bits with no container, the wallet's 310 after it).
    static aoc::protocol::emit::BunchWriter launch_properties(uint64_t node, const std::vector<aoc::protocol::emit::OwnerInfoCodec::StabledContainer>& remaining);

    /// "I would like to delete any active or deploying vehicles" was answered "Yes" -- AR_ResetCaravans (the dialogue's own text: "This action will delete any active vehicles or vehicles in the
    /// deploying state"): the character's caravans that are Active or WaitingDeploy (waiting for their item, or placed with a construction pile standing) are DELETED for good, in ONE transaction
    /// (the sink's `reset_vehicles`: their rows, parts and crates, and the deploy items out of the backpack); Stabled vehicles and other characters' are never touched. Only after the commit does
    /// the world follow, per vehicle: its wagon is taken down (`take_down_wagon`: whichever connection spawned it; the owner's client is told the 370, OwnerInfo's active storage zeroed and the
    /// container destroyed, as retail's delete tells it), what stands for it in the deploy component is dropped (`drop_deployable`), the deploy items' 236 Remove goes out, and the controller's
    /// CaravanLaunchNode is brought to what the vehicles left say -- the node of another that waits, else 0 -- when a vehicle that waited is gone. Nothing to delete: nothing changes and a
    /// line in the log says so. A character whose vehicles were not read, or a transaction the database refuses, deletes nothing and is told by a callout. The caller has sent the dialogue's
    /// greeting first, as retail does (the reset's blocks follow it by about a second in both captures). THE GUESS, in the user's direction: that the reset DELETES (docs/caravans-master.md H.3).
    void reset(const std::string& client_key);

    /// The client's 177 for `storage`: when it is the container of one of this connection's vehicles, the answer is its contents (the pawn's 108) -- the vehicle's crate store as the character's list holds
    /// it: the template's grid and the crate in each slot that has one, the rows of item.stabled_vehicle_crates read at login and kept after every commit (docs/caravans.md M7.4 slice 5 part 2) -- and this
    /// is true; false leaves it to the containers that are not this component's.
    bool storage_requested(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& storage);

    /// The vehicle whose container on this connection's pawn `storage` names, with the node of the Caravan window the connection has open (nothing: none), for what moves a crate into or out of that
    /// container (Pack Crates, CratePacking). Nothing when `storage` names none of this connection's containers -- a launched vehicle's was destroyed and is not one.
    struct StabledContainer {
        std::string vehicle;
        std::optional<uint64_t> window_node;
    };
    std::optional<StabledContainer> container_named(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& storage) const;

    /// A caravan of the character's was TURNED IN at `node` (CaravanTurnIn, docs/caravans.md M7.6): `vehicle` -- already Stabled at the node in the character's list -- gets the container every stabled caravan has on this
    /// connection, made here by the one machine that makes them (`container_of`'s, split in two so that the order is the capture's, pkt830): the OwnerInfo block of h72 -- the node and the container of every caravan of the
    /// character's in the stable there that has one on this connection, this one's among them -- with the active storage (h75-80) cleared when `clear_active`, THEN the container's creation, THEN the DESTROY of `wagon_container`,
    /// the wagon's own, under the whole NetGUID it was created with (when the connection held one). The container's NetGUID; nothing when it could not be made. The crates the vehicle holds are the caller's to add (a 236 each).
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> turned_in(const std::string& client_key, const StabledVehicle& vehicle, uint64_t node,
                                                                       const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& wagon_container, bool clear_active);

    /// When a stabled caravan leaves the stable without a Caravan Master launch (Caravan Request Beacon placement), destroys any pawn container this connection holds for it and
    /// refreshes OwnerInfo h72 if the connection has that node's Caravan window open.
    void evict_stabled_container(const std::string& client_key, const std::string& vehicle_guid);

    /// The client's 438: the connection's window is forgotten. False when it had none open (the 438 is then a wagon's, a warehouse's or the boats lane's).
    bool close_window(const std::string& client_key);

    /// The connection is gone: its window, and the containers that were its pawn's, with the block their ids came from.
    void forget(const std::string& client_key);

    /// The node of the Caravan window the connection has open: from `open_window` until its 438 (`close_window`), the connection's end (`forget`) or a window that
    /// replaces it; nothing when none is open. What the warehouse asks before it deletes a crate (IWarehouseSink::caravan_window: refused while this window is open,
    /// the user's decision of 2026-10-30, docs/warehouse.md section 6 "Deleting").
    std::optional<uint64_t> window_node(const std::string& client_key) const;

    /// The 235's parameters when nothing is stored: ClientReceiveStabledVehiclesFromFetch's array at its default and bHasActive false -- `[0][0]`, two bits, the answer of
    /// L__Purchase_Caravan pkt140 (design generator, vehicles_235_empty; test_caravan_master holds it bit for bit).
    static aoc::protocol::emit::BunchWriter no_vehicles();

    /// The 235's parameters for `vehicles`, a character's caravans at a node (ClientReceiveStabledVehiclesFromFetch, docs/caravans-master.md A.3 row 6): the lifted
    /// StabledVehicleCodec::vehicle_list written from the stored values -- each vehicle's guid, its six parts in the order they were stored (retail's: the Harness 46 before the
    /// BeastOfBurden 45), the node, the template, the state, the type, `bIsEmpty` 0 -- and `has_active` as the RPC's second parameter. Throws std::invalid_argument for a vehicle the
    /// wire cannot say (a guid that is no FGuid, a part with no creation state, a slot of eight bits). No vehicle: retail's own two bits, `no_vehicles` for `has_active` false
    /// (the lifted writer would spell an empty list in eighteen). Held against both captures' 235 (test_stabled_vehicle_codecs).
    static aoc::protocol::emit::BunchWriter vehicle_list(const std::vector<StabledVehicle>& vehicles, bool has_active);

    /// FStabledVehicleClientData of `vehicle`, as the 235 writes it for each of its vehicles: the lifted writer's one-vehicle list without its header (the written bit and the u16 count) and its trailing bHasActive -- the
    /// one writer of this struct, so that the 234 of Collect Cargo (CaravanCollectCodec::loot_crates), which carries the same struct, writes it from the same code. `type` is the struct's EAoCStabledVehicleType: the 235's is the
    /// vehicle's own; the 234's is `CaravanCollectCodec::kLootVehicleType`, 0, in both captures. Throws what `vehicle_list` throws.
    static aoc::protocol::emit::BunchWriter vehicle_data(const StabledVehicle& vehicle, uint8_t type);

private:
    /// What a connection has on its pawn: the container of each of its vehicles that is still in the stable, by the vehicle's guid, how many ids of its block are spent, the ids a
    /// launch gave back and whether it holds the block.
    struct Containers {
        std::map<std::string, aoc::protocol::emit::FIntrepidNetworkGUID> by_vehicle;
        uint32_t minted = 0;
        /// The ids of containers destroyed on the client (a launch), oldest first, to be made again only when the block has no fresh id left: what the client does with a NetGUID that
        /// names a new object after one it destroyed is in no capture (protocol/net_guid_allocator.h, "Why no reuse"), so the ids a session has not used come first and a reuse waits for
        /// the 129th container. A destroy that was not sent gives nothing back: the client still holds that object.
        std::deque<uint64_t> freed;
        bool block = false;
    };

    /// The NetGUID block of a connection's containers: its own key, `"stable:" + client_key` (docs/caravans-master.md F.6), not the connection's player block and not the
    /// warehouse's shared pool.
    static std::string block_key(const std::string& client_key) { return "stable:" + client_key; }

    /// A container's id picked from the connection's block, nothing sent and nothing spent yet: `fresh` says it is an id the block has not used.
    struct Reserved {
        aoc::protocol::emit::FIntrepidNetworkGUID container;
        bool fresh = true;
    };
    std::optional<Reserved> reserve_container(const std::string& client_key);
    /// The creation of a reserved container on the connection's pawn; the id is spent and the container recorded for the vehicle only when it went out.
    bool create_reserved(const std::string& client_key, const ICaravanMasterSink::Owner& owner, const StabledVehicle& vehicle, const Reserved& reserved);

    /// The container of `vehicle` on this connection's pawn: the one it has, or -- made now -- a new one from the connection's block (the id is spent only once the creation
    /// went out): a fresh id while the block has one, else the oldest id a launch gave back. Nothing when the block has none to give or the creation could not be sent.
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> container_of(const std::string& client_key, const ICaravanMasterSink::Owner& owner, const StabledVehicle& vehicle);

    /// A refusal: the callout the player sees and one line in the log, with the error EStabledVehicleErrorType's enum would name (`error`).
    void refuse(const std::string& client_key, const std::string& who, const std::string& what, const char* error, const std::string& text, const std::string& why);

    ICaravanMasterSink& sink_;
    std::map<std::string, uint64_t> windows_;           // by client key: the node of the Caravan window the connection has open
    std::map<std::string, Containers> containers_;      // by client key: the containers created on the connection's pawn
};

}  // namespace aoc::net
