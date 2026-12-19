#pragma once
// What a character keeps at a node's Storage Clerk (migration 26, docs/warehouse.md "Persistence"): the items of each
// tab, chunk and the crate tab, and the tabs and chunks it has bought. The item columns are inventory_items' own, so a
// deposit and a withdrawal move one item between the tables with its GUID, creation state and crate origin untouched.
//
// The store reads and writes the three tables through the item.warehouse_* functions (migration 148, docs/warehouse.md "Persistence"): the server role has no INSERT, UPDATE or DELETE on them
// (tools/db/roles.sql v_protected). The functions run in the caller's transaction like the statements they replace.
//
// A container's rows are rewritten whole (the way a mule's bags are). `write_container` runs in the caller's open
// transaction: PostgresInventoryRepository::with_companion hands it the inventory save's session, which is how a move is
// ONE transaction -- the item is in the inventory or in the warehouse, never in both and never in neither.
#include "items/inventory.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::storage::pg {

struct WarehouseHolding {
    // The items by container record, then slot.
    std::map<uint64_t, std::map<uint32_t, aoc::items::ItemInstance>> containers;
    // The tabs and chunks bought, in the order they were bought.
    std::vector<uint64_t> unlocked;
    // The SWTD record (WarehouseCatalog::specialized_tab) each specialized tab was changed to, by the tab's container record (migration 100); a tab with no entry is the base one.
    std::map<uint64_t, uint64_t> specialized;
};

class WarehouseStore {
public:
    /// The node_id a character's item chunks and their unlocks are kept under: one item storage, the same at every Storage Clerk (migration 201, #1638).
    /// Retail's clerk window is EStorageAccessConfig 7 = GlobalItems | NodeMaterials | NodeCrates (client type layout), and its
    /// NodeItemStorageComponent never carries a NodeGuid (expand_storage_item f231, docs/warehouse.md section 3). Material tabs and the crate tab stay at their node.
    static constexpr uint64_t kGlobalItems = 0;

    explicit WarehouseStore(Database& database) : database_(database) {}

    /// What the character keeps under `node`. At kGlobalItems, item.warehouse_merge_items runs first: a chunk row or unlock still under a node (written by a
    /// binary from before migration 201 during a release's countdown) joins the one store before it is read.
    WarehouseHolding load(const std::string& character_id, uint64_t node);

    /// The nodes (or estates) where the character keeps something: a row in warehouse_items or in warehouse_unlocks.
    std::vector<uint64_t> nodes_with_holdings(const std::string& character_id);

    /// `container` as it is now, its rows replaced; the caller owns the transaction.
    static void write_container(Session& session, const std::string& character_id, uint64_t node, uint64_t container,
                                const std::map<uint32_t, aoc::items::ItemInstance>& slots);
    /// Several containers of one node as they are now, in the caller's transaction: every container's old rows are deleted FIRST, then all the new rows inserted. A move or a swap between two containers puts an instance
    /// in a container that another still holds a row of, and warehouse_items' unique (instance_id) is not deferrable: written one container after the other, the first insert would fail (23505).
    static void write_containers(Session& session, const std::string& character_id, uint64_t node,
                                 const std::map<uint64_t, std::map<uint32_t, aoc::items::ItemInstance>>& containers);
    /// `container`'s rows replaced by `slots` ONLY IF they are still `expected`, the snapshot the caller decided the move on (the reviewer review CR4b, finding E): a move between a tab and a stabled vehicle runs no inventory save
    /// whose revision could refuse it, and another server process that serves the same character's tab can change it between the caller's read and its write -- replacing the container whole from the old snapshot would
    /// then erase what the other process put there. The rows are read AGAIN inside the caller's transaction, by the very statement that deletes them (item.warehouse_replace_container's `delete ... returning`: the rows it removed are exactly the rows it compared --
    /// there is no gap between the comparison and the deletion for another writer to fill -- and a row it removed stays locked until the commit) and compared with `expected` by slot, instance id and quantity (a Claim to
    /// Warehouse adds onto a stack in place, the slot and the instance unchanged): a difference raises AR004 (kWarehouseChanged) in the function and the store throws
    /// VehicleWriteRefused -- the store's own refusal, nothing written, which CharacterPersistence::nothing_committed takes for a rollback that needs no re-read -- and rolls back whatever the transaction did before it.
    /// The caller owns the transaction.
    static void replace_container(Session& session, const std::string& character_id, uint64_t node, uint64_t container,
                                  const std::map<uint32_t, aoc::items::ItemInstance>& expected,
                                  const std::map<uint32_t, aoc::items::ItemInstance>& slots);
    /// The same in a transaction of its own.
    void save_container(const std::string& character_id, uint64_t node, uint64_t container,
                        const std::map<uint32_t, aoc::items::ItemInstance>& slots);
    /// Records a purchase (the next seq); the caller owns the transaction. False when it was bought already.
    static bool write_unlock(Session& session, const std::string& character_id, uint64_t node, uint64_t record);
    /// A purchase: `write_unlock` and, when `copper` > 0, economy.adjust(-copper) (migration 30) in ONE transaction,
    /// so a tab is never bought without being paid for nor paid for without being bought. The wallet's new balance
    /// (the caller's character adopts it after the commit), or nullopt, nothing stored, when it was bought already.
    /// Throws, nothing stored, when the purse cannot pay (AR001, kInsufficientFunds) or the database refuses.
    std::optional<int64_t> purchase(const std::string& character_id, uint64_t node, uint64_t record, uint64_t currency,
                                    int64_t copper);

    /// Specializes `container` to the SWTD `record` in a transaction of its own (migration 100): an upsert (item.warehouse_specialize) that is written only while the container holds no item in warehouse_items, so a stale session copy
    /// (the tab emptied there, filled by another process) cannot specialize a tab that holds items. False, nothing written, when it holds some.
    bool specialize(const std::string& character_id, uint64_t node, uint64_t container, uint64_t record);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
