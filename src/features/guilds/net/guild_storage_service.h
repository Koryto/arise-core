#pragma once
// A guild's storage at a node's Guild Storage Clerk (docs/guilds.md "Guild storage"): the clerk's dialogue opens the window (198), the client's 169
// / 36 / 153 on the pawn and the guild component and the 810 service events are answered with the pawn's 102 / 104 / 103, the guild's 13 and 11,
// and a deposit or a withdrawal is one transaction with the inventory save.
//
// The service never touches a socket, a database or the inventory: the stored containers and ledger, the carried items and every send go
// through IGuildStorageSink, which GameServer implements (net/game_server/guild.inl) on the warehouse's own commit path (warehouse.inl). Like
// the guild registry it caches what it loaded (a guild's containers at a node, a guild's ledger) and changes the cache only AFTER the
// transaction that stored the change has committed. Every call is made with the server's client_mu_ held.
//
// Rights: the viewer's rank's flags bViewGuildBank (opening), bDepositGuildBank, bWithdrawGuildBank and bViewGuildBankLedger
// (guild_types.h; by the SDK order only, DERIVED). A refusal is an EGuildErrorType 30 / 32 / 31 on the guild component (14) and the request
// echoed with status AccessDenied (4). An account on probation is refused a deposit or a withdrawal the same way (status AccessDenied, no guild error) and told why in a callout.
#include "features/guilds/data/guild_storage_catalog.h"
#include "features/guilds/data/guild_storage_types.h"
#include "features/guilds/net/guild_registry.h"
#include "features/guilds/net/guild_service.h"
#include "features/guilds/wire/guild_storage_codec.h"
#include "features/warehouse/net/warehouse_service.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::guilds {

/// A container as it must stand once a move has landed, and the ledger rows that go with it (none for a move inside the container, one for a
/// deposit or a withdrawal, two for a swap with the carried items: the deposit's, then the withdrawal's).
struct GuildStorageWrite {
    std::string guild;  // the guild's guid in 32 hex digits
    uint64_t node = 0;
    uint64_t container = 0;
    StorageSlots slots;
    std::vector<LedgerEntry> ledger;
};

class IGuildStorageSink {
public:
    virtual ~IGuildStorageSink() = default;
    virtual std::optional<GuildCharacter> character(const std::string& client_key) = 0;
    /// Whether the account behind the connection is on probation (features/accounts/data/probation_rules.h, docs/accounts.md "Probation"): the text the player is told
    /// when it may not deposit or withdraw, nothing when it may. A new account, one linked to a ban and one whose check is still pending may not (fail closed). A move
    /// inside a container is not a deposit or a withdrawal and is always allowed. The default is a sink with no accounts: everybody may.
    virtual std::optional<std::string> probation(const std::string& client_key) { (void)client_key; return std::nullopt; }
    /// Non-empty callout text when a Corrupted player is refused guild storage access.
    virtual std::optional<std::string> corrupted_refusal(const std::string& client_key) { (void)client_key; return std::nullopt; }
    /// Non-empty callout text when a player may not withdraw an item they dropped while Corrupted.
    virtual std::optional<std::string> corrupted_drop_return_refusal(const std::string& client_key,
                                                                     const aoc::items::ItemInstance& item) {
        (void)client_key;
        (void)item;
        return std::nullopt;
    }
    /// A callout line (type 1, the gathering callout's state) to that player only; best effort.
    virtual void send_callout(const std::string& client_key, const std::string& text) { (void)client_key; (void)text; }
    /// A guild's containers at a node by record (an empty map for a guild that keeps nothing there); nullopt when they could not be read.
    virtual std::optional<std::map<uint64_t, StorageSlots>> load_containers(const std::string& guild, uint64_t node) = 0;
    /// Whether the guild keeps an item at any node: one query. True when that could not be read (the caller refuses on doubt).
    virtual bool guild_has_items(const std::string& guild) = 0;
    /// The newest rows of a guild's ledger, oldest first; nullopt when it could not be read.
    virtual std::optional<std::vector<LedgerEntry>> load_ledger(const std::string& guild) = 0;
    virtual bool send_pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// An S>C RPC on the guild component (13, 11, 14).
    virtual bool send_component_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// ClientOpenGuildWarehouse (198) on the player controller.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// Where the client's EItemLocation and slot name carried items (the backpack or a worn resource bag); nullopt for anything else.
    virtual std::optional<aoc::net::world_state::WarehouseLocation> carried_location(const std::string& client_key, uint8_t location,
                                                                                     uint32_t slot) = 0;
    virtual std::optional<aoc::items::ItemInstance> carried(const std::string& client_key, const aoc::net::world_state::WarehouseLocation& at) = 0;
    /// Whether the item is a resource (lives in resource bags and material tabs) rather than a plain item.
    virtual bool is_resource(const aoc::items::ItemVariant& variant) = 0;
    /// Whether the item is personal and may not enter the guild's storage: the owner's custom items (items/items_tuning.h), a
    /// reusable toggle any member could otherwise withdraw. Nothing is, by default.
    virtual bool is_personal(const aoc::items::ItemInstance& item) { (void)item; return false; }
    /// The stack limit of `variant` in a guild container (the warehouse's: EquipmentService::max_stack_of).
    virtual uint32_t max_stack(const aoc::items::ItemVariant& variant) = 0;
    /// The stack limit of `variant` in the carried container `at` (a worn resource bag has its own modifiers).
    virtual uint32_t carried_max_stack(const std::string& client_key, const aoc::net::world_state::WarehouseLocation& at, const aoc::items::ItemVariant& variant) = 0;
    /// A fresh instance id for the part of a split stack.
    virtual std::string new_instance_id() = 0;
    /// A move inside a container: `write.slots` (and no ledger row) in a transaction of its own. Unknown when it may have committed.
    virtual aoc::net::world_state::Commit store_arrangement(const GuildStorageWrite& write) = 0;
    /// The carried side's takes and puts (EquipmentService::exchange_carried), `write.slots` and `write.ledger`, in ONE transaction: Failed when
    /// nothing changed, Unknown when it may have committed.
    virtual aoc::net::world_state::Commit exchange(const std::string& client_key, const std::vector<aoc::net::world_state::CarriedTake>& takes,
                                                   const std::vector<aoc::net::world_state::CarriedPut>& puts, const GuildStorageWrite& write) = 0;
    /// The 236 events of the last exchange's carried side, with the loot toast.
    virtual bool send_inventory_events(const std::string& client_key, const std::string& instigating_client) = 0;
    virtual int64_t now_unix() = 0;
};

class GuildStorageService {
public:
    /// EItemStorageErrors values of a refused service event's status (client type layout).
    static constexpr uint8_t kStatusSuccess = 0, kStatusFailed = 1, kStatusAccessDenied = 4, kStatusNoItemInSlot = 5, kStatusInvalidSlot = 7,
                             kStatusInvalidItem = 10, kStatusInvalidContainer = 11, kStatusInvalidEvent = 12;
    /// The dialogue ActionResponse of the Guild Storage Clerk's "I would like to acess my storage" (AR_ServiceNPC_GuildStorage, design/dialogues.json:
    /// the choice of node 0x5429e8cf35715547, root zLegacy_DD_ServiceNPC_GuildStorageClerk).
    static constexpr uint64_t kClerkResponse = 0x5429e866ba5b0014ULL;
    /// EItemStorageProcessingState of an answer: ServiceProcessed (captured in all twelve 11s).
    static constexpr uint8_t kServiceProcessed = 1;
    /// The node the item chunk is stored and cached at: it is the guild's at every clerk. FGuildItemStoragePersistentRecord names only the guild
    /// (client type layout), FGuildResourceStoragePersistentRecord a FWarehouseId (:14735, the node); the 13 lists only material
    /// tabs, and the captured ledger's item rows carry AssociatedArea 0 (docs/guilds.md "Guild storage", #1029).
    static constexpr uint64_t kGuildWideNode = 0;

    /// All three outlive the service. `items`, when given, is the catalog same_stack uses so a deposit merges by that item's rarity tier.
    GuildStorageService(const GuildStorageCatalog& catalog, const GuildRegistry& registry, IGuildStorageSink& sink,
                        const aoc::items::ItemDefinitionCatalog* items = nullptr)
        : catalog_(catalog), registry_(registry), sink_(sink), items_(items) {}

    /// The clerk's dialogue response, at the clerk of `node` (a city-node record): 198, and the node remembered for the 169 that follows. False
    /// when open_refusal has a reason (the caller logs it) or the 198 could not be sent.
    /// `clerk` is the NPC actor whose dialogue it is (0: not known): `settle_guild_storage` takes the offer back when the player walks away from it.
    bool open_window(const std::string& client_key, uint64_t node, uint64_t clerk = 0);
    /// Why open_window refuses this connection at `node`, in the log's words, or nullptr: the node has no guild storage definition (said
    /// first: that is the data's, whoever asks; #805 was read off this line), the character is not known, or it is in no guild.
    const char* open_refusal(const std::string& client_key, uint64_t node) const;
    /// The NPC actor that offered this connection's window (0: it did not say); nothing when no window is offered.
    std::optional<uint64_t> clerk_of(const std::string& client_key) const;
    /// The offer is taken back: the window closes and the node is no longer offered, so a 169 for it is refused until the clerk offers again.
    void withdraw(const std::string& client_key);
    /// Pawn 169 ServerOpenGuildStorage(node): the guild's item chunk (102), its tabs (13) and its material tab (104). Refused unless the clerk's
    /// dialogue opened the window for this node, and without the right to view the storage (30).
    void on_open(const std::string& client_key, int64_t node);
    /// Pawn 168 ServerOpenGuildResourceStorage(NodeRecordGuid) (GameSystemsPlugin_parameters.hpp:33969): the resource storage (material tab)
    /// of another city node, from inside an open window: the tabs (13 ClientReceiveGuildResourceStorageTabs, GameSystemsPlugin_parameters.hpp:
    /// 43234, the window's node first, then every node a 168 opened) and that node's material tab (104). The same right as 169 --
    /// bViewGuildBank; the SDK names no other right for another city's storage (FGuildPermissionsSettings, client type layout)
    /// -- refused with 30 otherwise. Another node's tab is view-only: an 810 on the material tab while it is shown is refused. Ignored with no
    /// open window or for a node with no guild storage definition. The window's own node selects its own tab again.
    void on_open_resource(const std::string& client_key, int64_t node);
    /// Guild 36 ServerRequestGuildStorageLedger: the ledger (103).
    void on_ledger_request(const std::string& client_key);
    /// Pawn 153 ServerCloseGuildStorage.
    void on_close(const std::string& client_key);
    /// 810: a move, a split, a merge or a swap inside a container, a deposit from the bags or a withdrawal into them (whole stacks, parts, onto an
    /// equal stack, or a swap with a carried item). Every member of the guild with the same storage open is sent the changed container again.
    void on_request(const std::string& client_key, const aoc::protocol::emit::GuildStorageRequest& request);
    /// Whether the guild keeps no item at any node. A cached holding with items answers at once; otherwise ONE query through the sink (the cache is
    /// lazy, only a window that was opened has loaded a node), which adds no cache entry; an unreadable database counts as not empty. For the disband
    /// guard: the storage's rows go with the guild.
    bool is_empty(const Guid& guild);
    /// The connection is gone.
    void forget(const std::string& client_key) { sessions_.erase(client_key); }

private:
    struct Session {
        std::optional<uint64_t> offered;  // the node the clerk's dialogue opened
        uint64_t node = 0;                // the node of the open window; 0 before the first 169
        bool open = false;
        uint64_t clerk = 0;               // the NPC actor of that dialogue, 0 when not known
        uint64_t selected = 0;            // the node whose material tab the window shows: `node` after 169, the 168's node after a 168
        std::vector<uint64_t> resource_nodes;  // the other nodes a 168 opened since the 169, in order (the 13's tabs after the window's)
    };
    struct Holding {
        std::map<uint64_t, StorageSlots> containers;
        int32_t revision = 0;  // counts the changes of this process; the capture's values look random (the client reads none, assumed)
    };

    Holding* holding(const std::string& guild, uint64_t node);
    bool send_item_chunk(const std::string& client_key, const GuildRecord& guild, const GuildStorageLayout& layout, Holding& held);
    bool send_material_tab(const std::string& client_key, const GuildRecord& guild, const GuildStorageLayout& layout, Holding& held);
    /// The window's own container anew (102 for the guild's item chunk, 104 for its material tab), as an opening sends it.
    void send_container(const std::string& client_key, const GuildRecord& guild, const GuildStorageLayout& layout, uint8_t location, Holding& held);
    /// 13: the window's node, then the session's 168 nodes.
    bool send_tabs(const std::string& client_key, const Session& session);
    void report(const std::string& client_key, GuildErrorType error);
    void refuse(const std::string& client_key, const aoc::protocol::emit::GuildServiceEvent& event, uint8_t status, const char* why);
    void answer(const std::string& client_key, const aoc::protocol::emit::GuildServiceEvent& event);
    /// The changed container to every other open window of `guild` whose rank may still view it: the item chunk (102) at any node, the material
    /// tab (104) at the layout's node and to every open window that opened that node's tab with a 168.
    void sync_others(const std::string& client_key, const GuildRecord& guild, const GuildStorageLayout& layout, uint64_t container, Holding& held);

    const GuildStorageCatalog& catalog_;
    const GuildRegistry& registry_;
    IGuildStorageSink& sink_;
    const aoc::items::ItemDefinitionCatalog* items_ = nullptr;
    std::map<std::string, Session> sessions_;
    std::map<std::pair<std::string, uint64_t>, Holding> holdings_;
    std::map<std::string, std::vector<LedgerEntry>> ledgers_;  // loaded on a guild's first 36
};

}  // namespace aoc::guilds
