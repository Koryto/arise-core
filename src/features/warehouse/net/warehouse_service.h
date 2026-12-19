#pragma once
// A node's Storage Clerk (docs/warehouse.md): the dialogue's AR_ServiceNPC_WarehouseClerk opens the window (206), the
// client's 1012 / 814 / pawn 158 / 177 / 754 / 755 / 440 and the 808 storage events are answered with the components,
// the OwnerInfo lists, the summary (239), the container payloads (237), the 236 pairs and, for a purchase, the wallet's
// callout.
//
// The service never touches a socket, a database or the inventory: the stored holding, the carried items, the wallet
// and every send go through IWarehouseSink, which GameServer implements with a private nested relay (warehouse.inl),
// the way CitizenshipService reaches ICitizenshipSink. Connections are named by their client key. Every call is made
// with the server's client_mu_ held.
#include "features/warehouse/data/warehouse_catalog.h"
#include "features/warehouse/storage/warehouse_store.h"
#include "features/warehouse/wire/warehouse_component_codec.h"
#include "features/warehouse/wire/warehouse_rpc_codec.h"
#include "items/inventory.h"
#include "items/resource_bag_layout.h"
#include "protocol/emit/item_storage_codec.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/owner_info_codec.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace aoc::net::world_state {

/// Where in the character's carried items a deposit comes from or a withdrawal goes to.
struct WarehouseLocation {
    enum class Kind { Backpack, ResourceBag, CargoHold };
    Kind kind = Kind::Backpack;
    aoc::items::EquipSlot bag = aoc::items::EquipSlot::ResourceBag;  // ResourceBag only
    uint32_t slot = 0;                                               // not read for the CargoHold (slot 53)
};

/// A warehouse container as it must stand once a move has landed.
struct WarehouseWrite {
    uint64_t node = 0;  // the key the container's rows are stored under (`Component::store`): the node's or the estate's for a tab, WarehouseStore::kGlobalItems (0) for an item chunk
    uint64_t container = 0;
    std::map<uint32_t, aoc::items::ItemInstance> slots;
};

/// How a commit ended. Unknown: the outcome could not be told (the connection died around the COMMIT, CharacterPersistence::nothing_committed is false), the stored containers may be the move's: the caller
/// forgets its copy of them.
enum class Commit { Done, Failed, Unknown };

/// What a move takes out of the carried items: `quantity` of the stack `instance_id` at `from` (the whole stack when it is all of it).
struct CarriedTake {
    WarehouseLocation from;
    std::string instance_id;
    uint32_t quantity = 0;
};
/// What a move puts into them: `item` into the empty cell `to` (its instance kept), or, when `onto` names the equal stack in the cell, `item.quantity` more onto it.
struct CarriedPut {
    WarehouseLocation to;
    aoc::items::ItemInstance item;
    std::string onto;
};

/// What a visit, a purchase or a specialization sends on the pawn channel: the components to destroy (before the creations: a specialized tab's old
/// component, docs/warehouse.md "Specialization"), the components to create, the existing ones whose bReadOnly changes, and the OwnerInfo lists.
struct WarehouseComponentDelivery {
    std::vector<uint64_t> destroyed;
    std::vector<std::pair<uint64_t, aoc::protocol::emit::WarehouseTabComponent>> tabs;
    std::vector<std::pair<uint64_t, aoc::protocol::emit::NodeChunkComponent>> chunks;
    std::vector<std::pair<uint64_t, bool>> read_only;
    aoc::protocol::emit::OwnerInfoCodec::WarehouseContainers lists;
};

class IWarehouseSink {
public:
    virtual ~IWarehouseSink() = default;

    virtual std::optional<std::string> character(const std::string& client_key) = 0;
    /// Non-empty callout text when a Corrupted player is refused access to the warehouse.
    virtual std::optional<std::string> corrupted_refusal(const std::string& client_key) { (void)client_key; return std::nullopt; }
    virtual void send_callout(const std::string& client_key, const std::string& text) { (void)client_key; (void)text; }
    /// The words of the character's FGuid, the components' PlayerGuid.
    virtual std::array<uint32_t, 4> player_guid(const std::string& client_key) = 0;
    /// The node's level (0 when it is not known) and whether the character is a citizen of it.
    virtual uint8_t node_level(uint64_t node) = 0;
    virtual bool citizen_of(const std::string& client_key, uint64_t node) = 0;
    /// The character's ENodeReputationRank at the node (0 Peasant .. 4 Aristocrat, features/nodes/data/node_reputation_ranks.h):
    /// what the Liege and above entries' gates read (docs/warehouse.md).
    virtual uint8_t reputation_rank(const std::string& client_key, uint64_t node) = 0;
    /// Whether the connection has a component GUID left to mint.
    virtual bool can_mint_component(const std::string& client_key) = 0;
    /// A component GUID of the connection's own range (player block + 128..255), 0 when none is left.
    virtual uint64_t mint_component(const std::string& client_key) = 0;
    /// The class exports (once per connection), the component blocks and the OwnerInfo lists; false when not sent.
    virtual bool send_components(const std::string& client_key, const WarehouseComponentDelivery& delivery) = 0;
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
    virtual bool send_pawn_rpc(const std::string& client_key, uint32_t field,
                               const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// A container's payload (237) for its component.
    virtual bool send_payload(const std::string& client_key, uint64_t component,
                              const aoc::protocol::emit::PlainStorageWireState& state) = 0;
    /// What the character keeps at `node`; nothing when it could not be read. NOT an empty holding: every move writes a container from the holding the session was opened with
    /// (`WarehouseStore::write_container` replaces the container's rows), so a read that failed and was taken for "nothing stored" would let the next deposit overwrite everything the
    /// database holds. A visit whose holding is nothing opens no window.
    virtual std::optional<aoc::storage::pg::WarehouseHolding> holding(const std::string& client_key, uint64_t node) = 0;
    /// The nodes (and estates) where the character keeps something: items in any container, or a bought tab or chunk. Nothing when it could not be read. The remote view and OwnerInfo 73/74 are bounded by it.
    virtual std::vector<uint64_t> stored_nodes(const std::string& client_key) = 0;
    /// Where a storage event's container GUID and slot name carried items; nullopt for anything else.
    virtual std::optional<WarehouseLocation> carried_location(const std::string& client_key, uint64_t storage,
                                                              uint32_t slot) = 0;
    virtual std::optional<aoc::items::ItemInstance> carried(const std::string& client_key, const WarehouseLocation& at) = 0;
    /// Whether the item is a resource (lives in resource bags and material tabs) rather than a plain item.
    virtual bool is_resource(const aoc::items::ItemVariant& variant) = 0;
    /// Whether the item is carried on the back (a crate, EquipSlot::CargoHold): the client's category 6, which a Claim to Warehouse never
    /// places (`plan_claim`). False by default.
    virtual bool carried_on_back(const aoc::items::ItemVariant& /*variant*/) { return false; }
    /// The "Removed <item>" loot toast (ECalloutType::Loot_Removed 16) a delete's Remove carries, as retail's two captured deletes carry it (aoc_inventory_DELETE_item pkt114,
    /// inventory_management_deletion pkt245; docs/warehouse.md section 4, "Deleting"). Nothing by default: the Remove then goes without one.
    virtual std::optional<aoc::protocol::emit::LootCalloutWire> removed_toast(const aoc::protocol::emit::PlainItemWireState& /*item*/) { return std::nullopt; }
    /// The node of the Caravan Master's window the connection has open (GameServer: CaravanMaster::window_node -- open from the dialogue's "I'd like to manage my caravans." until
    /// its 438, the connection's end or another window), nothing when none is. A crate is not deleted while one is (`delete_stored`, the user's decision of 2026-10-30). Nothing by default.
    virtual std::optional<uint64_t> caravan_window(const std::string& /*client_key*/) { return std::nullopt; }
    /// The stack limit of an item in a warehouse tab: the item definition's MaxStackSize, raised by the tab's StorageMaxStackSizeModifiers (empty for a base tab) the way a worn bag's are -- the client takes a
    /// tab's limit from its replicated modifiers alone (protocol-ref, docs/warehouse.md "Specialization"). The limit in the carried container `at` (a worn bag has its own modifiers).
    virtual uint32_t max_stack(const aoc::items::ItemVariant& variant, const std::vector<aoc::items::StackModifier>& modifiers) = 0;
    virtual uint32_t carried_max_stack(const std::string& client_key, const WarehouseLocation& at, const aoc::items::ItemVariant& variant) = 0;
    /// A fresh 32-hex item instance id: the part a split takes out of a stack.
    virtual std::string new_instance_id() = 0;
    /// A move lands in ONE transaction: `takes` leave the carried items (a whole stack or a part of it), `puts` enter them (into an empty cell, or `onto` the equal stack there), and the
    /// containers `writes` are stored whole. Any of the three may be empty (a move inside the warehouse touches no carried item). Failed: nothing changed.
    virtual Commit commit(const std::string& client_key, const std::vector<CarriedTake>& takes, const std::vector<CarriedPut>& puts,
                        const std::vector<WarehouseWrite>& writes) = 0;
    /// The 236 events of the last deposit or withdrawal's carried side, with the loot toast.
    virtual bool send_inventory_events(const std::string& client_key, const std::string& instigating_client) = 0;
    virtual int64_t copper(const std::string& client_key) = 0;
    /// How a specialization ended. NotEmpty: the stored tab holds items (a stale session copy said it was empty). Anything but Done stored nothing.
    enum class Specialize { Done, NotEmpty, Failed };
    /// Stores that the character's tab `container` of `node` is now the SWTD `record` (WarehouseStore::specialize).
    virtual Specialize specialize(const std::string& client_key, uint64_t node, uint64_t container, uint64_t record) = 0;
    /// How a purchase ended. Anything but Done stored neither the unlock nor the coin.
    enum class Purchase { Done, NoFunds, Failed };
    /// Records the purchase of `record` at `node` and takes `copper` from the wallet in ONE transaction, then shows
    /// the callout of `gold` units. NoFunds when the stored purse cannot pay, Failed when it was recorded already or
    /// could not be written.
    virtual Purchase purchase(const std::string& client_key, uint64_t node, uint64_t record, int64_t copper,
                              int64_t gold) = 0;
};

/// Where a town's Cargo tab opens (AOC_WAREHOUSE_CARGO_LEVEL, docs/dev-settings.md, docs/warehouse.md section 1). Retail, the default: where the tab's
/// gate opens it -- a DefaultCrate settlement's DefaultCargoTab from Village (CacheDB t351), a LawlessCrate node's at every level. Any, THIS SERVER'S OWN
/// CHOICE AND NOT RETAIL'S: a crate tab whose one gate is the node's level is open at every level, so a Crossroads town keeps crates; a crate tab that is
/// never open (Lionhold_Cargo) or needs citizenship or a rank keeps its gate, and the material tabs and item chunks keep theirs.
enum class CargoLevel { Retail, Any };
/// `any` is Any; anything else, `retail` included, is Retail (the setting arrives lowercased, dev_settings::choice).
CargoLevel cargo_level_of(std::string_view setting);

/// The rank a citizen's storage expansions are judged at (AOC_WAREHOUSE_CITIZEN_RANK, docs/dev-settings.md, docs/warehouse.md section 1).
/// Retail, the default: the citizen's own ENodeReputationRank at the node, as retail's data gates them (CacheDB t349/t351; t217's perk
/// list): a Peasant citizen gets the _Citizen tab alone. Commoner, THIS SERVER'S RULE BEFORE ROUND 10 AND NOT RETAIL'S: a citizen
/// counts as at least a Commoner, so a Peasant citizen also has both Level3_Citizen entries. A non-citizen has no rank either way.
enum class CitizenRank { Retail, Commoner };
/// `commoner` is Commoner; anything else, `retail` included, is Retail (the setting arrives lowercased, dev_settings::choice).
CitizenRank citizen_rank_of(std::string_view setting);

class WarehouseService {
public:
    /// EItemStorageErrors values the client understands in a refused event's status (client type layout).
    static constexpr uint8_t kFailed = 1, kNoItemInSlot = 5, kInvalidSlot = 7, kInvalidItem = 10, kInvalidContainer = 11,
                             kInvalidEvent = 12;
    /// EWarehouseError values of ClientReportWarehouseError (client type layout).
    static constexpr uint8_t kErrorGeneral = 0, kErrorAlreadyOwned = 1, kErrorNoContainer = 2, kErrorInsufficientCurrency = 5,
                             kErrorInvalidLocation = 6, kErrorDatabase = 10;
    /// EWarehouseError::ContainerNotEmpty, client type layout: the retail server's word for a specialization of a tab that still holds items (protocol-ref, "still contains materials").
    static constexpr uint8_t kErrorContainerNotEmpty = 4;
    /// The dialogue ActionResponse of the Storage Clerk's "access my storage" (AR_ServiceNPC_WarehouseClerk,
    /// design/dialogues.json: the choice of node 0x5429e8cf35714d9d).
    static constexpr uint64_t kClerkResponse = 0x5429e45936f00001ULL;
    /// AAoCPlayerController::ClientReceiveStorageEvent (game_server.h kClientReceiveStorageEvent).
    static constexpr uint32_t kClientReceiveStorageEvent = 236;
    /// The Money tier ClientShowCurrencyCallout names for a warehouse purchase (aoc_inventory_expand_storage_material f133:
    /// tier 0x5429e40f5d650000, delta -5 for a 5 Gold tab).
    static constexpr uint64_t kMoneyTier = 0x5429e40f5d650000ULL;
    /// The window's EStorageAccessConfig: GlobalItems | NodeMaterials | NodeCrates, the 1012's of every capture (cfg 7).
    static constexpr uint8_t kAccessConfig = 7;
    /// The crate slot (EEquipSlot::CargoHold) and the one tab it pairs with.
    static constexpr uint32_t kCargoSlot = 53;

    /// Both outlive the service. `items`, when given, is the catalog same_stack uses so a deposit merges by that item's rarity tier, and the one
    /// plan_claim reads each item's footprint from (without it every item is 1x1). `cargo`: where a
    /// town's Cargo tab opens, fixed for the service's life (GameServer reads AOC_WAREHOUSE_CARGO_LEVEL once).
    WarehouseService(const aoc::world::WarehouseCatalog& catalog, IWarehouseSink& sink,
                     const aoc::items::ItemDefinitionCatalog* items = nullptr, CargoLevel cargo = CargoLevel::Retail,
                     CitizenRank citizen_rank = CitizenRank::Retail)  // AOC_WAREHOUSE_CITIZEN_RANK, read once by GameServer as `cargo` is
        : catalog_(catalog), sink_(sink), items_(items), cargo_(cargo), citizen_rank_(citizen_rank) {}
    CitizenRank citizen_rank() const { return citizen_rank_; }
    CargoLevel cargo_level() const { return cargo_; }
    /// Whether a Remove on a warehouse component deletes the stack (AOC_WAREHOUSE_DELETE, docs/dev-settings.md; on by default). Off: every Remove is refused with the request
    /// echoed, as before round 10 -- the client then takes the stack out of its grid while the warehouse keeps it.
    void set_deletes(bool on) { deletes_ = on; }
    bool deletes() const { return deletes_; }
    /// Whether a crate's delete is refused while the connection's Caravan Master window is open (AOC_WAREHOUSE_CRATE_DELETE, docs/dev-settings.md; on by default): THE USER'S
    /// DECISION OF 2026-10-30, not retail's -- no capture shows retail refusing it. A failed Pack Crates drag in that window ends in "Delete <crate>?" on the crate tab
    /// (docs/caravans-master.md A.9), and accepting it would destroy the crate. Off (`retail`): the crate is deleted whatever window is open, as on retail by inference.
    void set_crate_guard(bool on) { crate_guard_ = on; }
    bool crate_guard() const { return crate_guard_; }

    /// The Storage Clerk's dialogue response, at the clerk of `node` (a city-node record): 206. False (and the
    /// reason logged by the caller) when the node has no warehouse definition.
    /// `clerk` is the NPC actor whose dialogue it is (0: not known): settle_warehouse closes the window when the player has
    /// walked away from it (`clerk_of`, `withdraw`).
    bool open_window(const std::string& client_key, int64_t node, uint64_t clerk = 0);

    /// The 206 for any window `id` names, carrying `access_config`. `anchor` is the actor whose reach settle_warehouse measures (what
    /// `clerk_of` answers; 0: not known). `gate_node` is the node whose level, citizenship and reputation judge the tabs' and chunks' gates:
    /// a node window's own record, or, for a window that is no node's, the node it stands in. False (nothing offered, nothing sent) when
    /// `site_of` knows nothing of `id`, or the site lists no definition at all.
    bool open_window(const std::string& client_key, const aoc::protocol::emit::WarehouseId& id, uint8_t access_config, uint64_t anchor,
                     int64_t gate_node);

    /// What a window of `id` serves: the definitions its tabs and chunks come from, and the record its tab rows are stored under (`id` of the
    /// result). Area 1 (Node): the node's own entry of the catalog. Area 2 (Freehold, INFERRED, docs/freeholds.md issue #216 "Retail split"): the estate's record
    /// over WarehouseCatalog::kFreeholdStorageDef (the estate's own materials, one tab, no crate def) and the item chunks of `gate_node`, the node under the
    /// estate -- the free chunks the Storage Clerk of that node shows; their rows, as every window's chunks, are the character's one item storage (WarehouseStore::kGlobalItems). Nothing when that node names no chunk definition, is not in
    /// the catalog, or is 0 (the default); nothing for any other area, for a node the catalog does not list (area 1), and for record 0. `gate_node` is not read for area 1.
    std::optional<aoc::world::WarehouseNodeRecord> site_of(const aoc::protocol::emit::WarehouseId& id, int64_t gate_node = 0) const;

    /// `node`'s window is OFFERED to this connection, without the clerk's 206: what `open_window` does before it sends it. The Caravan Master's window
    /// prefetches the same components for its Storage button (docs/caravans-master.md B.4), so the 1012 it sends the moment it opens is answered, for this
    /// node and no other. False, nothing offered, when the node has no warehouse definition (the catalog lists 78 nodes): that window opens without Storage.
    /// The offer is the Caravan Master's (`Offer::caravan`): while its window is open (IWarehouseSink::caravan_window) no crate is deleted through it (`set_crate_guard`).
    bool offer(const std::string& client_key, int64_t node, uint64_t clerk = 0);

    /// The actor that offered this connection's window -- the clerk NPC, or the anchor of `open_window(.., id, ..)` (0: it did not
    /// say) --, nothing when no window is offered.
    std::optional<uint64_t> clerk_of(const std::string& client_key) const;
    /// The offer is taken back: `on_close`, and the node is no longer offered, so a 1012 for it is refused until the clerk
    /// offers it again. For a player who has walked away from the clerk (docs/anticheat.md, "Reach").
    void withdraw(const std::string& client_key);

    /// 1012: creates or revives the window's components, lists them in OwnerInfo and answers with the summary. Refused unless
    /// the clerk's dialogue (or `open_window`) offered exactly this window, area and record.
    bool on_visit(const std::string& client_key, const aoc::protocol::emit::WarehouseVisit& visit);
    /// 814. Answered for the offered or the open window only, area and record both.
    bool on_summary_request(const std::string& client_key, const aoc::protocol::emit::WarehouseId& id);
    /// Pawn 158: the payloads of the visit's containers of that storage type.
    bool on_fetch(const std::string& client_key, const aoc::protocol::emit::WarehouseFetch& fetch);
    /// Pawn 177: true when `component` is one of this connection's warehouse components (its payload is sent).
    bool on_request_data(const std::string& client_key, uint64_t component);
    /// Whether an 808 names one of this connection's warehouse components (as source or target).
    bool names_component(const std::string& client_key, const aoc::protocol::emit::ItemStorageEventWire& event) const;
    /// An 808 that names one: applied, or refused with the request echoed carrying the status -- except a refused delete (a Remove), which is not echoed: the
    /// named containers' payloads go again (docs/warehouse.md section 6, "Deleting").
    void on_storage_event(const std::string& client_key, const aoc::protocol::emit::ItemStorageEventWire& event);
    /// 754 (`chunk` true) and 755: the purchase of an item chunk or a material tab.
    bool on_purchase(const std::string& client_key, int64_t record, bool chunk);
    /// 941: the tab at `request.index` of the open window becomes the kind `request.record` names. The tab must hold no item; its component is replaced by a new one
    /// of the kind's grid and modifiers (docs/warehouse.md "Specialization"). False when it was refused (the client is told for the errors it has a word for).
    bool on_specialize(const std::string& client_key, const aoc::protocol::emit::WarehouseSpecialize& request);
    /// 440: the window closed.
    void on_close(const std::string& client_key);

    /// What one of this connection's warehouse components is, for the writers that move items between a tab and something that is not the character's carried items -- Pack Crates, a crate between a
    /// crate tab and a stabled vehicle's store (features/caravans/net/crate_packing.h): the record of the open window (a node's; an estate's in an area-2 window), the tab's own record (the container the rows
    /// are kept under), whether it is the CRATE tab (a material tab or a chunk is not) and how many slots it has. Nothing for a component this connection was never delivered, one of another window, and a window that is not open.
    /// `node` is the key the component's rows are stored under (`Component::store`): the window's record for a node's tab, and in an area-2 window the estate's for the tab, the node's for a chunk.
    struct ComponentView {
        int64_t node = 0;
        uint64_t record = 0;
        bool crate_tab = false;
        uint32_t capacity = 0;
    };
    std::optional<ComponentView> component(const std::string& client_key, uint64_t guid) const;

    /// A write that did not go through this service's own moves has changed the container `record` of `node` -- the crate a Pack Crates move took out of the crate tab or put into it --: the session's copy of
    /// the holding takes `slots`, as it takes them after its own moves, so that the tab it shows and the next move it decides on are what the database holds. Nothing when the connection has no open
    /// window at the node `node` (an area-1 window: a crate tab is a node's).
    void adopt(const std::string& client_key, int64_t node, uint64_t record, std::map<uint32_t, aoc::items::ItemInstance> slots);
    /// Adopts a committed out-of-band container write (for example a buy-order turn-in consuming settlement storage, #1978)
    /// into the connection's cached holding when its current window covers `store_node` (or any window for kGlobalItems),
    /// and resends the container's 237 payload to every created component for `(store_node, record)` in that window.
    void adopt_and_refresh(const std::string& client_key, uint64_t store_node, uint64_t record,
                           std::map<uint32_t, aoc::items::ItemInstance> slots);
    /// The connection is gone.
    void forget(const std::string& client_key) { sessions_.erase(client_key); }

    /// How `list_at_station` ended. Listed: the node's warehouse is listed now (created, or revived and listed again). Already: it was the
    /// window the client holds (a station listing or the clerk's own window at that node), nothing read. NoWarehouse: the node has no warehouse
    /// definition. Unread: what the character keeps there could not be read. ClerkOpen: a clerk's window of another node, or a chest's, is open and stays the
    /// listed warehouse. NotSent: no component GUID was left, or the send failed. Only Listed and Already leave the node listed; a NoWarehouse or
    /// an Unread also ends a station listing of another node (its lists emptied on the client, as a clerk's close empties them), so the client's
    /// Warehouse button locks there and no claim at this station lands in that other node's warehouse.
    enum class StationListing { Listed, Already, NoWarehouse, Unread, ClerkOpen, NotSent };
    /// A processing station's window opened at `node` (area 1) on this connection: the node's warehouse is listed, as retail's station F lists it
    /// (ranger pkt110: the components created, OwnerInfo 69/70/71 and 74, no 73; six captures: bReadOnly 0 on the tabs that exist). The client's
    /// Claim dialog keeps its Warehouse button locked unless the goods fit the tabs OwnerInfo lists (UpdateButtonLocks protocol-ref), so without
    /// this no Claim to Warehouse is ever sent. What the character keeps there is read first (`holding`); a read that failed lists nothing. No
    /// 206 and no 239: no window opens. `at`: where the station stands, which `leave_station` is measured from.
    StationListing list_at_station(const std::string& client_key, int64_t node, const std::array<double, 3>& at);
    /// The station that listed the window, while its listing stands; nothing otherwise (no listing, a clerk's window, the player walked away).
    std::optional<std::array<double, 3>> station_of(const std::string& client_key) const;
    /// The player left that station: bReadOnly 1 on the listed tabs and the crate tab (not the chunks), the lists kept (tank 175031 pkt690).
    void leave_station(const std::string& client_key);

    /// Where a Claim to Warehouse's `stacks` (one a roll, in roll order, no instance id yet) land in the connection's LISTED warehouse: the
    /// containers the client's own fit read (`Fit` protocol-ref), placed by the client's slot finder (protocol-ref), which retail's 842 handler
    /// runs too (protocol-ref): pass 1 onto the equal stacks with room, pass 2 the first slot ascending where the stack's whole footprint
    /// (the catalog's ItemDefinition::footprint, 1x1 without one) fits the tab's grid on cells no stack covers (protocol-ref -> protocol-ref);
    /// an item chunk one slot a stack. Nothing in the session changes; `adopt_claim` takes the result once it is stored.
    struct ClaimDeposit {
        enum class Status { Planned, NoWarehouse, NoRoom } status = Status::NoWarehouse;
        int64_t node = 0;                 // the node the claim goes to: the listed window's record, or the gate node of a chest's window
        aoc::protocol::emit::WarehouseId window{};  // the listed window, which `adopt_claim` holds the session to
        struct Change {
            uint64_t record = 0;          // the tab's or chunk's record: the rows' container_record
            uint64_t store = 0;           // the rows' node_id (`Component::store`): `node`, or the estate for a chest's materials
            uint64_t guid = 0;            // its component on this connection
            std::map<uint32_t, aoc::items::ItemInstance> before, after;
        };
        std::vector<Change> changes;      // the containers it changes, in OwnerInfo order (69's, then 71's)
        std::vector<std::pair<std::string, uint32_t>> made;  // every placement in roll order: the new stack's id (or the stack it joined), the count
        struct Placement {
            uint64_t item = 0;
            uint32_t quality = 0;         // the stack's ItemCreationState quality
            uint32_t count = 0;
            bool chunk = false;           // an item chunk's slot, else a material tab's
            uint64_t record = 0;          // the container's record
            uint32_t slot = 0;
            bool joined = false;          // onto the equal stack there, else a new stack
        };
        std::vector<Placement> placements;  // `made`'s, where each went: for the log
        /// Each roll's containers (their component GUIDs) in the order its stacks went in, the slot finder's (R14: "one 240 a roll a container,
        /// containers in the order the stacks went in"): pass 1's equal stack in a later tab comes before pass 2's empty slot in an earlier one.
        std::vector<std::vector<uint64_t>> order;
        std::string why;                  // not Planned: why, for the log
    };
    /// `station_node`: the node of the processing station the claim is made at. The listed warehouse must be that node's -- a station's F lists
    /// its own node's, so the goods go into the station's node or nowhere -- unless a Storage Clerk's window is open, whose components the client's
    /// fit read and retail's 842 handler claims into (its ActiveComponents, protocol-ref; INFERRED, no capture has a clerk window open at a claim).
    ClaimDeposit plan_claim(const std::string& client_key, int64_t station_node, const std::vector<aoc::items::ItemInstance>& stacks);
    /// After the deposit's transaction committed: the session's copy takes each change's `after` (when the session still lists that node), so the
    /// next 177 and the next clerk move see the claimed stacks.
    void adopt_claim(const std::string& client_key, const ClaimDeposit& deposit);
    /// The payload (237) of each changed container again: what the claim did could not be told as storage events.
    void resend_payloads(const std::string& client_key, const ClaimDeposit& deposit);

    /// The summary of `node` for a viewer: every entry of the node's definitions in their order, the viewer's availability
    /// and the costs in Gold (the 239, bit-exact against aoc_inventory_move_crate_to_warehouse_storage f150).
    aoc::protocol::emit::WarehouseSummary summary(const aoc::world::WarehouseNodeRecord& node,
                                                  const aoc::world::WarehouseViewer& viewer) const;

private:
    /// A window offered to the connection: its id, the node its gates are judged by, and the EStorageAccessConfig of its 206.
    struct Offer {
        aoc::protocol::emit::WarehouseId id;
        int64_t gate_node = 0;
        uint8_t access_config = kAccessConfig;
        bool caravan = false;  // offered by `offer`, the Caravan Master's Storage button -- not a clerk's or a chest's 206 (`open_window`)
        bool needs_visit = false;  // a clerk's 206 was sent: the next 814 for this id makes the visit (on_summary_request)
    };
    /// The window's area and record, then the tab's or the chunk's own record: a tab of one window is another component than the same tab of another.
    using ComponentKey = std::tuple<uint8_t, int64_t, uint64_t>;
    struct Component {
        enum class Kind { MaterialTab, CrateTab, Chunk };
        uint64_t guid = 0;
        uint64_t record = 0;
        uint64_t store = 0;  // the key the container's rows are kept under (warehouse_items' node_id): the window's record for a tab, WarehouseStore::kGlobalItems for an item chunk
        Kind kind = Kind::MaterialTab;
        uint32_t capacity = 0;
        uint32_t columns = 0, rows = 0;  // a tab's grid, the payload's Dimension
        int32_t index = 0;
        bool created = false;
        bool read_only = false;
        uint64_t specialized = 0;                                  // the SWTD record the tab was specialized to, 0 for a base tab
        std::vector<aoc::items::StackModifier> modifiers;          // StorageMaxStackSizeModifiers of that kind, empty for none
    };
    struct Session {
        std::optional<Offer> offered;    // the window the clerk's dialogue (or `open_window`) opened
        uint64_t clerk = 0;              // the actor of that offer, 0 when not known
        aoc::protocol::emit::WarehouseId window{0, 0};  // the window of the visit; area 0 (Unknown) before the first
        aoc::world::WarehouseNodeRecord site;           // what it serves (`site_of`)
        int64_t gate_node = 0;           // the node its gates are judged by (the offer's)
        bool open = false;
        bool remote = false;             // the window is another settlement's, seen from the offered one: read-only
        bool sent_material_ids = false;  // the open window's visit sent OwnerInfo 73: its close empties it, whatever kind of tab the window held
        bool sent_crate_ids = false;     // the same for 74
        aoc::world::WarehouseViewer viewer;
        aoc::storage::pg::WarehouseHolding holding;
        std::map<ComponentKey, Component> components;  // by window and record, for the connection's life
        bool listed = false;                                  // the window's lists are on the client: a visit's, or a processing station's F
        std::vector<ComponentKey> listed_tabs, listed_chunks; // what OwnerInfo 69 / 71 holds, in its order: what a Claim to Warehouse lands in
        std::optional<std::array<double, 3>> station_at;      // the processing station whose F listed the window (its walk-away)
    };

    /// Whether the component under `key` belongs to the session's current window.
    static bool in_window(const Session& session, const ComponentKey& key) {
        return std::get<0>(key) == session.window.area && std::get<1>(key) == session.window.record;
    }
    /// Offers `id` to the connection: `open_window` without the 206. False when it has no site or the site lists no definition.
    bool offer_window(const std::string& client_key, const aoc::protocol::emit::WarehouseId& id, uint8_t access_config, uint64_t anchor,
                      int64_t gate_node);
    /// Whether the viewer may have the tab: its gate, except a crate tab under CargoLevel::Any whose one gate is the node's level, which is open. The ONE
    /// rule the 239's bIsAvailable (`summary_of`) and the visit's components (`owned_components`) both read, so the two never disagree.
    bool tab_open(const aoc::world::WarehouseTabRecord& tab, const aoc::world::WarehouseViewer& viewer) const;
    /// Whether `tab` is a free (no cost) tab of the kind `crates` that the viewer may have (`tab_open`). The ONE test `owned_components` and `lists_free_tab` share.
    bool free_tab_open(const aoc::world::WarehouseTabRecord* tab, bool crates, const aoc::world::WarehouseViewer& viewer) const;
    /// Whether the definition `def_id` has a free tab (no cost) of the kind that `viewer` may have: what `owned_components` would deliver of it, minus the
    /// bought tabs. How OwnerInfo 73 / 74 decide on a node other than the visited one.
    bool lists_free_tab(uint64_t def_id, bool crates, const aoc::world::WarehouseViewer& viewer) const;
    /// The 239 of a window: `summary` over any site. A freehold window's (area 2) is the chest's: its tabs are all unavailable and only the chunks the character owns
    /// are listed (a free one its gate lets through, or one in `unlocked`), so the client shows no buy button (Alpha-2 notes: "characters should no longer be able to
    /// purchase material tabs and item chunks" from a Freehold; on_purchase refuses them as well).
    aoc::protocol::emit::WarehouseSummary summary_of(const aoc::protocol::emit::WarehouseId& id, const aoc::world::WarehouseNodeRecord& site,
                                                     const aoc::world::WarehouseViewer& viewer, const std::vector<uint64_t>& unlocked = {}) const;
    /// What a window reads: the site's own holding (its material tabs and crate tab, under the node's or the estate's record) and the character's item storage
    /// (WarehouseStore::kGlobalItems, the same at every clerk, #1638), each from its own key, one failed read failing both (nothing, and the window does not open).
    /// The two merged into the one holding the session works on (`split_holding`).
    std::optional<aoc::storage::pg::WarehouseHolding> read_holding(const std::string& client_key, const aoc::world::WarehouseNodeRecord& site);
    /// The site's tab containers, tab unlocks and tab kinds and the item storage's chunk containers and chunk unlocks, as ONE holding by container record. A row of the
    /// other kind under either key is left out (a chunk record is one the catalog lists as a chunk).
    aoc::storage::pg::WarehouseHolding split_holding(const aoc::storage::pg::WarehouseHolding& own, const aoc::storage::pg::WarehouseHolding& items) const;
    /// The slots a component shows: its own, or for an item chunk more while it still holds what migration 201 brought together from every node past them (the slot past
    /// the last occupied one). Those slots only empty: a drop onto a free one is refused in on_storage_event.
    static uint32_t shown_capacity(const Session& session, const Component& component);
    /// The components the character has at the window now: the free ones its gates allow, then the bought, each tab list in
    /// the order the client lists them. Mints a GUID for one never seen. `withheld_crates`: the free crate tabs of the site's crate def that their
    /// gate keeps from this viewer -- below Village, a town's DefaultCargoTab (docs/warehouse.md section 1) --, which the visit's log names.
    struct Owned {
        std::vector<Component*> tabs, crates, chunks;
        std::vector<const aoc::world::WarehouseTabRecord*> withheld_crates;
    };
    bool owned_components(const std::string& client_key, Session& session, Owned& out);
    /// The catalog nodes where the character keeps something, ascending (`IWarehouseSink::stored_nodes`, estates dropped).
    std::vector<uint64_t> stored_catalog_nodes(const std::string& client_key);
    /// What lists the window's `owned` components on the client: the ones not created yet as new blocks, a created tab or crate tab's bReadOnly
    /// set to the window's (1 for a remote view, 0 otherwise), OwnerInfo 69 / 70 / 71 and 74, and 73 when `material_ids` (a visit's; a processing station's F sends no 73, ranger pkt110).
    WarehouseComponentDelivery listing(const Session& session, const Owned& owned, const std::array<uint32_t, 4>& player, bool material_ids) const;
    /// The session's lists take `owned`'s tabs and chunks, in their order: what OwnerInfo 69 / 71 now holds.
    static void mark_listed(Session& session, const Owned& owned);
    /// The window's listing ends: every list empty on the client and bReadOnly 1 on the tabs (put_crate f188, a clerk's close), and nothing
    /// listed in the session. `on_close` after a clerk's window, and a station's F that cannot list its own node over another node's listing.
    /// `next_area`: a window switch (on_visit), whose visit follows at once and sends its own 73 / 74; the sidebar lists that area carries too are left to it.
    void end_listing(const std::string& client_key, Session& session, std::optional<uint8_t> next_area = std::nullopt);
    Component* find(Session& session, uint64_t guid);
    const Component* find(const Session& session, uint64_t guid) const;
    aoc::world::WarehouseViewer viewer_of(const std::string& client_key, uint64_t node) {
        // The braced initialiser keeps the sinks' call order: level, citizenship, rank. AOC_WAREHOUSE_CITIZEN_RANK=commoner (not retail): a
        // citizen below Commoner is counted as one (effective_rank), this server's rule before round 10; `rank` stays the rank held.
        return {sink_.node_level(node), sink_.citizen_of(client_key, node), sink_.reputation_rank(client_key, node),
                citizen_rank_ == CitizenRank::Commoner};
    }
    /// The tab component of the window's node as the client is sent it: a visit, a purchase and a specialization all write it.
    aoc::protocol::emit::WarehouseTabComponent tab_wire(const Session& session, const Component& component,
                                                        const std::array<uint32_t, 4>& player) const;
    aoc::protocol::emit::PlainStorageWireState payload_of(const Session& session, const Component& component) const;
    bool send_payload(const std::string& client_key, const Session& session, const Component& component);
    /// A delete: the Remove of one stored stack, whole (docs/warehouse.md section 4, "Deleting"). `refuse` is on_storage_event's own.
    void delete_stored(const std::string& client_key, Session& session, const aoc::protocol::emit::ItemStorageEventWire& event,
                       const std::function<void(uint8_t, const char*)>& refuse);
    /// After a refused delete: the payload (237) of each delivered component the request names, so the grid shows what is stored. Nothing when no window is open.
    void resend_named(const std::string& client_key, const aoc::protocol::emit::ItemStorageEventWire& event);
    bool send_summary(const std::string& client_key, Session& session);
    void report(const std::string& client_key, uint8_t error);
    static aoc::protocol::emit::FIntrepidNetworkGUID guid_of(uint64_t id) { return {id, 0, 0}; }

    const aoc::world::WarehouseCatalog& catalog_;
    IWarehouseSink& sink_;
    const aoc::items::ItemDefinitionCatalog* items_ = nullptr;
    CargoLevel cargo_ = CargoLevel::Retail;
    bool deletes_ = true;  // AOC_WAREHOUSE_DELETE (set_deletes)
    bool crate_guard_ = true;  // AOC_WAREHOUSE_CRATE_DELETE (set_crate_guard)
    std::map<std::string, Session> sessions_;
    CitizenRank citizen_rank_ = CitizenRank::Retail;  // AOC_WAREHOUSE_CITIZEN_RANK (the constructor)
};

}  // namespace aoc::net::world_state
